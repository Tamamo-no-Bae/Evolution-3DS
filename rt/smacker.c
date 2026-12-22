/* Smacker (SMK2/SMK4) decoder: video (8-bit palettized 4x4 blocks, Huffman coded) and audio
 * (packed DPCM or raw PCM). Written from the format as documented by the open-source
 * implementations (FFmpeg smacker.c / libsmacker); no RAD code.
 *
 * File: 104-byte header, frame sizes (u32, low 2 bits flags), frame types (u8: bit0 palette,
 * bit1+n audio track n), Huffman tree block, then frames:
 *   [palette chunk][audio chunk per track][video]
 */
#include "smacker.h"
#include <stdlib.h>
#include <string.h>

#define SMK_NODE 0x80000000u

/* ---------------------------------------------------------------- bit reader (LSB first) */
typedef struct { const uint8_t *p; uint32_t len, pos; } Bits;   /* pos in bits */
static inline int bit1(Bits *b) {
    if (b->pos >= b->len * 8) return 0;
    int v = (b->p[b->pos >> 3] >> (b->pos & 7)) & 1;
    b->pos++;
    return v;
}
static inline uint32_t bitsn(Bits *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)bit1(b) << i;
    return v;
}

/* ---------------------------------------------------------------- trees
 * A tree is an array: a node entry is SMK_NODE | (size of its left subtree), followed by the left
 * subtree, then the right subtree; a leaf entry is its value. Bit 0 = left, 1 = right. */
typedef struct { uint32_t *v; int n, cap; } Tree;
static int tree_push(Tree *t, uint32_t x) {
    if (t->n >= t->cap) { int nc = t->cap ? t->cap * 2 : 64; uint32_t *nv = realloc(t->v, (size_t)nc * 4); if (!nv) return -1; t->v = nv; t->cap = nc; }
    t->v[t->n] = x; return t->n++;
}
static inline uint32_t tree_get(const Tree *t, Bits *b) {
    if (!t->n) return 0;
    int i = 0;
    while (t->v[i] & SMK_NODE) { if (bit1(b)) i += (int)(t->v[i] & ~SMK_NODE); i++; if (i >= t->n) return 0; }
    return t->v[i];
}
/* byte tree: leaf = 8-bit value; returns entries in subtree or -1 */
static int byte_tree(Bits *b, Tree *t, int depth) {
    if (depth > 32) return -1;
    if (!bit1(b)) { if (tree_push(t, bitsn(b, 8)) < 0) return -1; return 1; }
    int at = tree_push(t, SMK_NODE); if (at < 0) return -1;
    int l = byte_tree(b, t, depth + 1); if (l < 0) return -1;
    t->v[at] = SMK_NODE | (uint32_t)l;
    int r = byte_tree(b, t, depth + 1); if (r < 0) return -1;
    return 1 + l + r;
}

/* big tree (16-bit values from two byte trees, 3 escape codes with a recency cache) */
typedef struct { Tree t; int last[3]; } Big;
typedef struct { Tree lo, hi; uint32_t esc[3]; Big *bt; } BigCtx;
static int big_tree(Bits *b, BigCtx *c, int depth) {
    if (depth > 32) return -1;
    if (!bit1(b)) {
        uint32_t lo = c->lo.n ? tree_get(&c->lo, b) : 0, hi = c->hi.n ? tree_get(&c->hi, b) : 0;
        uint32_t v = lo | (hi << 8);
        int at = c->bt->t.n;
        if (v == c->esc[0]) { c->bt->last[0] = at; v = 0; }
        else if (v == c->esc[1]) { c->bt->last[1] = at; v = 0; }
        else if (v == c->esc[2]) { c->bt->last[2] = at; v = 0; }
        if (tree_push(&c->bt->t, v) < 0) return -1;
        return 1;
    }
    int at = tree_push(&c->bt->t, SMK_NODE); if (at < 0) return -1;
    int l = big_tree(b, c, depth + 1); if (l < 0) return -1;
    c->bt->t.v[at] = SMK_NODE | (uint32_t)l;
    int r = big_tree(b, c, depth + 1); if (r < 0) return -1;
    return 1 + l + r;
}
static int header_tree(Bits *b, Big *bt) {
    memset(bt, 0, sizeof *bt);
    if (!bit1(b)) {   /* no tree: always 0 */
        tree_push(&bt->t, 0); bt->last[0] = bt->last[1] = bt->last[2] = 0;
        return 0;
    }
    BigCtx c; memset(&c, 0, sizeof c); c.bt = bt;
    if (bit1(b)) { if (byte_tree(b, &c.lo, 0) < 0) return -1; bit1(b); }
    if (bit1(b)) { if (byte_tree(b, &c.hi, 0) < 0) return -1; bit1(b); }
    for (int i = 0; i < 3; i++) c.esc[i] = bitsn(b, 16);
    bt->last[0] = bt->last[1] = bt->last[2] = -1;
    int r = big_tree(b, &c, 0);
    free(c.lo.v); free(c.hi.v);
    if (r < 0) return -1;
    bit1(b);
    for (int i = 0; i < 3; i++) if (bt->last[i] < 0) bt->last[i] = tree_push(&bt->t, 0);
    return 0;
}
static inline uint32_t big_get(Big *bt, Bits *b) {
    Tree *t = &bt->t;
    int i = 0;
    while (t->v[i] & SMK_NODE) { if (bit1(b)) i += (int)(t->v[i] & ~SMK_NODE); i++; if (i >= t->n) return 0; }
    uint32_t v = t->v[i];
    if (v != t->v[bt->last[0]]) {
        t->v[bt->last[2]] = t->v[bt->last[1]];
        t->v[bt->last[1]] = t->v[bt->last[0]];
        t->v[bt->last[0]] = v;
    }
    return v;
}
static void big_reset(Big *bt) { for (int i = 0; i < 3; i++) bt->t.v[bt->last[i]] = 0; }

/* ---------------------------------------------------------------- file */
struct SmkFile {
    FILE *f;
    int ver4;
    uint32_t w, h, frames, flags;
    int us_per_frame;
    uint32_t audio_rate[7];
    uint32_t *fsize; uint8_t *ftype;
    long *foff;
    Big mmap, mclr, full, type;
    uint8_t *frame;          /* w*h indices, kept between frames */
    uint8_t pal[768];        /* RGB 0..255 */
    int new_pal;
    uint8_t *chunk; uint32_t chunk_cap;
    int16_t *audio; uint32_t audio_n, audio_cap;   /* samples (interleaved) of the last decoded frame */
};

static const uint8_t smk_pal6[64] = {
    0x00,0x04,0x08,0x0C,0x10,0x14,0x18,0x1C,0x20,0x24,0x28,0x2C,0x30,0x34,0x38,0x3C,
    0x41,0x45,0x49,0x4D,0x51,0x55,0x59,0x5D,0x61,0x65,0x69,0x6D,0x71,0x75,0x79,0x7D,
    0x82,0x86,0x8A,0x8E,0x92,0x96,0x9A,0x9E,0xA2,0xA6,0xAA,0xAE,0xB2,0xB6,0xBA,0xBE,
    0xC3,0xC7,0xCB,0xCF,0xD3,0xD7,0xDB,0xDF,0xE3,0xE7,0xEB,0xEF,0xF3,0xF7,0xFB,0xFF };
static const int block_runs[64] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,
    33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,128,256,512,1024,2048 };

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

SmkFile *smk_open(FILE *f) {
    uint8_t h[104];
    if (!f || fread(h, 1, 104, f) != 104) return NULL;
    if (memcmp(h, "SMK2", 4) && memcmp(h, "SMK4", 4)) return NULL;
    SmkFile *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->f = f; s->ver4 = h[3] == '4';
    s->w = rd32(h + 4); s->h = rd32(h + 8); s->frames = rd32(h + 12);
    int32_t rate = (int32_t)rd32(h + 16);
    s->us_per_frame = rate > 0 ? rate * 1000 : rate < 0 ? -rate * 10 : 100000;
    s->flags = rd32(h + 20);
    uint32_t trees = rd32(h + 52);
    for (int i = 0; i < 7; i++) s->audio_rate[i] = rd32(h + 72 + 4 * i);
    if (s->w == 0 || s->h == 0 || s->w > 1024 || s->h > 768 || s->frames == 0 || s->frames > 100000) goto bad;
    uint32_t nf = s->frames + ((s->flags & 1) ? 1 : 0);
    s->fsize = malloc(nf * 4); s->ftype = malloc(nf); s->foff = malloc(nf * sizeof(long));
    if (!s->fsize || !s->ftype || !s->foff) goto bad;
    for (uint32_t i = 0; i < nf; i++) { uint8_t b[4]; if (fread(b, 1, 4, f) != 4) goto bad; s->fsize[i] = rd32(b); }
    if (fread(s->ftype, 1, nf, f) != nf) goto bad;
    uint8_t *tb = malloc(trees ? trees : 1);
    if (!tb || fread(tb, 1, trees, f) != trees) { free(tb); goto bad; }
    Bits b = { tb, trees, 0 };
    int e = header_tree(&b, &s->mmap) | header_tree(&b, &s->mclr) | header_tree(&b, &s->full) | header_tree(&b, &s->type);
    free(tb);
    if (e) goto bad;
    long off = ftell(f);
    for (uint32_t i = 0; i < nf; i++) { s->foff[i] = off; off += (long)(s->fsize[i] & ~3u); }
    s->frame = calloc(s->w, s->h);
    if (!s->frame) goto bad;
    return s;
bad:
    smk_close(s);
    return NULL;
}
void smk_close(SmkFile *s) {
    if (!s) return;
    if (s->f) fclose(s->f);
    free(s->fsize); free(s->ftype); free(s->foff); free(s->frame); free(s->chunk); free(s->audio);
    free(s->mmap.t.v); free(s->mclr.t.v); free(s->full.t.v); free(s->type.t.v);
    free(s);
}
void smk_info(SmkFile *s, uint32_t *w, uint32_t *h, uint32_t *frames, int *us_per_frame) {
    *w = s->w; *h = s->h; *frames = s->frames; *us_per_frame = s->us_per_frame;
}
uint32_t smk_audio_rate(SmkFile *s, int *chans, int *bits) {
    uint32_t r = s->audio_rate[0];
    if (!(r & 0x40000000u)) return 0;   /* track 0 not present */
    *chans = (r & 0x10000000u) ? 2 : 1; *bits = (r & 0x20000000u) ? 16 : 8;
    return r & 0xFFFFFF;
}
const uint8_t *smk_pixels(SmkFile *s) { return s->frame; }
const uint8_t *smk_palette(SmkFile *s, int *changed) { if (changed) *changed = s->new_pal; return s->pal; }
const int16_t *smk_audio(SmkFile *s, uint32_t *n) { *n = s->audio_n; return s->audio; }

static void decode_palette(SmkFile *s, const uint8_t *p, uint32_t len) {
    uint8_t old[768]; memcpy(old, s->pal, 768);
    uint32_t i = 0, k = 0;
    while (i < 256 && k < len) {
        uint8_t t = p[k++];
        if (t & 0x80) { i += (t & 0x7F) + 1; }                     /* keep entries */
        else if (t & 0x40) {                                        /* copy from old palette */
            if (k >= len) break;
            uint32_t off = p[k++], n = (t & 0x3F) + 1;
            while (n-- && i < 256 && off < 256) { memcpy(s->pal + 3 * i, old + 3 * off, 3); i++; off++; }
        } else {                                                    /* new colour */
            if (k + 2 > len) break;
            s->pal[3 * i] = smk_pal6[t & 0x3F]; s->pal[3 * i + 1] = smk_pal6[p[k] & 0x3F]; s->pal[3 * i + 2] = smk_pal6[p[k + 1] & 0x3F];
            k += 2; i++;
        }
    }
    s->new_pal = 1;
}

static void audio_need(SmkFile *s, uint32_t n) {
    if (n > s->audio_cap) { int16_t *na = realloc(s->audio, n * 2); if (na) { s->audio = na; s->audio_cap = n; } }
}
static void decode_audio(SmkFile *s, const uint8_t *p, uint32_t len) {
    s->audio_n = 0;
    uint32_t rate = s->audio_rate[0];
    if (len < 4) return;
    int stereo = (rate & 0x10000000u) != 0, b16 = (rate & 0x20000000u) != 0;
    if (!(rate & 0x80000000u)) {   /* raw PCM */
        uint32_t n = b16 ? len / 2 : len;
        audio_need(s, n);
        if (s->audio_cap < n) return;
        for (uint32_t i = 0; i < n; i++) s->audio[i] = b16 ? (int16_t)(p[2 * i] | p[2 * i + 1] << 8) : (int16_t)((p[i] - 128) << 8);
        s->audio_n = n;
        return;
    }
    uint32_t unp = rd32(p);
    Bits b = { p + 4, len - 4, 0 };
    if (!bit1(&b)) return;
    int st = bit1(&b), bi = bit1(&b);
    if (st != stereo || bi != b16) return;
    int ntrees = 1 << (st + bi);
    Tree t[4]; memset(t, 0, sizeof t);
    for (int i = 0; i < ntrees; i++) {
        bit1(&b);
        if (byte_tree(&b, &t[i], 0) < 0) goto out;
        bit1(&b);
    }
    uint32_t nsamp = b16 ? unp / 2 : unp;
    audio_need(s, nsamp);
    if (s->audio_cap < nsamp) goto out;
    if (b16) {
        int16_t pred[2];
        for (int i = st; i >= 0; i--) { uint32_t v = bitsn(&b, 16); pred[i] = (int16_t)(uint16_t)((v >> 8) | (v << 8)); }
        uint32_t i = 0;
        for (; i <= (uint32_t)st && i < nsamp; i++) s->audio[i] = pred[i];
        for (; i < nsamp; i++) {
            int ch = (i & st) ? 1 : 0;
            uint32_t lo = tree_get(&t[2 * ch], &b), hi = tree_get(&t[2 * ch + 1], &b);
            pred[ch] = (int16_t)(uint16_t)(pred[ch] + (int16_t)(uint16_t)(lo | hi << 8));
            s->audio[i] = pred[ch];
        }
    } else {
        uint8_t pred[2];
        for (int i = st; i >= 0; i--) pred[i] = (uint8_t)bitsn(&b, 8);
        uint32_t i = 0;
        for (; i <= (uint32_t)st && i < nsamp; i++) s->audio[i] = (int16_t)((pred[i] - 128) << 8);
        for (; i < nsamp; i++) {
            int ch = (i & st) ? 1 : 0;
            pred[ch] = (uint8_t)(pred[ch] + (int8_t)tree_get(&t[ch], &b));
            s->audio[i] = (int16_t)((pred[ch] - 128) << 8);
        }
    }
    s->audio_n = nsamp;
out:
    for (int i = 0; i < 4; i++) free(t[i].v);
}

static void decode_video(SmkFile *s, const uint8_t *p, uint32_t len) {
    Bits b = { p, len, 0 };
    big_reset(&s->mmap); big_reset(&s->mclr); big_reset(&s->full); big_reset(&s->type);
    uint32_t bw = s->w / 4, bh = s->h / 4, blocks = bw * bh, blk = 0, stride = s->w;
    while (blk < blocks) {
        uint32_t type = big_get(&s->type, &b);
        int run = block_runs[(type >> 2) & 0x3F];
        switch (type & 3) {
        case 0:   /* mono: 2 colours + 16-bit map */
            while (run-- && blk < blocks) {
                uint32_t clr = big_get(&s->mclr, &b), map = big_get(&s->mmap, &b);
                uint8_t hi = (uint8_t)(clr >> 8), lo = (uint8_t)clr;
                uint8_t *o = s->frame + (blk / bw) * 4 * stride + (blk % bw) * 4;
                for (int y = 0; y < 4; y++, o += stride) for (int x = 0; x < 4; x++, map >>= 1) o[x] = (map & 1) ? hi : lo;
                blk++;
            }
            break;
        case 1: {   /* full: 16 pixels */
            int mode = 0;
            if (s->ver4) { if (bit1(&b)) mode = 1; else if (bit1(&b)) mode = 2; }
            while (run-- && blk < blocks) {
                uint8_t *o = s->frame + (blk / bw) * 4 * stride + (blk % bw) * 4;
                if (mode == 0) {
                    for (int y = 0; y < 4; y++, o += stride) {
                        uint32_t v = big_get(&s->full, &b); o[2] = (uint8_t)v; o[3] = (uint8_t)(v >> 8);
                        v = big_get(&s->full, &b); o[0] = (uint8_t)v; o[1] = (uint8_t)(v >> 8);
                    }
                } else if (mode == 1) {   /* SMK4 double: 2x2 */
                    for (int y = 0; y < 2; y++) {
                        uint32_t v = big_get(&s->full, &b);
                        uint8_t a = (uint8_t)v, c = (uint8_t)(v >> 8);
                        uint32_t v2 = big_get(&s->full, &b);
                        uint8_t a2 = (uint8_t)v2, c2 = (uint8_t)(v2 >> 8);
                        for (int r = 0; r < 2; r++, o += stride) { o[0] = o[1] = a2; o[2] = o[3] = c2; }
                        (void)a; (void)c;
                    }
                } else {   /* SMK4 half */
                    for (int y = 0; y < 2; y++) {
                        uint32_t v = big_get(&s->full, &b); uint32_t v2 = big_get(&s->full, &b);
                        o[2] = (uint8_t)v; o[3] = (uint8_t)(v >> 8); o[0] = (uint8_t)v2; o[1] = (uint8_t)(v2 >> 8);
                        memcpy(o + stride, o, 4); o += 2 * stride;
                    }
                }
                blk++;
            }
            break;
        }
        case 2:   /* skip: keep the previous frame */
            blk += (uint32_t)run;
            break;
        case 3: {   /* solid fill */
            uint8_t col = (uint8_t)(type >> 8);
            while (run-- && blk < blocks) {
                uint8_t *o = s->frame + (blk / bw) * 4 * stride + (blk % bw) * 4;
                for (int y = 0; y < 4; y++, o += stride) memset(o, col, 4);
                blk++;
            }
            break;
        }
        }
    }
}

int smk_decode(SmkFile *s, uint32_t n) {
    if (n >= s->frames) return 0;
    uint32_t sz = s->fsize[n] & ~3u;
    if (sz > s->chunk_cap) { uint8_t *c = realloc(s->chunk, sz); if (!c) return 0; s->chunk = c; s->chunk_cap = sz; }
    if (fseek(s->f, s->foff[n], SEEK_SET) || fread(s->chunk, 1, sz, s->f) != sz) return 0;
    const uint8_t *p = s->chunk; uint32_t left = sz;
    s->new_pal = 0; s->audio_n = 0;
    uint8_t t = s->ftype[n];
    if (t & 1) {
        if (!left) return 0;
        uint32_t plen = (uint32_t)p[0] * 4;
        if (plen == 0 || plen > left) return 0;
        decode_palette(s, p + 1, plen - 1);
        p += plen; left -= plen;
    }
    for (int tr = 0; tr < 7; tr++) {
        if (!(t & (2 << tr))) continue;
        if (left < 4) return 0;
        uint32_t alen = rd32(p);
        if (alen < 4 || alen > left) return 0;
        if (tr == 0) decode_audio(s, p + 4, alen - 4);
        p += alen; left -= alen;
    }
    decode_video(s, p, left);
    return 1;
}
