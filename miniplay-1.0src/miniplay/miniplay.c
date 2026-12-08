/*
 * miniplay.c - Minimal TinyALSA WAV/raw player with automatic resampling
 *
 * Features:
 *   - Plays WAV files or raw PCM from stdin
 *   - Supports 8-bit and 16-bit PCM
 *   - Converts mono → stereo
 *   - Resamples to 44100 Hz linear
 *   - Works with TinyALSA
 *   - Graceful Ctrl-C handling
 *   - Optional raw input parameters
 *
 * Usage:
 *   ./miniplay file.wav                  # play WAV file
 *   cat file.raw | ./miniplay            # play raw 16-bit stereo 44100Hz PCM
 *   cat file.raw | ./miniplay -b 8 -c 1 -r 11025  # raw input override
 */

#include <tinyalsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>

#ifndef lround
#define lround(var)    (long)(var + 0.5f)
#endif

#define OUTPUT_RATE        44100
#define OUTPUT_CHANNELS    2
#define OUTPUT_BITS        16
#define DEFAULT_BUF_FRAMES 1024
#define MAX_RESAMPLE_RATIO 8
#define MAX_OUTPUT_FRAMES  65536  // up from 8192

/* resampler mode */
enum resample_mode { RES_LINEAR = 0, RES_CUBIC = 1 };

#pragma pack(push,1)
typedef struct { char riff[4]; uint32_t overall_size; char wave[4]; } wav_riff_header_t;
typedef struct {
    char id[4]; uint32_t size; uint16_t format_type; uint16_t channels;
    uint32_t sample_rate; uint32_t byterate; uint16_t block_align; uint16_t bits_per_sample;
} wav_fmt_chunk_t;
typedef struct { char id[4]; uint32_t size; } wav_chunk_header_t;
#pragma pack(pop)

/* --- Ctrl-C handling --- */
static volatile bool g_stop = false;
static void handle_signal(int sig) { (void)sig; g_stop = true; fprintf(stderr, "\nCtrl-C pressed, stopping playback...\n"); }

/* --- 8-bit to signed 16-bit --- */
static inline int16_t u8_to_s16(uint8_t v) { return ((int16_t)v - 128) << 8; }

/* --- mono -> stereo duplication --- */
static void mono_to_stereo(const int16_t *in, int16_t *out, size_t frames) {
    for (size_t i = 0; i < frames; i++) {
        out[2*i] = out[2*i+1] = in[i];
    }
}

// ------------------------------------------------------
// Stateful Linear Resampler (double) - removes click/pitch jumps
// ------------------------------------------------------
typedef struct {
    double pos;   // fractional source position between blocks
} ResampleState;

static size_t resample_linear_stateful(const int16_t *in, size_t in_frames,
                                       int16_t *out, int in_rate, int out_rate,
                                       int channels, ResampleState *state)
{
    if (in_rate <= 0 || out_rate <= 0) return 0;

    double ratio = (double)in_rate / (double)out_rate;
    double src_pos = state->pos;
    size_t out_frames = 0;

    while (1) {
        size_t idx = (size_t)src_pos;
        if (idx + 1 >= in_frames) break;  // Stop if next frame not available

        double frac = src_pos - idx;

        for (int ch = 0; ch < channels; ch++) {
            int16_t s1 = in[idx * channels + ch];
            int16_t s2 = in[(idx + 1) * channels + ch];
            out[out_frames * channels + ch] =
                (int16_t)((1.0 - frac) * s1 + frac * s2);
        }

        src_pos += ratio;
        out_frames++;
        if (out_frames >= MAX_OUTPUT_FRAMES) break;
    }

    // Save fractional source position for next block
    state->pos = src_pos - (size_t)src_pos;
    return out_frames;
}


/* --- linear resampler --- */
/*static inline int16_t clip16(int v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}
static size_t resample_linear(const int16_t *in, size_t in_frames,
                              int16_t *out, int in_rate, int out_rate, int channels) {
    if (in_frames == 0) return 0;
    double ratio = (double)out_rate / (double)in_rate;
    size_t out_frames = (size_t)lround(in_frames * ratio);
    if (out_frames == 0) out_frames = 1;
    for (size_t i = 0; i < out_frames; i++) {
        double src_pos = (double)i / ratio;
        size_t idx = (size_t)src_pos;
        double frac = src_pos - idx;
        if (idx + 1 >= in_frames) {
            for (int ch = 0; ch < channels; ch++)
                out[i*channels + ch] = in[idx*channels + ch];
        } else {
            for (int ch = 0; ch < channels; ch++) {
                int s1 = in[idx*channels + ch];
                int s2 = in[(idx+1)*channels + ch];
                int v = (int)((1.0 - frac) * s1 + frac * s2);
                out[i*channels + ch] = clip16(v);
            }
        }
    }
    return out_frames;
}*/

/* --- cubic resampler (fixed-point, int16_t) ---
 * Uses 4-point cubic interpolation per channel. Safe integer math with int64_t.
 * Signature matches resample_linear so you can swap them.
 */
static size_t resample_cubic(const int16_t *in, size_t in_frames,
                             int16_t *out, int in_rate, int out_rate, int channels) {
    if (in_frames == 0) return 0;
    /* ratio = out_rate / in_rate  -> we produce out_frames = round(in_frames * ratio) */
    double ratio_d = (double)out_rate / (double)in_rate;
    size_t out_frames = (size_t)lround(in_frames * ratio_d);
    if (out_frames == 0 && in_frames > 0) out_frames = 1;

    for (size_t i = 0; i < out_frames; i++) {
        /* compute source position as fixed-point: pos = i / ratio */
        double src_pos = (double)i / ratio_d;
        size_t idx = (size_t)src_pos;
        double frac_d = src_pos - idx;
        /* convert frac to Q16 */
        uint32_t t = (uint32_t)lround(frac_d * 65536.0); /* 0 .. 65535 */

        for (int ch = 0; ch < channels; ch++) {
            /* pick four samples p0..p3 with edge clamping */
            int16_t p1 = in[(idx * channels + ch)];
            int16_t p0 = (idx == 0) ? p1 : in[(idx-1)*channels + ch];
            int16_t p2 = ( (idx + 1) >= in_frames ) ? p1 : in[(idx+1)*channels + ch];
            int16_t p3 = ( (idx + 2) >= in_frames ) ? p2 : in[(idx+2)*channels + ch];

            /* Prepare fixed-point powers:
               tt  = t (Q16)
               tt2 = (t*t)>>16  (Q16)
               tt3 = (tt2*t)>>16 (Q16)
               So tt,tt2,tt3 all in Q16 range (0..65536)
            */
            int64_t tt = (int64_t)t;
            int64_t tt2 = (tt * tt) >> 16;
            int64_t tt3 = (tt2 * tt) >> 16;

            /* cubic coefficients (int64) */
            int64_t a = - (int64_t)p0 + 3*(int64_t)p1 - 3*(int64_t)p2 + (int64_t)p3;
            int64_t b = 2*(int64_t)p0 - 5*(int64_t)p1 + 4*(int64_t)p2 - (int64_t)p3;
            int64_t c = - (int64_t)p0 + (int64_t)p2;
            int64_t d = 2 * (int64_t)p1;

            /* Evaluate: a*tt3 + b*tt2 + c*tt + d*(1<<16) ; result is Q16 -> shift down */
            int64_t val = a * tt3 + b * tt2 + c * tt + d * (1LL << 16);

            /* final shift: divide by 2^17 to convert to int16 range (empirical scale to match typical cubic) */
            int64_t sample = val >> 17;

            /* saturate to int16 */
            if (sample > 32767) sample = 32767;
            if (sample < -32768) sample = -32768;
            out[i*channels + ch] = (int16_t)sample;
        }
    }
    return out_frames;
}

/* --- skip bytes safely (for non-seekable streams) --- */
static int skip_bytes(FILE *f, uint32_t n) {
    uint8_t tmp[512];
    while (n > 0) {
        size_t to_read = n > sizeof(tmp) ? sizeof(tmp) : n;
        if (fread(tmp, 1, to_read, f) != to_read) return -1;
        n -= to_read;
    }
    return 0;
}

/* --- find chunk by ID, safe for pipes --- */
static int find_chunk(FILE *f, const char *id, uint32_t *size_out) {
    wav_chunk_header_t chunk;
    while (fread(&chunk, sizeof(chunk), 1, f) == 1) {
        if (strncmp(chunk.id, id, 4) == 0) {
            *size_out = chunk.size;
            return 0;
        } else {
            if (fseek(f, chunk.size, SEEK_CUR) != 0) {
                if (skip_bytes(f, chunk.size) != 0) return -1;
            }
        }
    }
    return -1;
}

static struct pcm *pcm_open_auto(struct pcm_config *config_out) {
    struct pcm *pcm = NULL;
    int chosen_card = -1, chosen_dev = -1;

    for (int card = 0; card < 8 && !pcm; card++) {
        for (int dev = 0; dev < 8 && !pcm; dev++) {
            const struct pcm_params *params = pcm_params_get(card, dev, PCM_OUT);
            if (!params) continue;

            int min_rate = pcm_params_get_min(params, PCM_PARAM_RATE);
            int max_rate = pcm_params_get_max(params, PCM_PARAM_RATE);
            int min_ch   = pcm_params_get_min(params, PCM_PARAM_CHANNELS);
            int max_ch   = pcm_params_get_max(params, PCM_PARAM_CHANNELS);
            pcm_params_free((struct pcm_params *)params);

            struct pcm_config config = *config_out;

            if (config.rate < min_rate) config.rate = min_rate;
            if (config.rate > max_rate) config.rate = max_rate;
            if (config.channels < min_ch) config.channels = min_ch;
            if (config.channels > max_ch) config.channels = max_ch;

            pcm = pcm_open(card, dev, PCM_OUT, &config);
            if (pcm && pcm_is_ready(pcm)) {
                printf("Using card %d device %d  (%d Hz, %d ch)\n",
                       card, dev, config.rate, config.channels);
                *config_out = config;
                chosen_card = card;
                chosen_dev = dev;
                break;
            } else if (pcm) {
                pcm_close(pcm);
                pcm = NULL;
            }
        }
    }

    if (!pcm)
        fprintf(stderr, "No usable PCM output device found.\n");

    return pcm;
}


/* --- main program --- */
int main(int argc, char **argv) {
    FILE *f = stdin;

    /* defaults for raw input */
    int in_rate = OUTPUT_RATE;
    int in_channels = OUTPUT_CHANNELS;
    int in_bits = OUTPUT_BITS;
    enum resample_mode mode = RES_LINEAR; /* default */

    if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
    printf("Usage: %s [options] [file.wav]\n", argv[0]);
    printf("\nOptions (for raw PCM input from stdin only):\n");
    printf("  -b bits       PCM bits per sample (default: 16)\n");
    printf("  -c channels   Number of channels (default: 2)\n");
    printf("  -r rate       Sample rate in Hz (default: 44100)\n");
    printf("\nExamples:\n");
    printf("  ./miniplay file.wav\n");
    printf("      Play a WAV file with autodetected settings\n");
    printf("\n  cat file.raw | ./miniplay\n");
    printf("      Play raw PCM from stdin (defaults: 16-bit stereo 44100 Hz)\n");
    printf("\n  cat file.raw | ./miniplay -b 8 -c 1 -r 11025\n");
    printf("      Play raw PCM from stdin with 8-bit mono at 11025 Hz\n");
    printf("\n  ./adlmidiplay file.mid --stdout | ./miniplay\n");
    printf("      Play ADLMIDI output via pipe\n");
    return 0;
}

    /* --- parse optional args --- */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-b") == 0 && i+1 < argc) {
            in_bits = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-c") == 0 && i+1 < argc) {
            in_channels = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-r") == 0 && i+1 < argc) {
            in_rate = atoi(argv[++i]);
         } else if (strcmp(argv[i], "-R") == 0 && i+1 < argc) {
			i++;
			if (strcmp(argv[i], "cubic") == 0) {
				mode = RES_CUBIC;
			} else if (strcmp(argv[i], "linear") == 0) {
				mode = RES_LINEAR;
			} else {
				fprintf(stderr, "Unknown resampler '%s' - using linear\n", argv[i]);
				mode = RES_LINEAR;
			}
         } else if (argv[i][0] != '-') {
            f = fopen(argv[i], "rb");
            if (!f) { fprintf(stderr, "Cannot open %s\n", argv[i]); return 1; }
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    /* read initial 12 bytes to check WAV signature */
    uint8_t header[12];
    if (fread(header, 1, sizeof(header), f) < sizeof(header)) {
        fprintf(stderr, "Input too short\n");
        return 1;
    }

    int is_wav = 0;
    if (memcmp(header, "RIFF", 4) == 0 && memcmp(header + 8, "WAVE", 4) == 0)
        is_wav = 1;

    /* --- open TinyALSA PCM device --- */
    struct pcm_config config = {0};
    config.rate = OUTPUT_RATE;
    config.channels = OUTPUT_CHANNELS;
    config.period_size = DEFAULT_BUF_FRAMES;
    config.period_count = 4;
    config.format = PCM_FORMAT_S16_LE;
    
    struct pcm *pcm = pcm_open_auto(&config);
    if (!pcm || !pcm_is_ready(pcm)) {
        fprintf(stderr,"PCM error: %s\n", pcm ? pcm_get_error(pcm) : "open failed");
        if (f != stdin) fclose(f);
        if (pcm) pcm_close(pcm);
        return -1;
    }

    /* --- WAV or raw configuration --- */
    uint32_t data_size = 0;
    if (is_wav) {
        wav_fmt_chunk_t fmt = {{0}};
        uint32_t fmt_size = 0;
        if (find_chunk(f, "fmt ", &fmt_size) != 0) {
            fprintf(stderr, "Invalid WAV: no fmt chunk\n");
            goto done;
        }
        fread(&fmt.format_type, 1, fmt_size, f);
        in_rate = fmt.sample_rate;
        in_channels = fmt.channels;
        in_bits = fmt.bits_per_sample;
        if (find_chunk(f, "data", &data_size) != 0) {
            fprintf(stderr, "No data chunk\n");
            goto done;
        }
        printf("Input WAV: %d Hz, %d ch, %d-bit, %u bytes\n",
               in_rate, in_channels, in_bits, data_size);
    } else {
        printf("No WAV header, assuming raw PCM: %d Hz, %d ch, %d-bit\n",
               in_rate, in_channels, in_bits);
    }

    /* --- allocate buffers --- */
    size_t bytes_per_in_sample = (in_bits == 8) ? 1 : 2;
    size_t in_frame_bytes = bytes_per_in_sample * in_channels;
    size_t safe_input_frames = DEFAULT_BUF_FRAMES;

    int16_t *conv_buf = malloc(safe_input_frames * in_channels * sizeof(int16_t));
    int16_t *proc_buf = malloc(MAX_OUTPUT_FRAMES * OUTPUT_CHANNELS * sizeof(int16_t));
    int16_t *res_buf  = malloc(MAX_OUTPUT_FRAMES * OUTPUT_CHANNELS * sizeof(int16_t));
    uint8_t *read_buf = malloc(safe_input_frames * in_frame_bytes);

    if (!conv_buf || !proc_buf || !res_buf || !read_buf) {
        fprintf(stderr, "Memory allocation failed\n");
        goto done;
    }

    /* --- read and play loop --- */
    size_t total_read = 0;
    ResampleState rs = {0};

    while (!g_stop) {
        size_t br = fread(read_buf, 1, safe_input_frames * in_frame_bytes, f);
        if (br == 0) break;
        total_read += br;
        size_t frames = br / in_frame_bytes;

        /* convert to 16-bit signed PCM */
        if (in_bits == 8) {
            for (size_t i = 0; i < frames * in_channels; i++)
                conv_buf[i] = u8_to_s16(read_buf[i]);
        } else {
            memcpy(conv_buf, read_buf, frames * in_channels * sizeof(int16_t));
        }

        const int16_t *buf_ptr = conv_buf;
        size_t buf_frames = frames;
        int buf_channels = in_channels;

        /* mono → stereo */
        if (buf_channels == 1) {
            mono_to_stereo(buf_ptr, proc_buf, buf_frames);
            buf_ptr = proc_buf;
            buf_channels = 2;
        }

        /* resample if needed (avoid in-place when buf_ptr == proc_buf) */
		if (in_rate != OUTPUT_RATE) {
			int16_t *res_out = (buf_ptr == proc_buf) ? res_buf : proc_buf;
		if (mode == RES_CUBIC) {
			buf_frames = resample_cubic(buf_ptr, buf_frames, res_out,
										in_rate, OUTPUT_RATE, buf_channels);
		} else {
			buf_frames = resample_linear_stateful(buf_ptr, buf_frames, proc_buf,
                                          in_rate, OUTPUT_RATE, buf_channels, &rs);
		}
			buf_ptr = res_out;
		}

		/* smooth resampled buffer to reduce low-rate clicks */
		int16_t *smooth_ptr = (int16_t *)buf_ptr;
		for (size_t i = 1; i < buf_frames * buf_channels; i++) {
			smooth_ptr[i] = (smooth_ptr[i - 1] + smooth_ptr[i]) / 2;
		}
		
        pcm_write(pcm, buf_ptr, buf_frames * buf_channels * sizeof(int16_t));
        
        if (is_wav && total_read >= data_size) break;
    }

    free(conv_buf);
    free(proc_buf);
    free(res_buf);
    free(read_buf);

done:
    if (f != stdin) fclose(f);
    if (pcm) pcm_close(pcm);
    return 0;
}
