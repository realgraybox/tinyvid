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
 * ASF (.wmv, .asf, .wma) files for wmvplay (and tinyvid); included by
 * aviplay.c unless it is built with NO_ASF.
 *
 * An ASF file is a header object (the streams: a BITMAPINFOHEADER or a
 * WAVEFORMATEX each, as in AVI), then a data object of packets of one
 * size. A packet holds payloads: pieces of the streams' media objects (a
 * video frame, a block of sound), each with the object's number, its
 * size and presentation time (ms), and where in the object the piece
 * goes; a frame larger than a packet is split over several. The packets
 * are read once when the file is opened: the first video stream and the
 * first sound stream become aviplay's chunk lists, a chunk a media object
 * (made of its pieces' places in the file), each with its time.
 *
 * Sound with "audio spread" error correction (WMA) is scrambled in blocks
 * across a span of objects; it is put back in order when read. Files with
 * DRM (content encryption) are refused.
 */

/* the objects' GUIDs, as they are in the file */
static const uint8_t ASF_HEADER[16] = { 0x30,0x26,0xB2,0x75,0x8E,0x66,0xCF,0x11,
                                        0xA6,0xD9,0x00,0xAA,0x00,0x62,0xCE,0x6C };
static const uint8_t ASF_DATA[16] = { 0x36,0x26,0xB2,0x75,0x8E,0x66,0xCF,0x11,
                                      0xA6,0xD9,0x00,0xAA,0x00,0x62,0xCE,0x6C };
static const uint8_t ASF_FILE_PROPS[16] = { 0xA1,0xDC,0xAB,0x8C,0x47,0xA9,0xCF,0x11,
                                            0x8E,0xE4,0x00,0xC0,0x0C,0x20,0x53,0x65 };
static const uint8_t ASF_STREAM_PROPS[16] = { 0x91,0x07,0xDC,0xB7,0xB7,0xA9,0xCF,0x11,
                                              0x8E,0xE6,0x00,0xC0,0x0C,0x20,0x53,0x65 };
static const uint8_t ASF_HEADER_EXT[16] = { 0xB5,0x03,0xBF,0x5F,0x2E,0xA9,0xCF,0x11,
                                            0x8E,0xE3,0x00,0xC0,0x0C,0x20,0x53,0x65 };
static const uint8_t ASF_EXT_STREAM_PROPS[16] = { 0xCB,0xA5,0xE6,0x14,0x72,0xC6,0x32,0x43,
                                                  0x83,0x99,0xA9,0x69,0x52,0x06,0x5B,0x5A };
static const uint8_t ASF_AUDIO[16] = { 0x40,0x9E,0x69,0xF8,0x4D,0x5B,0xCF,0x11,
                                       0xA8,0xFD,0x00,0x80,0x5F,0x5C,0x44,0x2B };
static const uint8_t ASF_VIDEO[16] = { 0xC0,0xEF,0x19,0xBC,0x4D,0x5B,0xCF,0x11,
                                       0xA8,0xFD,0x00,0x80,0x5F,0x5C,0x44,0x2B };
static const uint8_t ASF_AUDIO_SPREAD[16] = { 0x50,0xCD,0xC3,0xBF,0x8F,0x61,0xCF,0x11,
                                              0x8B,0xB2,0x00,0xAA,0x00,0xB4,0xE2,0x20 };
static const uint8_t ASF_DRM[16] = { 0xFB,0xB3,0x11,0x22,0x23,0xBD,0xD2,0x11,
                                     0xB4,0xB7,0x00,0xA0,0xC9,0x55,0xFC,0x6E };
static const uint8_t ASF_DRM_EXT[16] = { 0x14,0xE6,0x8A,0x29,0x22,0x26,0x17,0x4C,
                                         0xB9,0x35,0xDA,0xE0,0x7E,0xE9,0x28,0x9C };

#define ASF_MAX_HEADER (16u << 20)

/* the stream being taken as video and as sound, while the packets are read */
typedef struct {
    int      num;                   /* stream number (1..127), 0: none */
    int      mon;                   /* the media object being put together */
    uint32_t have;                  /* its bytes so far */
    int      open;
    uint32_t *time;                 /* presentation time (ms) of each chunk */
    int      ntime;
} asf_st_t;

static struct {
    uint32_t packet_size;
    long long preroll;              /* ms */
    long long duration;             /* 100 ns */
    double   frame_time;            /* 100 ns, from the extended properties */
    int      ext_num;               /* (its stream) */
    asf_st_t v, a;
    int      drm;
    /* audio spread: objects of ds_packet * ds_span bytes, blocks of ds_chunk */
    int      ds_span, ds_packet, ds_chunk;
    uint8_t  *ds_buf;
    /* the video streams the header describes: the first with frames is played */
    int      nvid, vnum[8];
    uint8_t  *vprops[8];            /* (each one's type-specific data) */
    uint32_t vlen[8];
} ASF;

static void asf_vfree(void)
{
    while (ASF.nvid > 0)
        free(ASF.vprops[--ASF.nvid]);
}

static void fragment_add(clist_t *l, foff_t pos, uint32_t len)
{
    if (l->nf == l->fcap) {
        l->fcap = l->fcap ? l->fcap * 2 : 4096;
        l->fpos = xrealloc(l->fpos, (size_t)l->fcap * sizeof(*l->fpos));
        l->flen = xrealloc(l->flen, (size_t)l->fcap * sizeof(*l->flen));
    }
    l->fpos[l->nf] = pos;
    l->flen[l->nf] = len;
    l->nf++;
}

/* Take video stream i (of those the header describes) as the video */
static void asf_video(int i)
{
    const uint8_t *t = ASF.vprops[i];
    uint32_t tlen = ASF.vlen[i];
    const uint8_t *bi = t + 11;
    uint32_t bisize = rd32(bi);

    avi.width = (int)rd32(bi + 4);
    avi.height = (int)rd32(bi + 8);
    if (avi.height < 0)
        avi.height = -avi.height;
    avi.fourcc = rd32(bi + 16);
    if (bisize > 40 && bisize <= tlen - 11 && bisize - 40 < 65536) {
        int n = (int)(bisize - 40);
        avi.v_extra = xrealloc(NULL, (size_t)n + 64);
        memcpy(avi.v_extra, bi + 40, (size_t)n);
        memset(avi.v_extra + n, 0, 64);
        avi.v_extra_len = n;
    }
    ASF.v.num = ASF.vnum[i];
}

/* A stream's description: video (BITMAPINFOHEADER) or sound (WAVEFORMATEX) */
static void asf_stream_props(const uint8_t *p, uint32_t len)
{
    uint32_t tlen, elen;
    int num;
    const uint8_t *t;

    if (len < 78)
        return;
    tlen = rd32(p + 64);
    elen = rd32(p + 68);
    num = rd16(p + 72) & 0x7F;
    if ((uint64_t)tlen + elen + 78 > len)
        return;
    t = p + 78;
    if (!memcmp(p + 24, ASF_VIDEO, 16) && tlen >= 11 + 40) {
        int i;
        for (i = 0; i < ASF.nvid && ASF.vnum[i] != num; i++)
            ;
        if (i < ASF.nvid || ASF.nvid == 8)
            return;
        ASF.vnum[i] = num;
        ASF.vlen[i] = tlen;
        ASF.vprops[i] = xrealloc(NULL, tlen);
        memcpy(ASF.vprops[i], t, tlen);
        ASF.nvid++;
    } else if (!memcmp(p + 24, ASF_AUDIO, 16) && !ASF.a.num && tlen >= 16) {
        int extra = tlen >= 18 ? rd16(t + 16) : 0;
        avi.a_tag = rd16(t);
        avi.a_channels = rd16(t + 2);
        avi.a_srate = (int)rd32(t + 4);
        avi.a_avgbytes = rd32(t + 8);
        avi.a_align = rd16(t + 12);
        avi.a_bits = rd16(t + 14);
        if (extra > (int)tlen - 18)
            extra = (int)tlen - 18;
        if (extra > (int)sizeof(avi.a_extra))
            extra = (int)sizeof(avi.a_extra);
        if (extra > 0) {
            memcpy(avi.a_extra, t + 18, (size_t)extra);
            avi.a_extra_len = extra;
        }
        if (!memcmp(p + 40, ASF_AUDIO_SPREAD, 16) && elen >= 5) {
            const uint8_t *e = t + tlen;
            ASF.ds_span = e[0];
            ASF.ds_packet = rd16(e + 1);
            ASF.ds_chunk = rd16(e + 3);
            if (ASF.ds_span <= 1 || ASF.ds_chunk <= 0 || ASF.ds_packet <= 0 ||
                ASF.ds_packet % ASF.ds_chunk || ASF.ds_packet * ASF.ds_span > (1 << 20))
                ASF.ds_span = 0;    /* not scrambled (or not as it should be) */
        }
        ASF.a.num = num;
    }
}

/* The header extension: extended stream properties (a frame rate, and a
 * stream's properties for streams the header itself doesn't describe) */
static void asf_header_ext(const uint8_t *p, uint32_t len)
{
    uint32_t at = 46;
    while (at + 24 <= len) {
        uint64_t sz = (uint64_t)rd64(p + at);
        const uint8_t *o = p + at;
        if (sz < 24 || sz > len - at)
            break;
        if (!memcmp(o, ASF_EXT_STREAM_PROPS, 16) && sz >= 88) {
            int num = rd16(o + 72) & 0x7F, names = rd16(o + 84), pes = rd16(o + 86), k;
            uint32_t q = 88;
            double tpf = (double)(uint64_t)rd64(o + 76);
            if (tpf > 0 && !ASF.frame_time) {
                ASF.frame_time = tpf;
                ASF.ext_num = num;
            }
            for (k = 0; k < names && q + 4 <= sz; k++)
                q += 4 + rd16(o + q + 2);
            for (k = 0; k < pes && q + 22 <= sz; k++)
                q += 22 + rd32(o + q + 18);
            if (q + 24 <= sz && !memcmp(o + q, ASF_STREAM_PROPS, 16))
                asf_stream_props(o + q, (uint32_t)(sz - q));
        } else if (!memcmp(o, ASF_DRM, 16) || !memcmp(o, ASF_DRM_EXT, 16)) {
            ASF.drm = 1;
        }
        at += (uint32_t)sz;
    }
}

static uint32_t asf_var(const uint8_t *p, uint32_t *i, int type)
{
    uint32_t v = 0;
    switch (type) {
    case 1: v = p[*i]; *i += 1; break;
    case 2: v = rd16(p + *i); *i += 2; break;
    case 3: v = rd32(p + *i); *i += 4; break;
    }
    return v;
}

/* A piece of media object mon of stream s: off bytes into it, len bytes
 * at pos in the file. size: the whole object's; time in ms. */
static void asf_piece(int s, int mon, uint32_t off, uint32_t size, uint32_t time,
                      int key, foff_t pos, uint32_t len)
{
    asf_st_t *st;
    clist_t *l;

    if (!ASF.v.num && s != ASF.a.num) { /* the first video stream with frames */
        int i;
        for (i = 0; i < ASF.nvid && ASF.vnum[i] != s; i++)
            ;
        if (i < ASF.nvid && len)
            asf_video(i);
    }
    st = s == ASF.v.num ? &ASF.v : s == ASF.a.num ? &ASF.a : NULL;
    if (!st || !len)
        return;
    l = st == &ASF.v ? &avi.v : &avi.a;
    if (off == 0 || !st->open || mon != st->mon) {
        if (off != 0)               /* its start was lost (damage): skip it */
            return;
        if ((st->ntime & 4095) == 0)
            st->time = xrealloc(st->time, ((size_t)st->ntime + 4096) * sizeof(uint32_t));
        st->time[st->ntime++] = time;
        clist_add(l, (foff_t)l->nf, 0, st == &ASF.v ? (key ? KEY_YES : KEY_NO) : KEY_YES);
        st->mon = mon;
        st->have = 0;
        st->open = 1;
    } else if (off != st->have) {   /* a piece missing: the object ends here */
        st->open = 0;
        return;
    }
    if (st->have + len > size && size)
        len = size - st->have;      /* (pieces longer than the object) */
    fragment_add(l, pos, len);
    st->have += len;
    l->c[l->n - 1].size = st->have;
    if (st->have > l->max)
        l->max = st->have;
    if (size && st->have >= size)
        st->open = 0;
}

/* One data packet, read at pos */
/* A packet's send time (ms), for packets with error correction data. */
static uint32_t asf_send(const uint8_t *p)
{
    uint32_t i = 5;
    int flags = p[3];
    asf_var(p, &i, (flags >> 5) & 3);
    asf_var(p, &i, (flags >> 1) & 3);
    asf_var(p, &i, (flags >> 3) & 3);
    return rd32(p + i);
}

/* Whether p starts as packets with error correction data do; with 'follow',
 * also sent no earlier than 'last' and at most a minute after it. */
static int asf_ec(const uint8_t *p, int follow, uint32_t last)
{
    uint32_t t;
    if (p[0] != 0x82 || p[1] || p[2])
        return 0;
    if (!follow)
        return 1;
    t = asf_send(p);
    return t >= last && t - last <= 60000;
}

static void asf_packet(const uint8_t *p, uint32_t psize, foff_t pos)
{
    uint32_t i = 0, plen, pad, end, n = 1, k;
    int flags, prop, lt = 0;

    if (p[0] & 0x80) {              /* error correction data */
        if (p[0] & 0x60)
            return;
        i = 1 + (p[0] & 0x0F);
    }
    if (i + 2 > psize)
        return;
    flags = p[i++];
    prop = p[i++];
    if (i + 14 > psize)
        return;
    plen = asf_var(p, &i, (flags >> 5) & 3);
    asf_var(p, &i, (flags >> 1) & 3);   /* sequence */
    pad = asf_var(p, &i, (flags >> 3) & 3);
    i += 6;                         /* send time, duration */
    if (!plen || plen > psize)
        plen = psize;
    if (pad > plen)
        return;
    end = plen - pad;
    if (flags & 1) {
        if (i >= end)
            return;
        n = p[i] & 0x3F;
        lt = p[i] >> 6;
        i++;
    }
    for (k = 0; k < n && i < end; k++) {
        int sn = p[i] & 0x7F, key = p[i] >> 7, mon;
        uint32_t off, rlen, len, size = 0, time = 0;
        i++;
        if (i + 12 > end)
            return;
        mon = (int)asf_var(p, &i, (prop >> 4) & 3);
        off = asf_var(p, &i, (prop >> 2) & 3);
        rlen = asf_var(p, &i, prop & 3);
        if (rlen == 1) {            /* compressed: off is the time, then a delta */
            uint32_t delta, j, t;
            if (i >= end)
                return;
            delta = p[i++];
            len = (flags & 1) ? asf_var(p, &i, lt) : end - i;
            if (len > end - i)
                return;
            for (j = i, t = off; j < i + len;) {    /* whole objects, each after its size */
                uint32_t sl = p[j++];
                if (j + sl > i + len)
                    break;
                asf_piece(sn, mon++, 0, sl, t, key, pos + j, sl);
                j += sl;
                t += delta;
            }
            i += len;
            continue;
        }
        if (rlen > end - i)
            return;
        if (rlen >= 8) {
            size = rd32(p + i);
            time = rd32(p + i + 4);
        }
        i += rlen;
        len = (flags & 1) ? asf_var(p, &i, lt) : end - i;
        if (len > end - i)
            return;
        asf_piece(sn, mon & 0xFF, off, size, time, key, pos + i, len);
        i += len;
    }
}

/* The frames per second of the video: from the extended properties, else
 * from the frames' times (ms) */
static double asf_fps(void)
{
    static const double common[] = { 24000.0 / 1001, 24, 25, 30000.0 / 1001, 30,
                                     50, 60000.0 / 1001, 60, 15, 12.5, 10 };
    double fps = 0;
    int k;
    if (ASF.frame_time > 0 && (ASF.ext_num == ASF.v.num || !ASF.ext_num))
        fps = 1e7 / ASF.frame_time;
    else if (ASF.v.ntime > 1) {
        /* the two most common neighbouring gaps between frames, over the
         * first thousand (ms times: 29.97 fps is 33 and 34 apart), their
         * mean; dropped frames make other gaps, which are not counted */
        int n = ASF.v.ntime < 1000 ? ASF.v.ntime : 1000, best = 0, count[256];
        memset(count, 0, sizeof(count));
        for (k = 1; k < n; k++) {
            uint32_t d = ASF.v.time[k] - ASF.v.time[k - 1];
            if (d > 0 && d < 256)
                count[d]++;
        }
        for (k = 2; k < 256; k++)
            if (count[k] + count[k - 1] > count[best] + count[best ? best - 1 : 0])
                best = k;
        if (best && count[best] + count[best - 1])
            fps = 1000.0 * (count[best] + count[best - 1]) /
                  ((double)best * count[best] + (double)(best - 1) * count[best - 1]);
    }
    for (k = 0; k < (int)(sizeof(common) / sizeof(common[0])); k++)
        if (fps > 0 && (fps / common[k] > 0.995 && fps / common[k] < 1.005))
            return common[k];
    return fps;
}

static int asf_open(const char *path)
{
    uint8_t h[30], *hdr = NULL, *buf = NULL;
    uint64_t hsize;
    uint32_t count, at, k, block, send = 0;
    int ec = -1;
    foff_t data, data_end, pos;

    memset(&ASF, 0, sizeof(ASF));
    avi.asf = 1;
    if (seek_to(avi.f, 0) != 0 || fread(h, 1, 30, avi.f) != 30)
        return -1;
    hsize = (uint64_t)rd64(h + 16);
    count = rd32(h + 24);
    if (hsize < 30 || hsize > ASF_MAX_HEADER || (foff_t)hsize > avi.file_size) {
        fprintf(stderr, "%s: a damaged ASF header\n", path);
        return -1;
    }
    hdr = xrealloc(NULL, (size_t)hsize);
    if (seek_to(avi.f, 0) != 0 || fread(hdr, 1, (size_t)hsize, avi.f) != hsize) {
        free(hdr);
        return -1;
    }
    for (at = 30, k = 0; k < count && at + 24 <= hsize; k++) {
        uint64_t sz = (uint64_t)rd64(hdr + at + 16);
        const uint8_t *o = hdr + at;
        if (sz < 24 || sz > hsize - at)
            break;
        if (!memcmp(o, ASF_FILE_PROPS, 16) && sz >= 104) {
            ASF.duration = rd64(o + 64);
            ASF.preroll = rd64(o + 80);
            ASF.packet_size = rd32(o + 92);
            if (rd32(o + 96) != ASF.packet_size)
                ASF.packet_size = 0;    /* packets of their own sizes: not ASF as written */
        } else if (!memcmp(o, ASF_STREAM_PROPS, 16)) {
            asf_stream_props(o, (uint32_t)sz);
        } else if (!memcmp(o, ASF_HEADER_EXT, 16)) {
            asf_header_ext(o, (uint32_t)sz);
        } else if (!memcmp(o, ASF_DRM, 16) || !memcmp(o, ASF_DRM_EXT, 16)) {
            ASF.drm = 1;
        }
        at += (uint32_t)sz;
    }
    free(hdr);
    if (ASF.drm) {
        fprintf(stderr, "%s: protected (DRM), not played\n", path);
        return -1;
    }
    if (!ASF.nvid) {
        fprintf(stderr, "%s: no video stream found%s\n", path, ASF.a.num ? ", sound only" : "");
        return -1;
    }
    if (ASF.packet_size < 32 || ASF.packet_size > (1 << 20)) {
        fprintf(stderr, "%s: ASF packets of no fixed size, not played\n", path);
        return -1;
    }

    if (ASF.nvid == 1)
        asf_video(0);

    /* the data object, then its packets, read a block at a time */
    data = (foff_t)hsize;
    if (seek_to(avi.f, data) != 0 || fread(h, 1, 24, avi.f) != 24 || memcmp(h, ASF_DATA, 16)) {
        fprintf(stderr, "%s: no ASF data object\n", path);
        return -1;
    }
    data_end = data + (foff_t)(uint64_t)rd64(h + 16);
    if (data_end <= data + 50 || data_end > avi.file_size)
        data_end = avi.file_size;   /* (a recording cut off, or size 0 when streamed) */
    block = ASF.packet_size * (65536 / ASF.packet_size + 2);
    buf = xrealloc(NULL, block);
    for (pos = data + 50; pos + ASF.packet_size <= data_end;) {
        uint32_t want = (uint32_t)(data_end - pos < (foff_t)block ? data_end - pos : block), got, j, k;
        if (seek_to(avi.f, pos) != 0 || (got = (uint32_t)fread(buf, 1, want, avi.f)) < ASF.packet_size)
            break;
        for (j = 0; j + ASF.packet_size <= got; j += ASF.packet_size) {
            if (ec < 0)
                ec = asf_ec(buf, 0, 0);
            if (ec > 0 && !asf_ec(buf + j, 0, 0)) {
                /* not where the header says: some writers space their packets
                 * wider than they declare; on to the next one that follows */
                for (k = j + 1; k + 18 <= got && !asf_ec(buf + k, 1, send); k++)
                    ;
                if (k + ASF.packet_size > got)
                    break;
                j = k;
            }
            asf_packet(buf + j, ASF.packet_size, pos + j);
            if (ec > 0)
                send = asf_send(buf + j);
        }
        if (!j && got < want)
            break;
        pos += j ? j : got - 17;
        if (got < want && j + ASF.packet_size > got)
            break;
    }
    free(buf);
    if (!ASF.v.num)
        asf_video(0);               /* (for what it holds, to say so) */
    asf_vfree();
    if (!avi.v.n) {
        fprintf(stderr, "%s: no video frames\n", path);
        return -1;
    }

    /* each frame's place on the screen, and each sound chunk's first sample,
     * from their times (the preroll is the file's 0) */
    avi.fps = asf_fps();
    if (avi.fps <= 0.5 || avi.fps > 1000)
        avi.fps = 25;
    avi.v_disp = xrealloc(NULL, (size_t)avi.v.n * sizeof(int32_t));
    for (k = 0; k < (uint32_t)avi.v.n; k++) {
        double t = ((double)ASF.v.time[k] - (double)ASF.preroll) / 1000.0 * avi.fps;
        avi.v_disp[k] = (int32_t)(t < 0 ? t - 0.5 : t + 0.5);
        if (k && avi.v_disp[k] <= avi.v_disp[k - 1])  /* (ms rounding) */
            avi.v_disp[k] = avi.v_disp[k - 1] + 1;
    }
    avi.v_ordered = 1;
    avi.vstream = 0;
    if (avi.a.n) {
        double t0 = ((double)ASF.a.time[0] - (double)ASF.preroll) / 1000.0;
        int64_t bytes = 0;
        avi.a_start = xrealloc(NULL, (size_t)avi.a.n * sizeof(int64_t));
        for (k = 0; k < (uint32_t)avi.a.n; k++) {
            double s;
            /* constant rate: from the bytes, exact; but WMA Pro: its own
             * times (a packet's is that of the first frame that begins in
             * it, where the decoder begins after a jump) */
            if (avi.a_avgbytes && avi.a_tag != 0x0162)
                s = t0 * avi.a_srate + (double)bytes * avi.a_srate / avi.a_avgbytes;
            else
                s = ((double)ASF.a.time[k] - (double)ASF.preroll) / 1000.0 * avi.a_srate;
            avi.a_start[k] = (int64_t)(s < 0 ? s - 0.5 : s + 0.5);
            bytes += avi.a.c[k].size;
        }
        avi.astream = 1;
    }
    free(ASF.v.time);
    free(ASF.a.time);
    ASF.v.time = ASF.a.time = NULL;
    return 0;
}

/* Sound with audio spread: put an object's blocks back in order */
static void asf_unspread(uint8_t *b, int len)
{
    int total = ASF.ds_packet * ASF.ds_span, off;
    if (!ASF.ds_span || len != total)
        return;
    ASF.ds_buf = xrealloc(ASF.ds_buf, (size_t)total);
    for (off = 0; off < total; off += ASF.ds_chunk) {
        int c = off / ASF.ds_chunk, row = c / ASF.ds_span, col = c % ASF.ds_span;
        int idx = row + col * ASF.ds_packet / ASF.ds_chunk;
        memcpy(ASF.ds_buf + off, b + idx * ASF.ds_chunk, (size_t)ASF.ds_chunk);
    }
    memcpy(b, ASF.ds_buf, (size_t)total);
}
