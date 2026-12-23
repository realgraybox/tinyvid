/*
 * Copyright (C) 2026 M. Glargaard, aka graybox
 *
 * This software is provided "as-is", without any express or implied
 * warranty. In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would
 *    be appreciated but is not required.
 *
 * 2. Altered source versions must be plainly marked as such, and must not
 *    be misrepresented as being the original software.
 *
 * 3. This notice may not be removed or altered from any source distribution.
 */
/*
 * m12dump.c: decode an MPEG-1/2 video file to raw planes.
 *
 *   m12dump [options] file [out.yuv]        "-" or nothing: no output
 *     -c N    feed N bytes at a time (default 65536)
 *     -i      a line about each frame (stderr)
 *     -b      skip every B picture
 *     -r FMT  write RGB instead: bgra, 565 or 555
 *     -s N    a jump: after N frames m12_reset(d, 1), and on from there
 *
 * Takes bare video streams, and program streams (the first video stream in
 * them). The planes are written in the size as shown, chrominance rounded up,
 * as ffmpeg -f rawvideo does.
 *
 * Written by Claude (Anthropic). Same license as mpeg12dec.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mpeg12dec.h"

static FILE *out;
static int info, skip_b, rgb = -1, frames, errors;

static void write_frame(const m12_dec *d, const m12_frame *f)
{
    const m12_seq *s = m12_sequence(d);
    int p, y;

    if (info)
        fprintf(stderr, "frame %d: %c tref %d fields %d%s%s pts %lld\n", frames,
                " IPB"[f->type], f->temporal_reference, f->fields,
                f->interlaced ? " interlaced" : "", f->skipped ? " skipped" : "",
                (long long)f->pts);
    frames++;
    if (rgb >= 0) {
        int stride = s->width * (rgb == M12_BGRA32 ? 4 : 2);
        uint8_t *m = malloc((size_t)stride * s->height);
        if (!m)
            exit(2);
        m12_to_rgb(d, f, m, stride, rgb);
        if (out)
            fwrite(m, (size_t)stride, (size_t)s->height, out);
        free(m);
        return;
    }
    if (!out)
        return;
    for (p = 0; p < 3; p++) {
        int w = p ? (s->width + 1) / 2 : s->width;
        int h = p && s->chroma == 420 ? (s->height + 1) / 2 : s->height;
        for (y = 0; y < h; y++)
            fwrite(f->plane[p] + (size_t)y * f->stride[p], 1, (size_t)w, out);
    }
}

/* Take what there is. 0: more data, please */
static int run(m12_dec *d, int limit)
{
    for (;;) {
        switch (m12_next(d)) {
        case M12_MORE:
            return 0;
        case M12_SEQUENCE:
            if (info) {
                const m12_seq *s = m12_sequence(d);
                fprintf(stderr, "sequence: MPEG-%d %dx%d (%dx%d) %d/%d fps, pixel %d:%d, "
                        "%d bytes/s, %d, matrix %d%s\n", 1 + s->mpeg2, s->width, s->height,
                        s->coded_width, s->coded_height, s->fps_num, s->fps_den, s->par_num,
                        s->par_den, s->byte_rate, s->chroma, s->matrix,
                        s->decodable ? "" : ", not decodable");
            }
            break;
        case M12_PICTURE:
            if (skip_b && m12_type(d) == M12_B)
                m12_skip(d);
            break;
        case M12_FRAME:
            write_frame(d, m12_frame_get(d));
            if (frames == limit)
                return 2;
            break;
        case M12_ERROR:
            errors++;
            fprintf(stderr, "out of memory\n");
            return 1;
        case M12_END:
            return 1;
        }
    }
}

typedef struct { uint8_t *data; long len, pos; int ps, id, left; int64_t pts; } input;

/* The next piece of video, at most n bytes; its time stamp */
static int next_piece(input *in, const uint8_t **p, int n, int64_t *pts)
{
    const uint8_t *b = in->data;
    *pts = M12_NO_PTS;
    while (in->ps && !in->left) {       /* ISO 13818-1 packets, just enough */
        long i = in->pos, len;
        while (i + 6 <= in->len && !(b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1 && b[i + 3] >= 0xB9))
            i++;
        if (i + 9 > in->len)
            return 0;
        in->pos = i + 4;
        if (b[i + 3] < 0xBB)
            continue;
        len = b[i + 4] << 8 | b[i + 5];
        in->pos = i + 6 + len;
        if ((b[i + 3] & 0xF0) != 0xE0 || (in->id && b[i + 3] != in->id) || in->pos > in->len)
            continue;
        in->id = b[i + 3];
        i += 6;
        if ((b[i] & 0xC0) == 0x80) {
            if (b[i + 1] & 0x80)
                in->pts = (int64_t)(b[i + 3] >> 1 & 7) << 30 | b[i + 4] << 22 |
                          (b[i + 5] >> 1) << 15 | b[i + 6] << 7 | b[i + 7] >> 1;
            i += 3 + b[i + 2];
        } else {
            while (i < in->pos && b[i] == 0xFF)
                i++;
            if ((b[i] & 0xC0) == 0x40)
                i += 2;
            if ((b[i] & 0xE0) == 0x20) {
                in->pts = (int64_t)(b[i] >> 1 & 7) << 30 | b[i + 1] << 22 |
                          (b[i + 2] >> 1) << 15 | b[i + 3] << 7 | b[i + 4] >> 1;
                i += b[i] & 0x10 ? 10 : 5;
            } else {
                i++;
            }
        }
        if (i < in->pos) {
            in->left = (int)(in->pos - i);
            in->pos = i;
        }
    }
    if (!in->ps)
        in->left = in->len - in->pos > 0x40000000 ? 0x40000000 : (int)(in->len - in->pos);
    if (n > in->left)
        n = in->left;
    *p = b + in->pos;
    in->pos += n;
    in->left -= n;
    *pts = in->pts;
    in->pts = M12_NO_PTS;
    return n;
}

int main(int argc, char **argv)
{
    int chunk = 65536, jump = -1, i, n, r = 0;
    const uint8_t *p;
    int64_t pts;
    input in;
    FILE *f;
    m12_dec *d;

    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-i")) info = 1;
        else if (!strcmp(argv[i], "-b")) skip_b = 1;
        else if (i + 1 < argc && !strcmp(argv[i], "-c")) chunk = atoi(argv[++i]);
        else if (i + 1 < argc && !strcmp(argv[i], "-s")) jump = atoi(argv[++i]);
        else if (i + 1 < argc && !strcmp(argv[i], "-r")) {
            i++;
            rgb = !strcmp(argv[i], "565") ? M12_RGB565 : !strcmp(argv[i], "555") ? M12_RGB555 : M12_BGRA32;
        } else return fprintf(stderr, "what is %s?\n", argv[i]), 2;
    }
    if (i >= argc || chunk < 1)
        return fprintf(stderr, "usage: m12dump [-c bytes] [-i] [-b] [-r bgra|565|555] [-s frames] file [out]\n"), 2;
    if (!(f = fopen(argv[i], "rb")))
        return perror(argv[i]), 2;
    memset(&in, 0, sizeof(in));
    in.pts = M12_NO_PTS;
    fseek(f, 0, SEEK_END);
    in.len = ftell(f);
    rewind(f);
    in.data = malloc((size_t)in.len + 32);
    if (!in.data || fread(in.data, 1, (size_t)in.len, f) != (size_t)in.len)
        return 2;
    memset(in.data + in.len, 0, 32);
    fclose(f);
    in.ps = in.len > 4 && in.data[2] == 1 && in.data[3] == 0xBA;
    if (i + 1 < argc && strcmp(argv[i + 1], "-") && !(out = fopen(argv[i + 1], "wb")))
        return perror(argv[i + 1]), 2;

    d = m12_create();
    if (!d)
        return 2;
    while (r != 1 && (n = next_piece(&in, &p, chunk, &pts)) > 0) {
        m12_feed(d, p, n, pts);
        r = run(d, jump);
        if (r == 2) {
            m12_reset(d, 1);
            jump = -1;
        }
    }
    if (r != 1) {
        m12_flush(d);
        run(d, -1);
    }
    m12_destroy(d);
    free(in.data);
    if (out)
        fclose(out);
    fprintf(stderr, "%d frames\n", frames);
    return errors != 0;
}
