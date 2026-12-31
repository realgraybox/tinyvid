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
 * QuickTime (.mov) and MP4-family files for mp4play (and tinyvid);
 * included by aviplay.c unless it is built with NO_MOV (aviplay).
 *
 * A QuickTime file holds its media in 'mdat' and describes it in 'moov':
 * per track, a sample description (the codec) and sample tables saying
 * where each sample is (chunk offsets, samples per chunk, sample sizes),
 * which are key frames and how long each lasts. The first video track and
 * the first sound track become aviplay's chunk lists, as an AVI index
 * would; decoding, jumps and timing are then aviplay's own.
 *
 *   video: MPEG-4 ASP ('mp4v', DivX, Xvid; stream headers from 'esds', 'glbl'),
 *          Motion-JPEG ('jpeg', 'mjpa', 'AVDJ', 'dmb1') unless MJPEG=0
 *   sound: PCM ('twos', 'sowt', 'raw ', 'NONE', 'lpcm' integer), u-law,
 *          A-law, Apple IMA4 ('ima4'), MP3 ('.mp3'), AC3 ('ac-3'), AAC-LC
 *          ('mp4a', with AAC=1; one access unit a chunk)
 *   kept for later: H.264's decoder configuration ('avcC')
 *
 * Of a track's edit list, its start is applied: a first edit starting
 * inside the media (the encoder delay of MP3 and AC3, the reordering
 * delay of B-frames) or after an empty edit (a track starting later).
 */

#define QT(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | \
                        (uint32_t)(c) << 8 | (uint32_t)(d))

/* A table atom's contents: after version/flags (and the entry count) */
typedef struct {
    uint8_t *p;
    uint32_t n;                     /* entries */
} qtab_t;

typedef struct {
    uint32_t handler;               /* 'vide', 'soun' */
    uint32_t timescale;
    uint8_t *sd;                    /* the first sample description */
    uint32_t sd_len;
    qtab_t   stts, stss, stsc, stsz, stco, ctts;
    uint32_t stsz_const;            /* all samples this size (0: a table) */
    int      co64, has_stss;
    long long shift;                /* edit list: media time shown at 0 */
    long long empty;                /* edit list: empty time first (movie scale) */
} qtrak_t;

static struct {
    uint32_t movie_scale;           /* mvhd: the edit lists' time scale */
    int      video, sound;          /* tracks taken */
    int      compressed;            /* 'cmov': compressed movie header */
    uint32_t sound_fmt;             /* a sound format not played, for the message */
    char     ref_vol[28], ref_file[256];  /* a reference movie's media file or URL */
    int      ref_url;
} QT;

#define QT_MAX_TABLE (256u << 20)   /* larger is not a real file */

/* len bytes at pos, or NULL */
static uint8_t *qt_load(foff_t pos, foff_t len)
{
    uint8_t *b;
    if (len <= 0 || len > QT_MAX_TABLE || pos + len > avi.file_size)
        return NULL;
    b = xrealloc(NULL, (size_t)len);
    if (seek_to(avi.f, pos) != 0 || fread(b, 1, (size_t)len, avi.f) != (size_t)len) {
        free(b);
        return NULL;
    }
    return b;
}

/* A sample table: entries of 'size' bytes after 'skip' header bytes */
static void qt_table(qtab_t *t, foff_t pos, foff_t len, int skip, int size)
{
    uint8_t *b = qt_load(pos, len);
    uint32_t n;
    free(t->p);
    t->p = NULL;
    t->n = 0;
    if (!b || len < skip)
        goto bad;
    n = be32(b + skip - 4);
    if (n > (uint32_t)((len - skip) / size))
        n = (uint32_t)((len - skip) / size);
    t->p = b;
    t->n = n;
    memmove(b, b + skip, (size_t)n * (size_t)size);
    return;
bad:
    free(b);
}

static void qt_free(qtrak_t *t)
{
    free(t->sd);
    free(t->stts.p);
    free(t->stss.p);
    free(t->stsc.p);
    free(t->stsz.p);
    free(t->stco.p);
    free(t->ctts.p);
    memset(t, 0, sizeof(*t));
}

/* The MPEG-4 decoder configuration (VOS/VOL headers) in an 'esds' atom's
 * descriptors: ES_Descriptor (3) > DecoderConfig (4) > DecSpecificInfo (5).
 * *obj: the DecoderConfig's object type (0x6B, 0x69: MPEG audio). */
static int qt_esds_dsi(const uint8_t *p, int n, const uint8_t **dsi, int *obj)
{
    int i = 4;                      /* version, flags */
    while (i + 2 <= n) {
        int tag = p[i++], len = 0, k;
        for (k = 0; k < 4 && i < n; k++) {
            int c = p[i++];
            len = len << 7 | (c & 127);
            if (!(c & 128))
                break;
        }
        if (tag == 3) {             /* ES_ID, flags, then what they say */
            int fl;
            if (i + 3 > n)
                return 0;
            fl = p[i + 2];
            i += 3;
            if (fl & 0x80) i += 2;
            if ((fl & 0x40) && i < n) i += 1 + p[i];
            if (fl & 0x20) i += 2;
        } else if (tag == 4) {      /* object type ... average bit rate */
            if (i < n)
                *obj = p[i];
            i += 13;
        } else if (tag == 5) {
            if (len > n - i)
                len = n - i;
            *dsi = p + i;
            return len > 0 ? len : 0;
        } else {
            i += len;
        }
    }
    return 0;
}

/* Sub-atoms of a sample description from offset 'from': find 'type' */
static const uint8_t *qt_sd_atom(const qtrak_t *t, uint32_t from, uint32_t type,
                                 uint32_t *len)
{
    uint32_t at = from;
    while (at + 8 <= t->sd_len) {
        uint32_t sz = be32(t->sd + at);
        if (sz < 8 || sz > t->sd_len - at)
            break;
        if (be32(t->sd + at + 4) == type) {
            *len = sz - 8;
            return t->sd + at + 8;
        }
        at += sz;
    }
    return NULL;
}

/* Samples in chunk c (from 0), from the samples-to-chunk table */
static uint32_t qt_spc(const qtrak_t *t, uint32_t c, uint32_t *run)
{
    while (*run + 1 < t->stsc.n && be32(t->stsc.p + 12 * (*run + 1)) <= c + 1)
        (*run)++;
    return t->stsc.n ? be32(t->stsc.p + 12 * *run + 4) : 0;
}

static foff_t qt_chunk_pos(const qtrak_t *t, uint32_t c)
{
    return t->co64 ? (foff_t)be64(t->stco.p + 8 * c) : (foff_t)be32(t->stco.p + 4 * c);
}

/* time-to-sample: the duration of the next n samples */
typedef struct { uint32_t e, left; } qtime_t;

static long long qt_advance(const qtrak_t *t, qtime_t *q, uint32_t n)
{
    long long d = 0;
    while (n && q->e < t->stts.n) {
        uint32_t cnt = be32(t->stts.p + 8 * q->e), delta = be32(t->stts.p + 8 * q->e + 4);
        uint32_t take;
        if (!q->left)
            q->left = cnt;
        take = n < q->left ? n : q->left;
        d += (long long)take * delta;
        n -= take;
        q->left -= take;
        if (!q->left)
            q->e++;
    }
    return d;
}

/* The edit list's start in the track's time scale: > 0 skips media, < 0
 * delays it */
static long long qt_start(const qtrak_t *t)
{
    long long e = 0;
    if (t->empty && QT.movie_scale)
        e = t->empty * t->timescale / QT.movie_scale;
    return t->shift - e;
}

/* The first video track: its codec, picture size and frames */
static void qt_video(qtrak_t *t)
{
    uint32_t c, run = 0, s = 0, k = 0, len, total = 0;
    long long dur = 0;
    const uint8_t *a;
    qtime_t q = { 0, 0 };

    if (t->sd_len < 86 || !t->stco.n || !t->stsc.n || !t->timescale)
        return;
    avi.fourcc = rd32(t->sd + 4);
    avi.width = be16(t->sd + 32);
    avi.height = be16(t->sd + 34);
    /* the MPEG-4 stream headers: in 'esds', or as they are in 'glbl'
     * (ffmpeg, for other codec tags than 'mp4v') */
    if ((a = qt_sd_atom(t, 86, QT('a','v','c','C'), &len)) && len >= 7 &&
        len < 65536) {              /* H.264: kept as it is */
        avi.v_extra = xrealloc(NULL, (size_t)len + 64);
        memcpy(avi.v_extra, a, (size_t)len);
        memset(avi.v_extra + len, 0, 64);
        avi.v_extra_len = (int)len;
    } else if ((a = qt_sd_atom(t, 86, QT('e','s','d','s'), &len)) ||
               (a = qt_sd_atom(t, 86, QT('g','l','b','l'), &len))) {
        const uint8_t *dsi = a;
        int obj = 0, n = a[-4] == 'e' ? qt_esds_dsi(a, (int)len, &dsi, &obj) : (int)len;
        if (n > 0) {
            avi.v_extra = xrealloc(NULL, (size_t)n + 64);
            memcpy(avi.v_extra, dsi, (size_t)n);
            memset(avi.v_extra + n, 0, 64);
            avi.v_extra_len = n;
        }
    }
    /* interlaced: 'fiel' says which field comes first (6, 14: bottom) */
    if ((a = qt_sd_atom(t, 86, QT('f','i','e','l'), &len)) && len >= 2 && a[0] == 2)
        avi.bottom_first = a[1] == 6 || a[1] == 14;
    if ((a = qt_sd_atom(t, 86, QT('p','a','s','p'), &len)) && len >= 8 &&
        be32(a) && be32(a + 4)) {
        avi.ar_x = (int)(avi.width * (double)be32(a) / be32(a + 4) + 0.5);
        avi.ar_y = avi.height;
    }

    for (c = 0; c < t->stco.n; c++) {
        uint32_t i, n = qt_spc(t, c, &run);
        foff_t pos = qt_chunk_pos(t, c);
        for (i = 0; i < n; i++, s++) {
            uint32_t size = t->stsz_const ? t->stsz_const
                          : s < t->stsz.n ? be32(t->stsz.p + 4 * s) : 0;
            int key = KEY_YES;
            if (!t->stsz_const && s >= t->stsz.n)
                goto done;
            if (pos + size > avi.file_size)
                goto done;              /* a cut-off file */
            if (t->has_stss) {
                while (k < t->stss.n && be32(t->stss.p + 4 * k) < s + 1)
                    k++;
                key = k < t->stss.n && be32(t->stss.p + 4 * k) == s + 1 ? KEY_YES : KEY_NO;
            } else if (video_codec_of(avi.fourcc) == VC_MPEG4) {
                key = KEY_UNKNOWN;      /* looked at when needed */
            }
            clist_add(&avi.v, pos, size, key);
            pos += size;
        }
    }
done:
    /* frame rate: from the sample durations (the average if they vary) */
    total = (uint32_t)avi.v.n;
    dur = qt_advance(t, &q, total);
    if (t->stts.n == 1 && be32(t->stts.p + 4))
        avi.fps = (double)t->timescale / be32(t->stts.p + 4);
    else if (dur > 0)
        avi.fps = (double)total * t->timescale / dur;
    if (avi.fps > 0) {              /* the edit list's start, in frames */
        double d = (double)qt_start(t) * avi.fps / t->timescale;
        if (d > -1000 && d < 1000)
            avi.v_delay = (int)(d + (d < 0 ? -0.5 : 0.5));
    }
    /* With composition offsets (B-frames): each sample's frame on the
     * screen, from its decoding time, its offset and the edit list, so a
     * picture is shown at its own time, also where a damaged sample gave
     * none (H.264). The offsets are taken as signed, as most readers do. */
    if (t->ctts.n && avi.fps > 0 && total) {
        qtime_t q2 = { 0, 0 };
        long long dts = 0, start = qt_start(t);
        uint32_t e = 0, left = 0, k;
        avi.v_disp = xrealloc(NULL, (size_t)total * sizeof(int32_t));
        for (k = 0; k < total; k++) {
            int32_t off = 0;
            double v;
            while (e < t->ctts.n && !left)
                if (!(left = be32(t->ctts.p + 8 * e)))
                    e++;
            if (e < t->ctts.n) {
                off = (int32_t)be32(t->ctts.p + 8 * e + 4);
                if (!--left)
                    e++;
            }
            v = (double)(dts + off - start) * avi.fps / t->timescale;
            avi.v_disp[k] = (int32_t)(v < 0 ? v - 0.5 : v + 0.5);
            dts += qt_advance(t, &q2, 1);
        }
    }
    avi.vstream = 0;
    QT.video = 1;
}

/* QuickTime sound formats -> aviplay.c's (WAVE tags, PCM variants) */
static int qt_sound_format(uint32_t fmt, int bits, uint32_t lpcm_flags)
{
    switch (fmt) {
    case QT('t','w','o','s'):           /* signed, big-endian */
        avi.a_pcm = bits == 8 ? PCM_S8 : PCM_BE16;
        return 0x0001;
    case QT('s','o','w','t'):           /* signed, little-endian */
        avi.a_pcm = bits == 8 ? PCM_S8 : 0;
        return 0x0001;
    case QT('r','a','w',' '):           /* unsigned 8 bit */
    case QT('N','O','N','E'):
        avi.a_pcm = bits == 8 ? 0 : PCM_BE16;
        return 0x0001;
    case QT('l','p','c','m'):           /* integer only; flags say the rest */
        if (lpcm_flags & 1)
            return 0;                   /* float */
        avi.a_pcm = bits == 8 ? ((lpcm_flags & 4) ? PCM_S8 : 0)
                              : ((lpcm_flags & 2) ? PCM_BE16 : 0);
        return 0x0001;
    case QT('u','l','a','w'):
        return 0x0007;
    case QT('a','l','a','w'):
        return 0x0006;
    case QT('i','m','a','4'):
        return TAG_IMA4;
    case QT('.','m','p','3'):
    case QT('m','s',0,'U'):
        return 0x0055;
    case QT('a','c','-','3'):
        return 0x2000;
    }
    return 0;
}

/* The first sound track: its format, and its samples as chunks of up to
 * QT_PIECE bytes, each with the time (in samples) it starts at */
#define QT_PIECE 65536

static void qt_sound(qtrak_t *t)
{
    uint32_t fmt, c, run = 0, s = 0, ver, spp = 0, bpf = 0, lpcm_flags = 0;
    uint32_t unit_bytes = 0, unit_samples = 1;
    long long time = 0;
    int one;                        /* a chunk a sample (AAC's access units) */
    qtime_t q = { 0, 0 };
    int bits, ch, rate, tag;

    if (t->sd_len < 36 || !t->stco.n || !t->stsc.n || !t->timescale)
        return;
    fmt = be32(t->sd + 4);
    ver = be16(t->sd + 16);
    ch = be16(t->sd + 24);
    bits = be16(t->sd + 26);
    rate = (int)(be32(t->sd + 32) >> 16);
    if (ver == 1 && t->sd_len >= 52) {
        spp = be32(t->sd + 36);         /* samples per packet */
        bpf = be32(t->sd + 44);         /* bytes per packet, all channels */
    } else if (ver == 2 && t->sd_len >= 72) {
        union { long long i; double d; } r;
        r.i = be64(t->sd + 40);
        rate = (int)(r.d + 0.5);
        ch = (int)be32(t->sd + 48);
        bits = (int)be32(t->sd + 56);
        lpcm_flags = be32(t->sd + 60);
        bpf = be32(t->sd + 64);
        spp = be32(t->sd + 68);
    }
    tag = qt_sound_format(fmt, bits, lpcm_flags);
    if (fmt == QT('m','p','4','a')) {
        /* MPEG-4 audio is AAC, unless its esds says MPEG-1/2 audio (MP3);
         * the esds follows the description, or is in its 'wave' atom */
        uint32_t from = ver == 1 ? 52 : ver == 2 ? 72 : 36, len, wl;
        const uint8_t *a = qt_sd_atom(t, from, QT('e','s','d','s'), &len), *dsi = NULL;
        const uint8_t *w = qt_sd_atom(t, from, QT('w','a','v','e'), &wl);
        int obj = 0, n = 0;
        if (!a && w) {              /* the atoms in 'wave' */
            uint32_t at = 0;
            while (at + 8 <= wl && !a) {
                uint32_t sz = be32(w + at);
                if (sz < 8 || sz > wl - at)
                    break;
                if (be32(w + at + 4) == QT('e','s','d','s')) {
                    a = w + at + 8;
                    len = sz - 8;
                }
                at += sz;
            }
        }
        if (a)
            n = qt_esds_dsi(a, (int)len, &dsi, &obj);
        (void)n;                    /* (without AAC: only obj) */
        if (obj == 0x6B || obj == 0x69)
            tag = 0x0055;
#ifdef WITH_AAC
        /* MPEG-4 audio, MPEG-2 AAC: the AudioSpecificConfig says the rest */
        else if ((obj == 0x40 || (obj >= 0x66 && obj <= 0x68)) && n >= 2 &&
                 n <= (int)sizeof(avi.a_cfg)) {
            tag = TAG_AAC;
            memcpy(avi.a_cfg, dsi, (size_t)n);
            avi.a_cfg_len = n;
        }
#endif
    }
    if (!tag || ch <= 0 || ch > 8 || rate <= 0) {
        QT.sound_fmt = fmt ? fmt : 1;
        return;
    }
    if (tag == 0x0006 || tag == 0x0007)
        bits = 8;                       /* often given as 16 */
    avi.a_tag = tag;
    avi.a_channels = ch;
    avi.a_srate = rate;
    avi.a_bits = tag == TAG_IMA4 ? 4 : bits;
    if (tag == 0x0001 || tag == 0x0006 || tag == 0x0007)
        avi.a_align = ch * ((bits + 7) / 8);
    else if (tag == TAG_IMA4)
        avi.a_align = 34 * ch;

    /* How many bytes a sample (as the tables count) takes, for tracks
     * whose sample size is constant. A size of 1 is QuickTime's old way:
     * a "sample" is one sample frame of sound, bytes per packet from the
     * version 1 description (IMA4: 64 samples in 34 bytes a channel). */
    if (t->stsz_const == 1) {
        if (tag == TAG_IMA4) {
            unit_samples = 64;
            unit_bytes = (uint32_t)avi.a_align;
        } else if (spp > 1 && bpf) {
            unit_samples = spp;
            unit_bytes = bpf;
        } else {
            unit_bytes = (uint32_t)avi.a_align;
        }
    } else if (t->stsz_const) {
        unit_bytes = t->stsz_const;
    }
    if (tag == TAG_IMA4 && unit_bytes != (uint32_t)avi.a_align)
        return;                         /* not the layout IMA4 has */
    if (avi.a_align && unit_bytes && unit_bytes % avi.a_align && tag != TAG_IMA4)
        unit_bytes = 0;                 /* sizes don't fit the format: */
    if (t->stsz_const && !unit_bytes)   /* nothing sensible to do */
        return;

    avi.a_start = NULL;
    one = tag == TAG_AAC;
    time = -qt_start(t);            /* the edit list's start */
    for (c = 0; c < t->stco.n; c++) {
        uint32_t n = qt_spc(t, c, &run), done = 0;
        foff_t pos = qt_chunk_pos(t, c);
        while (done < n) {
            uint32_t take = 0, bytes = 0;
            if (unit_bytes) {           /* whole units, up to QT_PIECE bytes */
                uint32_t units = (n - done) / unit_samples, most;
                if (!units)
                    break;
                most = QT_PIECE / unit_bytes ? QT_PIECE / unit_bytes : 1;
                if (units > most)
                    units = most;
                if (one)
                    units = 1;
                take = units * unit_samples;
                bytes = units * unit_bytes;
            } else {                    /* samples of their own sizes */
                while (done + take < n && s + take < t->stsz.n) {
                    uint32_t sz = be32(t->stsz.p + 4 * (s + take));
                    if (take && (bytes + sz > QT_PIECE || one))
                        break;
                    bytes += sz;
                    take++;
                }
                if (!take)
                    break;
            }
            if (pos + bytes > avi.file_size)
                goto done;              /* a cut-off file */
            if ((avi.a.n & 4095) == 0)
                avi.a_start = xrealloc(avi.a_start, ((size_t)avi.a.n + 4096) * sizeof(int64_t));
            {
                double v = (double)time * rate / t->timescale;
                avi.a_start[avi.a.n] = (int64_t)(v < 0 ? v - 0.5 : v + 0.5);
            }
            clist_add(&avi.a, pos, bytes, KEY_YES);
            time += qt_advance(t, &q, take);
            pos += bytes;
            done += take;
            s += take;
        }
        s += n - done;                  /* (a broken table: skip the rest) */
    }
done:
    if (avi.a.n)
        avi.astream = 1;
    QT.sound = 1;
}

/* The atoms of moov (and the containers in it), from start to end */
static void qt_atoms(foff_t start, foff_t end, qtrak_t *t, int depth)
{
    foff_t at = start;
    uint8_t h[16];

    if (depth > 8)                  /* real files nest 5 deep */
        return;
    while (at + 8 <= end) {
        foff_t size, body;
        uint32_t type;
        if (seek_to(avi.f, at) != 0 || fread(h, 1, 8, avi.f) != 8)
            return;
        size = be32(h);
        type = be32(h + 4);
        body = at + 8;
        if (size == 1) {
            if (fread(h + 8, 1, 8, avi.f) != 8)
                return;
            size = be64(h + 8);
            body += 8;
        } else if (size == 0) {
            size = end - at;
        }
        if (size < body - at || at + size > end)
            return;

        switch (type) {
        case QT('t','r','a','k'): {
            qtrak_t tr;
            memset(&tr, 0, sizeof(tr));
            qt_atoms(body, at + size, &tr, depth + 1);
            if (tr.handler == QT('v','i','d','e') && !QT.video)
                qt_video(&tr);
            else if (tr.handler == QT('s','o','u','n') && !QT.sound)
                qt_sound(&tr);
            qt_free(&tr);
            break;
        }
        case QT('m','d','i','a'):
        case QT('m','i','n','f'):
        case QT('s','t','b','l'):
        case QT('e','d','t','s'):
        case QT('d','i','n','f'):
            if (t)
                qt_atoms(body, at + size, t, depth + 1);
            break;
        case QT('r','m','r','a'):       /* reference movie: alternatives */
        case QT('r','m','d','a'):
            if (!t)
                qt_atoms(body, at + size, NULL, depth + 1);
            break;
        case QT('r','d','r','f'):       /* flags, type, size, the reference */
            if (!t && !QT.ref_file[0] && size - (body - at) > 12) {
                foff_t len = size - (body - at);
                uint8_t *b = qt_load(body, len < 268 ? len : 268);
                if (b) {
                    uint32_t n = be32(b + 8);
                    if (be32(b + 4) == QT('u','r','l',' ') && n > 0 && n < 256 &&
                        12 + n <= (uint32_t)(len < 268 ? len : 268)) {
                        memcpy(QT.ref_file, b + 12, n);
                        QT.ref_file[n] = 0;
                        QT.ref_url = 1;
                    }
                    free(b);
                }
            }
            break;
        case QT('m','v','h','d'):
            if (!t && size - (body - at) >= 24) {
                uint8_t *b = qt_load(body, 24);
                if (b) {
                    QT.movie_scale = b[0] == 1 ? be32(b + 20) : be32(b + 12);
                    free(b);
                }
            }
            break;
        case QT('c','m','o','v'):
            QT.compressed = 1;
            break;
        }
        if (t && size - (body - at) >= 4) {
            foff_t len = size - (body - at);
            uint8_t *b;
            switch (type) {
            case QT('m','d','h','d'):
                if ((b = qt_load(body, len < 32 ? len : 32)) != NULL) {
                    /* version 1: 64-bit times before the time scale */
                    if (len >= 24)
                        t->timescale = b[0] == 1 ? (len >= 24 ? be32(b + 20) : 0)
                                                 : be32(b + 12);
                    free(b);
                }
                break;
            case QT('h','d','l','r'):
                /* the media handler's ('vide', 'soun'). QuickTime also has
                 * a data handler's (component type 'dhlr', 'alis'), in
                 * minf, before or after it. */
                if (len >= 12 && (b = qt_load(body, 12)) != NULL) {
                    if (be32(b + 4) != QT('d','h','l','r') &&
                        (!t->handler || be32(b + 4) == QT('m','h','l','r')))
                        t->handler = be32(b + 8);
                    free(b);
                }
                break;
            case QT('s','t','s','d'):
                /* the first entry: its size, then the description */
                if (len >= 16 && (b = qt_load(body, len < 4096 ? len : 4096)) != NULL) {
                    uint32_t sz = be32(b + 8);
                    uint32_t have = (uint32_t)(len < 4096 ? len : 4096) - 8;
                    if (sz >= 16 && be32(b + 4) >= 1) {
                        free(t->sd);
                        t->sd_len = sz < have ? sz : have;
                        t->sd = xrealloc(NULL, t->sd_len);
                        memcpy(t->sd, b + 8, t->sd_len);
                    }
                    free(b);
                }
                break;
            case QT('s','t','t','s'):
                qt_table(&t->stts, body, len, 8, 8);
                break;
            case QT('c','t','t','s'):   /* composition offsets (B-frames) */
                qt_table(&t->ctts, body, len, 8, 8);
                break;
            case QT('d','r','e','f'):
                /* A Mac alias to another file (not "self-contained", flag 1):
                 * a reference movie, its media elsewhere. The alias record:
                 * the volume's name at 10, the file's at 50 (Pascal). */
                if (!QT.ref_file[0] && len >= 16 + 12 + 114 &&
                    (b = qt_load(body, len < 1024 ? len : 1024)) != NULL) {
                    const uint8_t *e = b + 8, *r = e + 12;
                    if (be32(e + 4) == QT('a','l','i','s') &&
                        !(be32(e + 8) & 1) && r[10] < 28 && r[50] < 64) {
                        memcpy(QT.ref_vol, r + 11, r[10]);
                        QT.ref_vol[r[10]] = 0;
                        memcpy(QT.ref_file, r + 51, r[50]);
                        QT.ref_url = 0;
                        QT.ref_file[r[50]] = 0;
                    }
                    free(b);
                }
                break;
            case QT('e','l','s','t'):
                /* empty edits (media time -1) first, then the first real
                 * edit's media time */
                if ((b = qt_load(body, len < 4096 ? len : 4096)) != NULL) {
                    int v1 = b[0] == 1, es = v1 ? 20 : 12;
                    uint32_t i, n = be32(b + 4);
                    for (i = 0; i < n && 8 + (i + 1) * (uint32_t)es <= len && i < 200; i++) {
                        const uint8_t *e = b + 8 + i * es;
                        long long dur = v1 ? be64(e) : be32(e);
                        long long mt = v1 ? be64(e + 8) : (int32_t)be32(e + 4);
                        if (mt == -1) {
                            t->empty += dur;
                        } else {
                            t->shift = mt;
                            break;
                        }
                    }
                    free(b);
                }
                break;
            case QT('s','t','s','s'):
                qt_table(&t->stss, body, len, 8, 4);
                t->has_stss = 1;
                break;
            case QT('s','t','s','c'):
                qt_table(&t->stsc, body, len, 8, 12);
                break;
            case QT('s','t','s','z'):
                if ((b = qt_load(body, 12)) != NULL) {
                    t->stsz_const = be32(b + 4);
                    free(b);
                    if (!t->stsz_const)
                        qt_table(&t->stsz, body, len, 12, 4);
                }
                break;
            case QT('s','t','c','o'):
                qt_table(&t->stco, body, len, 8, 4);
                t->co64 = 0;
                break;
            case QT('c','o','6','4'):
                qt_table(&t->stco, body, len, 8, 8);
                t->co64 = 1;
                break;
            }
        }
        at += size;
    }
}

/* Is this the start of a QuickTime / MP4 file? (its first atom) */
#if defined(TINYVID_MULTI) || defined(NO_AVI)      /* (mp4play's probe) */
static int qt_is(const uint8_t *b, int n)
{
    static const char *const top[] = {
        "ftyp", "moov", "mdat", "wide", "free", "skip", "pnot", NULL
    };
    int i;
    if (n < 8)
        return 0;
    for (i = 0; top[i]; i++)
        if (!memcmp(b + 4, top[i], 4))
            return 1;
    return 0;
}
#endif

/* Read a QuickTime file's movie header: its tracks into avi. */
static int qt_open(const char *path)
{
    foff_t at = 0;
    uint8_t h[16];
    int moov = 0;

    memset(&QT, 0, sizeof(QT));
    avi.mov = 1;
    while (at + 8 <= avi.file_size) {
        foff_t size, body = at + 8;
        if (seek_to(avi.f, at) != 0 || fread(h, 1, 8, avi.f) != 8)
            break;
        size = be32(h);
        if (size == 1) {
            if (fread(h + 8, 1, 8, avi.f) != 8)
                break;
            size = be64(h + 8);
            body += 8;
        } else if (size == 0) {
            size = avi.file_size - at;
        }
        if (size < body - at)
            break;
        if (be32(h + 4) == QT('m','o','o','v')) {
            moov = 1;
            qt_atoms(body, at + size < avi.file_size ? at + size : avi.file_size, NULL, 0);
            break;
        }
        at += size;
    }
    if (QT.compressed) {
        fprintf(stderr, "%s: compressed QuickTime movie header, not supported\n", path);
        return -1;
    }
    if (!QT.video && QT.ref_file[0]) {
        fprintf(stderr, "%s: a QuickTime reference movie; the film is %s %s%s%s\n",
                path, QT.ref_url ? "at" : "in", QT.ref_file,
                QT.ref_vol[0] ? " on " : "", QT.ref_vol);
        return -1;
    }
    if (!QT.video && (QT.sound || QT.sound_fmt)) {
        fprintf(stderr, "%s: no video, sound only\n", path);
        return -1;
    }
    if (!moov || !QT.video || !avi.v.n || avi.width <= 0 || avi.height <= 0) {
        fprintf(stderr, "%s: no %s\n", path, !moov ? "movie header (moov)"
                                                   : "video track found");
        return -1;
    }
    return 0;
}

/* Once the video is known to play: a sound track that won't */
static void qt_report(const char *path)
{
    char f[5];
    int i;
    if (!QT.sound_fmt)
        return;
    for (i = 0; i < 4; i++) {
        int c = (int)((QT.sound_fmt >> (24 - 8 * i)) & 0xff);
        f[i] = (char)(c >= 32 && c < 127 ? c : '?');
    }
    f[4] = 0;
    fprintf(stderr, "%s: sound format '%s' not supported, playing without sound\n",
            path, f);
}
