#define _XOPEN_SOURCE 500
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <time.h>
#include <linux/soundcard.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <xvid.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#include "stb_image.h"
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
#ifdef USE_TINYALSA
#include "asoundlib.h"
#endif

typedef struct {
    uint32_t chunk_id;   // tag, fx "00dc" eller "01wb"
    uint32_t flags;      // AVIIF_KEYFRAME, osv.
    uint32_t offset;     // offset relativt til start af movi-list
    uint32_t size;       // size of chunk payload
} avi_idx1_entry;


typedef struct {
    FILE *f;
    long movi_pos;
    long movi_size;
    long idx1_pos;   // file offset of 'idx1' chunk
	long idx1_size;  // total size of index
	avi_idx1_entry *index;
    size_t index_count;
    size_t video_idx;      // index in idx1 for the next video chunk
    size_t audio_idx;      // index in idx1 for the next audio chunk (optional)
    int seek_pending;      // flag for jump
	int width;
    int height;
    double fps;
    uint32_t total_frames;
    uint32_t video_codec;
    uint32_t audio_codec;
    int video_stream_index;
    int audio_stream_index;
    char video_codec_name[8];
    char audio_codec_name[8];
    uint32_t audio_sample_rate;
    uint16_t audio_channels;
    uint16_t audio_bits_per_sample;
    uint32_t mp3_bit_rate;   // in bits/sec
} avi_t;

typedef struct {
    int dsp_fd;        // OSS file descriptor
#ifdef USE_TINYALSA
    struct pcm *pcm;   // TinyALSA handle
#endif
    int channels;
    int rate;
    int bits;
    bool tinyalsa;     // flag for which backend
} audio_device_t;


/* read little-endian 32-bit */
static uint32_t read_u32_le(FILE *f) {
    uint8_t b[4];
    if (fread(b,1,4,f) != 4) return 0;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void convert_u8_to_s8(uint8_t *src, int8_t *dst, size_t n)
{
    for (size_t i = 0; i < n; i++)
        dst[i] = ((int)src[i]) - 128;
}

audio_device_t *audio_open(int rate, int channels, int bits) {
    audio_device_t *adev = calloc(1, sizeof(audio_device_t));
    if (!adev) return NULL;

    adev->channels = channels;
    adev->rate = rate;
    adev->bits = bits;
    adev->tinyalsa = false;

#ifdef USE_TINYALSA
    // List of likely card/device combos
    int cards[][2] = {
        {0,0}, {0,1}, {1,0}, {1,1}
    };
    const int try_count = sizeof(cards)/sizeof(cards[0]);

    struct pcm_config config;
    //config.memset(&config, 0, sizeof(config));
    config.channels = channels;
    config.rate = rate;
    config.format = (bits == 16) ? PCM_FORMAT_S16_LE : PCM_FORMAT_S8;
    config.period_size  = 1024;
    config.period_count = 4;

    for (int i = 0; i < try_count; i++) {
        int card   = cards[i][0];
        int device = cards[i][1];

        adev->pcm = pcm_open(card, device, PCM_OUT, &config);
        if (adev->pcm && pcm_is_ready(adev->pcm)) {
            fprintf(stderr, 
                "[tinyalsa] opened card=%d device=%d (%dch %dHz %dbit)\n",
                card, device, channels, rate, bits);
            adev->tinyalsa = true;
            return adev;
        }

        if (adev->pcm) pcm_close(adev->pcm);
        adev->pcm = NULL;
    }

    fprintf(stderr, "[tinyalsa] no working device found – falling back to OSS\n");
#endif

    // --- OSS fallback ---
    int dsp = open("/dev/dsp", O_WRONLY);
    if (dsp < 0) {
        perror("/dev/dsp open failed");
        free(adev);
        return NULL;
    }

    adev->dsp_fd = dsp;

    if (ioctl(dsp, SNDCTL_DSP_SPEED, &rate) < 0)
        perror("SNDCTL_DSP_SPEED");

    int fmt = (bits == 16) ? AFMT_S16_LE : AFMT_U8;
    if (ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt) < 0)
        perror("SNDCTL_DSP_SETFMT");

    if (ioctl(dsp, SNDCTL_DSP_CHANNELS, &channels) < 0)
        perror("SNDCTL_DSP_CHANNELS");

    fprintf(stderr,
        "[OSS] opened /dev/dsp (%dch %dHz %dbit)\n",
        channels, rate, bits);

    return adev;
}

ssize_t audio_write(audio_device_t *adev, void *buf, size_t len)
{
#ifdef USE_TINYALSA
    if (adev->tinyalsa) {
        if (adev->bits == 8) {
            static int8_t tmpbuf[65536];
            if (len > sizeof(tmpbuf)) len = sizeof(tmpbuf);

            convert_u8_to_s8((uint8_t*)buf, tmpbuf, len);
            return pcm_write(adev->pcm, tmpbuf, len);
        }
        return pcm_write(adev->pcm, buf, len);
    }
#endif
    return write(adev->dsp_fd, buf, len);
}


void audio_close(audio_device_t *adev) {
    if (!adev) return;
    if (adev->tinyalsa) {
#ifdef USE_TINYALSA
        pcm_close(adev->pcm);
#endif
    } else {
        close(adev->dsp_fd);
    }
    free(adev);
}

typedef struct {
    struct timeval start;
    double video_time;    // seconds of video frames displayed
} avsync_t;

static inline uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ((uint64_t)ts.tv_sec * 1000000ULL) + ts.tv_nsec / 1000;
}

//fps output for debug
#ifdef DEBUG
static struct timespec fps_timer_start;
static int frame_count = 0;

void fps_debug_init() {
    clock_gettime(CLOCK_REALTIME, &fps_timer_start);
    frame_count = 0;
}

void fps_debug_update() {
    frame_count++;
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    double elapsed = (now.tv_sec - fps_timer_start.tv_sec) +
                     (now.tv_nsec - fps_timer_start.tv_nsec) / 1e9;
    if (elapsed >= 1.0) { // update approximately once per second
        double fps = frame_count / elapsed;
        fprintf(stderr, "[DEBUG] FPS: %.1f\n", fps);
        frame_count = 0;
        fps_timer_start = now;
    }
}
#endif

#pragma pack(push,1)
typedef struct {
    uint32_t biSize;
    int32_t  biWidth;
    int32_t  biHeight;
    uint16_t biPlanes;
    uint16_t biBitCount;
    uint32_t biCompression;
    uint32_t biSizeImage;
    int32_t  biXPelsPerMeter;
    int32_t  biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
} BITMAPINFOHEADER;
#pragma pack(pop)

static void fourcc_to_upper_str(uint32_t fourcc, char out[5]) {
    out[0] = (fourcc >> 0)  & 0xFF;
    out[1] = (fourcc >> 8)  & 0xFF;
    out[2] = (fourcc >> 16) & 0xFF;
    out[3] = (fourcc >> 24) & 0xFF;
    out[4] = '\0';

    for (int i = 0; i < 4; i++) {
        if (out[i] >= 'a' && out[i] <= 'z')
            out[i] -= 32;  // uppercase
    }
}

static const char *XVID_ALIASES[] = {
    "XVID", "DIVX", "DX50", "XVID", "DIV3", "FMP4", NULL
};

static const char *MJPG_ALIASES[] = {
    "MJPG", "JPEG", "JPG ", "AVDJ", NULL
};

static bool list_contains(const char *fourcc, const char *list[]) {
    for (int i = 0; list[i]; i++) {
        if (strncmp(fourcc, list[i], 4) == 0)
            return true;
    }
    return false;
}

const char *codec_name_from_fourcc(uint32_t fourcc) {
    char f[5];
    fourcc_to_upper_str(fourcc, f);
    // Debugging output to verify the conversion
    //printf("Converted FourCC: %s\n", f);
    
    // Video types
    if (list_contains(f, XVID_ALIASES)) return "XVID";
    if (list_contains(f, MJPG_ALIASES)) return "MJPG";
    return "UNKNOWN";
}

static const char *audio_codec_from_wavtag(uint32_t tag) {
    switch (tag) {
        case 0x0001: return "PCM";
        case 0x0055: return "MP3";
        case 0x0007: return "LAW";      // (optional: µ-law)
        case 0x0006: return "ALAW";     // (optional)
        default:     return "UNKNOWN";
    }
}

static int mpeg_bitrates[2][3][16] = {
/* MPEG1 */ {
    /* Layer I   */ {0,32,64,96,128,160,192,224,256,288,320,352,384,416,448,0},
    /* Layer II  */ {0,32,48,56, 64, 80, 96,112,128,160,192,224,256,320,384,0},
    /* Layer III */ {0,32,40,48, 56, 64, 80, 96,112,128,160,192,224,256,320,0}
},
/* MPEG2/2.5 */ {
    /* Layer I   */ {0,32,48,56, 64, 80, 96,112,128,144,160,176,192,224,256,0},
    /* Layer II  */ {0,8,16, 24, 32, 40, 48, 56, 64, 80, 96,112,128,144,160,0},
    /* Layer III */ {0,8,16, 24, 32, 40, 48, 56, 64, 80, 96,112,128,144,160,0}
}
};

int mp3_parse_bitrate(const unsigned char h[4]) {
    if ((h[0] != 0xFF) || ((h[1] & 0xE0) != 0xE0))
        return 0; // not a frame

    int version_id = (h[1] >> 3) & 3; // 3=MPEG1, 2=MPEG2, 0=MPEG2.5
    int layer_id   = (h[1] >> 1) & 3; // 3=Layer I, 2=Layer II, 1=Layer III
    int br_index   = (h[2] >> 4) & 0x0F;

    if (layer_id == 0 || br_index == 0x0F)
        return 0;

    int version = (version_id == 3) ? 0 : 1;      // 0=MPEG1, 1=MPEG2/2.5
    int layer   = 3 - layer_id;                  // map to 0,1,2

    int kbps = mpeg_bitrates[version][layer][br_index];
    return kbps * 1000; // convert to bits/sec
}

uint32_t avi_detect_mp3_bitrate(avi_t *avi) {
    if (avi->audio_codec != 0x0055) // not MP3
        return 0;

    FILE *f = avi->f;
    long pos = avi->movi_pos;

    unsigned char h[4];

    // Scan first few chunks in movi
    for (int i = 0; i < 20; i++) {
        fseek(f, pos, SEEK_SET);

        char tag[5]={0};
        if (fread(tag,1,4,f)!=4) return 0;

        uint32_t size = read_u32_le(f);
        long data_pos = ftell(f);

        // audio chunks typically end with "wb"
        if (tag[2]=='w' && tag[3]=='b') {
            fread(h,1,4,f);
            int br = mp3_parse_bitrate(h);
            if (br > 0)
                return br;
        }
        pos = data_pos + size + (size&1);
    }
    return 0;
}

// Robust AVI open: find hdrl/strl/strf for vids and movi list.
avi_t* avi_open(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror("fopen"); return NULL; }

    char id[5] = {0};
    if (fread(id,1,4,f) != 4) { fclose(f); return NULL; }
    if (strncmp(id, "RIFF", 4) != 0) { fprintf(stderr, "Not RIFF"); fclose(f); return NULL; }
    uint32_t riff_size = read_u32_le(f); (void)riff_size;
    if (fread(id,1,4,f) != 4) { fclose(f); return NULL; }
    if (strncmp(id, "AVI ", 4) != 0) { fprintf(stderr, "Not AVI"); fclose(f); return NULL; }

    int width = 0, height = 0;
    long movi_pos = 0, movi_size = 0;
    long idx1_pos = 0, idx1_size = 0;
    double fps = 0.0;
    uint32_t total_frames = 0;
    uint32_t video_codec = 0, audio_codec = 0;
    int video_stream_index = -1, audio_stream_index = -1;
    int stream_index = 0;
    uint32_t audio_sample_rate = 0;
	uint16_t audio_channels = 0;
	uint16_t audio_bits_per_sample = 0;

    while (!feof(f)) {
        char chunk[5] = {0};
        if (fread(chunk,1,4,f) != 4) break;
        uint32_t size = read_u32_le(f);
        long payload_pos = ftell(f);
        long next = payload_pos + size + (size & 1 ? 1 : 0);

        if (strncmp(chunk, "LIST", 4) == 0) {
            char listtype[5] = {0};
            if (fread(listtype,1,4,f) != 4) break;

            if (strncmp(listtype, "hdrl", 4) == 0) {
                long hdrl_end = payload_pos + size;
                while (ftell(f) < hdrl_end) {
                    char sid[5] = {0};
                    if (fread(sid,1,4,f) != 4) break;
                    uint32_t ssize = read_u32_le(f);
                    long s_payload = ftell(f);
                    long s_next = s_payload + ssize + (ssize & 1 ? 1 : 0);

                    if (strncmp(sid, "avih", 4) == 0) {
                        /* Main AVI header */
                        uint32_t us_per_frame = read_u32_le(f);
                        fps = (us_per_frame > 0) ? (1000000.0 / us_per_frame) : 0.0;
                        fseek(f, 12, SEEK_CUR); // skip maxBytesPerSec etc.
                        total_frames = read_u32_le(f);
                        fseek(f, s_next, SEEK_SET);
                    } else if (strncmp(sid, "LIST", 4) == 0) {
                        char sltype[5] = {0};
                        if (fread(sltype,1,4,f) != 4) break;

                        if (strncmp(sltype, "strl", 4) == 0) {
                            long strl_end = s_payload + ssize;
                            int is_video = 0, is_audio = 0;

                            while (ftell(f) < strl_end) {
                                char csid[5] = {0};
                                if (fread(csid,1,4,f) != 4) break;
                                uint32_t csize = read_u32_le(f);
                                long c_payload = ftell(f);
                                long c_next = c_payload + csize + (csize & 1 ? 1 : 0);

                                if (strncmp(csid, "strh", 4) == 0) {
                                    uint32_t fccType = read_u32_le(f);
                                    uint32_t fccHandler = read_u32_le(f);
                                    if (fccType == 0x73646976) { // 'vids'
                                        is_video = 1;
                                        video_codec = fccHandler;
                                        video_stream_index = stream_index;
                                    } else if (fccType == 0x73647561) { // 'auds'
                                        is_audio = 1;
                                        audio_codec = fccHandler;
                                        audio_stream_index = stream_index;
                                    }
                                    fseek(f, c_next, SEEK_SET);
                                } else if (strncmp(csid, "strf", 4) == 0 && is_video) {
                                    BITMAPINFOHEADER bih;
                                    if (csize >= sizeof(bih) && fread(&bih, sizeof(bih), 1, f) == 1) {
                                        width = bih.biWidth;
                                        height = bih.biHeight;
                                    }
                                    fseek(f, c_next, SEEK_SET); 

								}   else if (strncmp(csid, "strf", 4) == 0 && is_audio) {
										/* Audio stream format (WAVEFORMATEX) */
										struct {
										uint16_t wFormatTag;
										uint16_t nChannels;
										uint32_t nSamplesPerSec;
										uint32_t nAvgBytesPerSec;
										uint16_t nBlockAlign;
										uint16_t wBitsPerSample;
										// (optional) uint16_t cbSize;
										} wf;

										if (csize >= sizeof(wf) && fread(&wf, sizeof(wf), 1, f) == 1) {
											audio_sample_rate = wf.nSamplesPerSec;
											audio_channels = wf.nChannels;
											audio_bits_per_sample = wf.wBitsPerSample;
											// NEW: override audio_codec with actual format tag
											audio_codec = wf.wFormatTag;
										} else {
											// fallback if short read
											audio_sample_rate = 0;
											audio_channels = 0;
											audio_bits_per_sample = 0;
										}

										fseek(f, c_next, SEEK_SET);
								} else {
                                    fseek(f, c_next, SEEK_SET);
                                }
                            }
                            stream_index++;
                        } else fseek(f, s_next, SEEK_SET);
                    } else fseek(f, s_next, SEEK_SET);
                }
            } else if (strncmp(listtype, "movi", 4) == 0) {
                movi_pos = payload_pos + 4;
                movi_size = size - 4;
            } else fseek(f, next, SEEK_SET);
        } else if (strncmp(chunk, "idx1", 4) == 0) {
            idx1_pos = ftell(f);
            idx1_size = size;
            			
			// must seek past padding if any
			//long after = idx1_pos + size;      
            fseek(f, size, SEEK_CUR);
        }
        else fseek(f, next, SEEK_SET);
    }
    if (movi_pos == 0 || width == 0 || height == 0) {
        fprintf(stderr, "Failed to find video stream\n");
        fclose(f);
        return NULL;
    }
    avi_t *avi = malloc(sizeof(avi_t));
    avi->idx1_pos = idx1_pos;
	avi->idx1_size = idx1_size;
    avi->f = f;
    avi->movi_pos = movi_pos;
    avi->movi_size = movi_size;
    avi->width = width;
    avi->height = height;
    avi->fps = fps;
    avi->total_frames = total_frames;
    avi->video_codec = video_codec;
    avi->audio_codec = audio_codec;
    avi->video_stream_index = video_stream_index;
    avi->audio_stream_index = audio_stream_index;

	const char *vcodec_name = codec_name_from_fourcc(video_codec);
	const char *acodec_name = audio_codec_from_wavtag(audio_codec);

	strncpy(avi->video_codec_name, vcodec_name, sizeof(avi->video_codec_name) - 1);
	strncpy(avi->audio_codec_name, acodec_name, sizeof(avi->audio_codec_name) - 1);
	avi->video_codec_name[sizeof(avi->video_codec_name) - 1] = '\0';
	avi->audio_codec_name[sizeof(avi->audio_codec_name) - 1] = '\0';
	avi->audio_bits_per_sample = audio_bits_per_sample;
	avi->audio_sample_rate = audio_sample_rate;
	avi->audio_channels = audio_channels;

	if (strncmp(avi->audio_codec_name, "MP3", 3) == 0) {
		avi->audio_bits_per_sample = 16;
	}
#ifdef DEBUG
	printf("[AVI] Width=%d Height=%d\n", width, height);
	printf("[AVI] movi_pos=%ld movi_size=%ld\n", movi_pos, movi_size);
	printf("[AVI] fps=%.2f total_frames=%u\n", fps, total_frames);
	printf("[AVI] video_codec=0x%08x (%s) audio_codec=0x%08x (%s)\n",
       video_codec, avi->video_codec_name,
       audio_codec, avi->audio_codec_name);
	printf("[AVI] video_stream_index=%d audio_stream_index=%d\n",
       video_stream_index, audio_stream_index);

	printf("[AVI] idx1_pos=%ld idx1_size=%ld\n", idx1_pos, idx1_size);
		avi->mp3_bit_rate = avi_detect_mp3_bitrate(avi);
       
	if (avi->audio_bits_per_sample) {
		printf("[AVI] audio_sample_rate=%u Hz channels=%u bits_per_sample=%u\n",
           avi->audio_sample_rate, avi->audio_channels, avi->audio_bits_per_sample);
	} 
	if (avi->mp3_bit_rate){
		printf("[AVI] MP3 bitrate: %u kbps\n", avi->mp3_bit_rate/1000);
    }
#endif 
	//for seek functions
	if (idx1_pos && idx1_size >= 16) {
		avi->index_count = idx1_size / 16;
		
		avi->index = calloc(avi->index_count, sizeof(avi_idx1_entry));
		if (!avi->index) {
			fprintf(stderr, "Out of memory while allocating idx1 table\n");
			fclose(f);
			free(avi);
			return NULL;
		}

		fseek(f, idx1_pos, SEEK_SET);

		for (size_t i = 0; i < avi->index_count; i++) {
			avi_idx1_entry e;
			e.chunk_id = read_u32_le(f);
			e.flags    = read_u32_le(f);
			e.offset   = read_u32_le(f);
			e.size     = read_u32_le(f);

			avi->index[i] = e;
		}
	} else {
		avi->index = NULL;
		avi->index_count = 0;
	}
#ifdef DEBUG	
	printf("IDX1 at offset %ld, size %ld, entries: %zu\n",
       avi->idx1_pos, avi->idx1_size, avi->index_count);
	for (size_t i = 0; i < avi->index_count && i < 10; i++) { // show the first 10 entries
		printf("Entry %zu: chunk_id=0x%08x, flags=0x%08x, offset=%u, size=%u\n",
           i, avi->index[i].chunk_id, avi->index[i].flags,
           avi->index[i].offset, avi->index[i].size);
	}
#endif

    fseek(f, movi_pos, SEEK_SET);
    return avi;
}

//optimized for speed
size_t avi_read_next_chunk(avi_t *avi, char id_out[5], uint8_t *buf, size_t maxbuf, uint32_t *out_size) {
    
    FILE *f = avi->f;
    long cur = ftell(f); // optional: can be removed entirely if not used elsewhere
    long end = avi->movi_pos + avi->movi_size;
    if (cur >= end) return 0;
    // Read ID + size in one call
    uint8_t header[8];
    if (fread(header, 1, 8, f) != 8)
        return 0;
    uint32_t size = header[4] | (header[5] << 8) | (header[6] << 16) | (header[7] << 24);
    // Copy ID to output
    memcpy(id_out, header, 4);
    id_out[4] = '\0';
    // Limit to buffer
    if (size > maxbuf)
        size = (uint32_t)maxbuf;
    // Read chunk payload
    size_t r = fread(buf, 1, size, f);
    // Skip 1 byte if padding (alignment)
    if (size & 1)
        fgetc(f); //faster than fseek(f,1,SEEK_CUR)
    if (out_size)
        *out_size = size;
    return r;
}

/* Xvid wrapper */
typedef struct { void *handle; int width, height; } xvid_decoder_t;

int xvid_decoder_init(xvid_decoder_t *dec, int width, int height) {
    if (!dec) return -1;
    memset(dec, 0, sizeof(*dec));
    dec->width = width; dec->height = height;

    xvid_gbl_init_t ginit;
    memset(&ginit, 0, sizeof(ginit));
    ginit.version = XVID_VERSION;
    xvid_global(NULL, XVID_GBL_INIT, &ginit, NULL);

    xvid_dec_create_t param;
    memset(&param, 0, sizeof(param));
    param.version = XVID_VERSION;
    param.width = width;
    param.height = height;
#ifdef DEBUG    
    printf("[DBG] sizeof(xvid_dec_create_t) = %zu\n", sizeof(xvid_dec_create_t));
#endif
    int ret = xvid_decore(NULL, XVID_DEC_CREATE, &param, NULL);
    if (ret < 0) {
        fprintf(stderr, "xvid_decore: XVID_DEC_CREATE failed (%d)", ret);
        return -1;
    }
    dec->handle = param.handle;
    return 0;
}

int xvid_decoder_decode_to_bgr(xvid_decoder_t *dec, const uint8_t *bs,
						int bs_len, uint8_t *out_bgr, int out_stride) {

    if (!dec || !dec->handle) return -1;
    xvid_dec_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.version = XVID_VERSION;
    frame.bitstream = (uint8_t*)bs;
    frame.length = bs_len;
    frame.output.plane[0] = out_bgr;
    frame.output.stride[0] = out_stride;
    frame.output.csp = XVID_CSP_BGR;
    int ret = xvid_decore(dec->handle, XVID_DEC_DECODE, &frame, NULL);
    return ret;
}

void xvid_decoder_destroy(xvid_decoder_t *dec) {
    if (dec && dec->handle) {
        xvid_decore(dec->handle, XVID_DEC_DESTROY, NULL, NULL);
        dec->handle = NULL;
    }
}

int mjpeg_decode_to_bgr(const uint8_t *bs, int bs_len,
						uint8_t *out_bgr, int out_stride) {
    if (!bs || !out_bgr) return -1;
    int w, h, channels;
    // stb_image loader to RGB
    uint8_t *rgb = stbi_load_from_memory(bs, bs_len, &w, &h, &channels, 3);
    if (!rgb) {
        fprintf(stderr, "[ERROR] MJPEG decode failed: %s\n", stbi_failure_reason());
        return -1;
    }

    //convert RGB -> BGR
    for (int y = 0; y < h; y++) {
        uint8_t *src = rgb + y * w * 3;
        uint8_t *dst = out_bgr + y * out_stride;
        for (int x = 0; x < w; x++) {
            dst[x*3 + 0] = src[x*3 + 2]; // B
            dst[x*3 + 1] = src[x*3 + 1]; // G
            dst[x*3 + 2] = src[x*3 + 0]; // R
        }
    }

    stbi_image_free(rgb);
    return 0;
}

int decode_frame_auto(avi_t *avi, xvid_decoder_t *dec,
                      const uint8_t *bs, int bs_len,
                      uint8_t *out_bgr, int out_stride){
    if (!avi || !bs || !out_bgr) return -1;

    if (strncmp(avi->video_codec_name, "MJPG", 4) == 0) {
        return mjpeg_decode_to_bgr(bs, bs_len, out_bgr, out_stride);
    }
    else {
        return xvid_decoder_decode_to_bgr(dec, bs, bs_len, out_bgr, out_stride);
    }
}

static void scale_bgrx32(uint8_t *src, int sw, int sh, int sstride,
                         uint8_t *dst, int dw, int dh, int dstride) {
    for (int y = 0; y < dh; y++) {
        int sy = (int)((long)y * sh / dh);
        uint8_t *drow = dst + y * dstride;
        uint8_t *srow = src + sy * sstride;
        for (int x = 0; x < dw; x++) {
            int sx = (int)((long)x * sw / dw);
            *(uint32_t*)(drow + x * 4) = *(uint32_t*)(srow + sx * 4);
        }
    }
}

// Convert 24-bit BGR (packed) to 32-bit BGRX (B G R 0)
static void convert_bgr24_to_bgrx32(const uint8_t *in24, uint8_t *out32, int w, int h)
{
    // in24 layout: B G R B G R ...
    // out32 layout: B G R X B G R X ...
    int in_stride = w * 3;
    int out_stride = w * 4;
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = in24 + y * in_stride;
        uint8_t *dst = out32 + y * out_stride;
        for (int x = 0; x < w; ++x) {
            dst[0] = src[0]; // B
            dst[1] = src[1]; // G
            dst[2] = src[2]; // R
            dst[3] = 0x00;   // X / alpha padding
            src += 3;
            dst += 4;
        }
    }
}


int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "Usage: %s file.avi", argv[0]); return 1; }

    avi_t *avi = avi_open(argv[1]);
    if (!avi) { fprintf(stderr, "Failed to open AVI"); return 1; }
    
    int window_width = avi->width;
	int window_height = avi->height;
	if (window_width <= 0 || window_height <= 0) {
        fprintf(stderr, "Invalid AVI dimensions\n");
        return 1;
    }
	
	// allocate frame buffers once (24-bit BGR and 32-bit BGRX)
    size_t bgr24_bytes = (size_t)window_width * window_height * 3;
    uint8_t *bgr_frame = malloc(bgr24_bytes);
    if (!bgr_frame) {
        fprintf(stderr, "OOM: bgr_frame\n");
        // cleanup avi
        return 1;
    }
    
    size_t bgr32_bytes = (size_t)window_width * window_height * 4;
    uint8_t *bgr32_buf = malloc(bgr32_bytes);
    if (!bgr32_buf) {
        fprintf(stderr, "OOM: bgr32_buf\n");
        free(bgr_frame);
        // cleanup avi
        return 1;
    } //black window - no video
    
    const size_t CHUNK_MAX = 1024*1024;
    uint8_t *chunk_buf = malloc(CHUNK_MAX);
    if (!chunk_buf) {
        fprintf(stderr, "OOM: chunk_buf\n");
        free(bgr32_buf);
        free(bgr_frame);
        fclose(avi->f); 
        free(avi);
        return 1;
    }

   	// X11 init
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { 
		perror("XOpenDisplay"); 
		free(chunk_buf);
        free(bgr32_buf);
        free(bgr_frame);
		fclose(avi->f); 
		free(avi); 
		return 1; 
	}
    int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), 
			0, 0, window_width, window_height, 0, BlackPixel(dpy, screen), 
			WhitePixel(dpy, screen));
    XSelectInput(dpy, win, ExposureMask | KeyPressMask| ButtonPressMask | ButtonReleaseMask | StructureNotifyMask);
    char title[256]; snprintf(title, sizeof(title), "xvidplayer - %s", argv[1]);
    XStoreName(dpy, win, title);
    XSetIconName(dpy, win, title);
    
    XMapWindow(dpy, win);
    GC gc = DefaultGC(dpy, screen);

	// xvid decoder init (assume function exists)
    xvid_decoder_t dec;
    if (xvid_decoder_init(&dec, window_width, window_height) < 0) {
        fprintf(stderr, "Xvid init failed"); 
        XCloseDisplay(dpy); 
        free(chunk_buf);
        free(bgr32_buf);
        free(bgr_frame);
        fclose(avi->f); 
        free(avi); 
        return 1;
    }
    // --- MP3 playback buffer ---
	#define MP3BUF_MAX (1024*1024)
	uint8_t mp3buf[MP3BUF_MAX];
	size_t mp3buf_len = 0;
	//short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME * 2]; // stereo
	//mp3dec_frame_info_t info;
    // mp3 decoder
    mp3dec_t mp3d;
    mp3dec_init(&mp3d);
    
    // audio device
	audio_device_t *adev = audio_open(avi->audio_sample_rate, avi->audio_channels, avi->audio_bits_per_sample);
	if (!adev) { fprintf(stderr, "Failed to open audio device\n"); return 1; }
	
	// playback state
	Bool paused = false;
	Bool quit = false;
    uint32_t chunk_size;
    char id[5]; 
    id[4] = '\0'; // keep it NULL-terminated for debugging/printing
    
    fprintf(stderr, "Start playback...\n");
#ifdef DEBUG    
	fps_debug_init();
#endif	

	struct timespec next_frame_time;
	clock_gettime(CLOCK_REALTIME, &next_frame_time);
	avsync_t avsync_state;
	gettimeofday(&avsync_state.start, NULL);
	avsync_state.video_time = 0;
	
	uint64_t start_t = now_us();
	double frame_duration_us = 1000000.0 / avi->fps;
	uint64_t next_frame_t = start_t;
	int frame_index = 0;
    
    // reuse scaling buffer where possible to avoid repeated malloc/free. We'll allocate on-demand for different sizes.
    uint8_t *scaled_buf = NULL;
    int scaled_buf_w = 0, scaled_buf_h = 0;
    
    // main loop
    int xfd = ConnectionNumber(dpy);
    uint32_t next_chunk_id = 0;    // save chunk_id for jump
	size_t next_chunk_size = 0;    // store chunk size for jump

   	while (!quit) {
		// process pending X events first (non-blocking)
		while (XPending(dpy)) {
			XEvent ev;
			XNextEvent(dpy, &ev);
			if (ev.type == ConfigureNotify) {
				XConfigureEvent xce = ev.xconfigure;
				window_width = xce.width;
				window_height = xce.height;
				//resized = 1;
			} else if (ev.type == KeyPress) {
				KeySym key = XLookupKeysym(&ev.xkey, 0);
				if (key == XK_q) {
					//if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_RESET, 0);  //stop the sound *immediately*
					quit = true;
				}
				else if (key == XK_space) {
					paused = !paused;
					if (paused) {
						//if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_RESET, 0);  // stop the sound *immediately*
					} else {

						struct timespec ts;
						clock_gettime(CLOCK_REALTIME, &ts);
						next_frame_t = ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000ULL;
					}
				}
			}
			else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
				int mouse_x = ev.xbutton.x;
				if (avi && avi->total_frames > 0) {
					size_t target_frame = (size_t)((double)mouse_x / window_width * avi->total_frames);
					if (target_frame >= avi->total_frames) target_frame = avi->total_frames - 1;

					// Find video chunk index i
					size_t frame_count = 0;
					size_t vid_idx = 0;
					for (size_t i = 0; i < avi->index_count; i++) {
						avi_idx1_entry *e = &avi->index[i];
						if (e->chunk_id == 0x63643030) { // '00dc'
							if (frame_count == target_frame) {
								vid_idx = i;
								break;
							}
							frame_count++;
						}
					}

					avi->video_idx = vid_idx;     // set the next chunk to be read
					avi->seek_pending = 1;        // flag for read-loop

					// Save chunk info for the next iteration
					next_chunk_size = avi->index[vid_idx].size;
					next_chunk_id = avi->index[vid_idx].chunk_id;
					
					// Reset Xvid decoder
					xvid_decoder_destroy(&dec);
					if (xvid_decoder_init(&dec, avi->width, avi->height) < 0) {
						fprintf(stderr, "Failed to reinit Xvid decoder after jump\n");
						quit = true;
					}
					// Clear buffers
					memset(bgr_frame, 0, avi->width * avi->height * 3);
					memset(bgr32_buf, 0, avi->width * avi->height * 4);
					frame_index = target_frame;
					// Reset timing
					uint64_t now = now_us();
					start_t = now;
					next_frame_t = start_t;
				
					fprintf(stderr, "Jump complete: target frame %zu (idx %zu)\n", target_frame, vid_idx);
				}
			}


		}	//XPending
		
		if (paused) {
            // Wait for XEvent or a short timeout without busy-looping.
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(xfd, &rfds);
            struct timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 20000; // 20 ms wakeups to keep UI responsive
            int sel = select(xfd + 1, &rfds, NULL, NULL, &tv);
            if (sel > 0) {
                // X event(s) available; loop will process them
                continue;
            } else {
                // timeout -> continue to next iteration
                continue;
            }
        }
        // Read next chunk (video or audio)
		if (avi->seek_pending) {
			avi_idx1_entry *e = &avi->index[avi->video_idx];

			// Seek fil til denne chunk
			fseek(avi->f, avi->movi_pos + e->offset, SEEK_SET);

			// Sæt chunk info til næste iteration
			next_chunk_size = e->size;
			next_chunk_id = e->chunk_id;

			avi->seek_pending = 0;  // jump håndteret
		} else {
			// normal avi_read_next_chunk()
			int read_ret = avi_read_next_chunk(avi, id, chunk_buf, CHUNK_MAX, &chunk_size);
			//fprintf(stderr, "CHUNK id=%c%c%c%c size=%u\n", id[0], id[1], id[2], id[3], chunk_size);    
			if (read_ret <= 0) {
				// end-of-file or error: break loop (or loop/seek depending on desired behavior)
#ifdef DEBUG            
            fprintf(stderr, "[DBG] avi_read_next_chunk returned <=0, skipping this chunk\n");
#endif            
				continue;
			}
		
		}
       
        //int read_ret = avi_read_next_chunk(avi, id, chunk_buf, CHUNK_MAX, &chunk_size);


        id[4] = '\0'; // ensure string-safe
		
		// AUDIO CHUNKS
		if (strncmp(id, "01wb", 4) == 0 || strncmp(id, "01xa", 4) == 0) {
			// PCM audio
			if (avi && strncmp(avi->audio_codec_name, "PCM", 3) == 0) {
				 // write raw PCM to device
				 if (chunk_size > 0) {
					if (audio_write(adev, chunk_buf, chunk_size) < 0) {
					// if (robust_write(dsp, chunk_buf, chunk_size) < 0) {
                        perror("write(dsp) failed for PCM audio");
                        // handle error: continue but avoid infinite loop
                    }
                }
            }
			// MP3 audio (decode & write PCM)
            if (avi && strncmp(avi->audio_codec_name, "MP3", 3) == 0) {
				// MP3 playback buffer
				// max bytes we collect from AVI-chunks
				short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME * 2]; // stereo
				mp3dec_frame_info_t info;
				if (chunk_size + mp3buf_len > MP3BUF_MAX) {
					fprintf(stderr, "MP3 buffer overflow, dropping data\n");
					mp3buf_len = 0; // reset buffer
				}
				memcpy(mp3buf + mp3buf_len, chunk_buf, chunk_size);
				mp3buf_len += chunk_size;

				size_t buf_pos = 0;
				while (buf_pos < mp3buf_len) {
					int samples = mp3dec_decode_frame(&mp3d,
						mp3buf + buf_pos, mp3buf_len - buf_pos, pcm, &info);
					if (samples > 0) {
						int out_bytes = samples * info.channels * sizeof(short);
						if (audio_write(adev, pcm, out_bytes) < 0) {
						//if (robust_write(dsp, pcm, out_bytes) < 0) {
							perror("write(dsp) failed");
						}
					}
					if (info.frame_bytes > 0) {
						buf_pos += info.frame_bytes;
					} else {
						break;
					}
				}
				if (buf_pos < mp3buf_len && buf_pos > 0) {
					memmove(mp3buf, mp3buf + buf_pos, mp3buf_len - buf_pos);
					mp3buf_len -= buf_pos;
				} else if (buf_pos == mp3buf_len) {
					mp3buf_len = 0;
				}
#ifdef DEBUG				
				fps_debug_update(); 
#endif				
				continue; 
            }

			
#ifdef DEBUG
			fps_debug_update();
#endif
            continue; // go read next chunk; don't attempt to treat audio as video
        }

		// VIDEO CHUNKS: typical ids "00dc" / "00db"
		if (strncmp(id, "00dc", 4) == 0 || strncmp(id, "00db", 4) == 0) {
			// Decode into 24-bit BGR frame buffer (bgr_frame)
			int ret = decode_frame_auto(avi, &dec, chunk_buf, chunk_size, bgr_frame, avi->width*3);
			if (ret < 0) {
				// decode failed; skip
#ifdef DEBUG
                fps_debug_update();
#endif
				continue;
			}
			// convert 24-bit BGR -> 32-bit BGRX (bgr32_buf) for scaling/XImage usage
            convert_bgr24_to_bgrx32(bgr_frame, bgr32_buf, avi->width, avi->height);
            int draw_w = (window_width > 0) ? window_width : avi->width;
            int draw_h = (window_height > 0) ? window_height : avi->height;

            uint8_t *frame_data = bgr32_buf;
            int src_stride = avi->width * 4;
            int dst_stride = draw_w * 4;
            // if we need scaling, allocate (or reuse) a scaled buffer and scale into it
            if (draw_w != avi->width || draw_h != avi->height) {
                if (scaled_buf == NULL || scaled_buf_w != draw_w || scaled_buf_h != draw_h) {
                    free(scaled_buf);
                    scaled_buf = malloc((size_t)draw_w * draw_h * 4);
                    if (!scaled_buf) {
                        fprintf(stderr, "OOM: scaled_buf for %dx%d\n", draw_w, draw_h);
                        // fallback to drawing without scaling (center/clip)
                        draw_w = avi->width;
                        draw_h = avi->height;
                        frame_data = bgr32_buf;
                        dst_stride = draw_w * 4;
                    } else {
                        scaled_buf_w = draw_w;
                        scaled_buf_h = draw_h;
                    }
                }
                if (scaled_buf) {
                    scale_bgrx32(bgr32_buf, avi->width, avi->height, src_stride,
                                 scaled_buf, draw_w, draw_h, dst_stride);
                    frame_data = scaled_buf;
                }
            }
         
			XImage *img = XCreateImage(dpy,
                                       DefaultVisual(dpy, screen),
                                       DefaultDepth(dpy, screen),
                                       ZPixmap,
                                       0,
                                       (char*)frame_data,
                                       draw_w, draw_h,
                                       32,
                                       dst_stride);
			if (!img) return 0;
			if (img) {
				//char *ptr = img->data; // store it

				XPutImage(dpy, win, gc, img, 0, 0, 0, 0, draw_w, draw_h);

				img->data = NULL;  // prevent double free
				XDestroyImage(img);
			}
#ifdef DEBUG
            // update debug fps
            fps_debug_update();
#endif
			avi->video_idx++;
			frame_index++;
			next_frame_t = start_t + (uint64_t)(frame_index * frame_duration_us);

			uint64_t now = now_us();
			if (now < next_frame_t) {
				usleep(next_frame_t - now);   // sleep only until next frame deadline
			}
			/*if (now > next_frame_t + 50000) {  // video >50ms bagud
				fprintf(stderr, "Skipping frame to resync\n");
				continue; // skip drawing this one
			}*/
            continue;
        }
        
        // Unknown chunk: just update fps counter and continue
#ifdef DEBUG
		fps_debug_update();
#endif
	} // main loop                            

    /* cleanup */
    audio_close(adev);

    free(bgr_frame);
    free(chunk_buf);
    xvid_decoder_destroy(&dec);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    fclose(avi->f);
    free(avi);
    return 0;
}
