/* A small LZMA ("LZMA alone" .lzma stream) decoder written from the public LZMA specification, no dependencies (header only).
 * Input comes through a refill callback (so the volumes of an archive can be read one after the other), output goes through a sink callback in blocks.
 * Used by F4U_HD_Setup.exe to unpack the downloaded volumes; tested against the streams of Python's lzma module (gui\lzma_test.c, gui\make_test_stream.py). */
#ifndef LZMADEC_H
#define LZMADEC_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int (*refill)(void *ctx, const unsigned char **buf, size_t *n);   /* gives the next block; *n = 0 or return 0 at the end of the input */
    void *ctx;
    const unsigned char *p, *end;
    int err;
} LzmaIn;

typedef int (*LzmaSink)(void *ctx, const unsigned char *data, size_t n);   /* return 0 to stop with an error */

static unsigned lz_byte(LzmaIn *s) {
    if (s->p == s->end) {
        size_t n = 0;
        const unsigned char *b = NULL;
        if (!s->refill(s->ctx, &b, &n) || !n) { s->err = 1; return 0; }
        s->p = b;
        s->end = b + n;
    }
    return *s->p++;
}

typedef struct { uint32_t range, code; LzmaIn *in; } LzRc;
typedef struct { uint16_t choice, choice2, low[16][8], mid[16][8], high[256]; } LzLen;

static unsigned lz_bit(LzRc *r, uint16_t *p) {
    if (r->range < (1u << 24)) { r->range <<= 8; r->code = (r->code << 8) | lz_byte(r->in); }
    uint32_t bound = (r->range >> 11) * *p;
    if (r->code < bound) { r->range = bound; *p = (uint16_t)(*p + ((2048 - *p) >> 5)); return 0; }
    r->range -= bound;
    r->code -= bound;
    *p = (uint16_t)(*p - (*p >> 5));
    return 1;
}
static unsigned lz_tree(LzRc *r, uint16_t *probs, int nbits) {
    unsigned m = 1;
    for (int i = 0; i < nbits; i++) m = (m << 1) + lz_bit(r, &probs[m]);
    return m - (1u << nbits);
}
static unsigned lz_tree_rev(LzRc *r, uint16_t *probs, int nbits) {
    unsigned m = 1, sym = 0;
    for (int i = 0; i < nbits; i++) { unsigned b = lz_bit(r, &probs[m]); m = (m << 1) + b; sym |= b << i; }
    return sym;
}
static unsigned lz_direct(LzRc *r, int nbits) {
    unsigned res = 0;
    for (int i = 0; i < nbits; i++) {
        if (r->range < (1u << 24)) { r->range <<= 8; r->code = (r->code << 8) | lz_byte(r->in); }
        r->range >>= 1;
        r->code -= r->range;
        uint32_t t = 0u - (r->code >> 31);
        r->code += r->range & t;
        res = (res << 1) + t + 1;
    }
    return res;
}
static unsigned lz_len(LzRc *r, LzLen *l, unsigned posState) {
    if (!lz_bit(r, &l->choice)) return lz_tree(r, l->low[posState], 3);
    if (!lz_bit(r, &l->choice2)) return 8 + lz_tree(r, l->mid[posState], 3);
    return 16 + lz_tree(r, l->high, 8);
}

/* Decodes the whole stream (header, data, end marker or the stated size). Returns 1 = ok, 0 = error (bad data, short input, sink refused).
 * *out_total gets the number of bytes written. */
static int lzma_decode(LzmaIn *in, LzmaSink sink, void *sink_ctx, uint64_t *out_total) {
    unsigned char hdr[13];
    for (int i = 0; i < 13; i++) hdr[i] = (unsigned char)lz_byte(in);
    if (in->err) return 0;
    unsigned d = hdr[0];
    if (d >= 9 * 5 * 5) return 0;
    unsigned lc = d % 9;
    d /= 9;
    unsigned lp = d % 5, pb = d / 5;
    uint32_t dictSize = hdr[1] | (hdr[2] << 8) | (hdr[3] << 16) | ((uint32_t)hdr[4] << 24);
    uint64_t usize = 0;
    for (int i = 0; i < 8; i++) usize |= (uint64_t)hdr[5 + i] << (8 * i);
    int known = usize != ~(uint64_t)0;
    if (dictSize < 4096) dictSize = 4096;

    size_t nlit = (size_t)0x300 << (lc + lp);
    uint16_t *lit = (uint16_t *)malloc(nlit * sizeof(uint16_t));
    uint16_t isMatch[12 << 4], isRep[12], isRepG0[12], isRepG1[12], isRepG2[12], isRep0Long[12 << 4], posSlot[4][64], posDec[1 + 114], align[16];
    LzLen lenDec, repLen;
    unsigned char *dict = (unsigned char *)malloc(dictSize);
    if (!lit || !dict) { free(lit); free(dict); return 0; }
    for (size_t i = 0; i < nlit; i++) lit[i] = 1024;
#define FILLP(a) for (size_t k_ = 0; k_ < sizeof(a) / sizeof(uint16_t); k_++) ((uint16_t *)(a))[k_] = 1024
    FILLP(isMatch); FILLP(isRep); FILLP(isRepG0); FILLP(isRepG1); FILLP(isRepG2); FILLP(isRep0Long); FILLP(posSlot); FILLP(posDec); FILLP(align);
    for (size_t k_ = 0; k_ < sizeof(LzLen) / sizeof(uint16_t); k_++) { ((uint16_t *)&lenDec)[k_] = 1024; ((uint16_t *)&repLen)[k_] = 1024; }
#undef FILLP

    LzRc rc;
    rc.in = in;
    rc.range = 0xFFFFFFFFu;
    rc.code = 0;
    if (lz_byte(in) != 0) { free(lit); free(dict); return 0; }
    for (int i = 0; i < 4; i++) rc.code = (rc.code << 8) | lz_byte(in);

    uint64_t processed = 0;
    size_t pos = 0, flushed = 0;
    unsigned state = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    int ok = 0;
    uint32_t pbMask = (1u << pb) - 1, lpMask = (1u << lp) - 1;
#define PUT(b_) do { dict[pos++] = (unsigned char)(b_); processed++; if (pos == dictSize) { if (!sink(sink_ctx, dict + flushed, pos - flushed)) goto fail; pos = 0; flushed = 0; } } while (0)
    for (;;) {
        if (known && processed >= usize) break;
        if (in->err) goto fail;
        unsigned posState = (unsigned)(processed & pbMask);
        if (!lz_bit(&rc, &isMatch[(state << 4) + posState])) {
            unsigned prev = processed ? dict[pos ? pos - 1 : dictSize - 1] : 0;
            uint16_t *probs = lit + 0x300 * (((processed & lpMask) << lc) + (prev >> (8 - lc)));
            unsigned sym = 1;
            if (state >= 7) {
                unsigned mb = dict[(pos + dictSize - rep0 - 1) % dictSize];
                do {
                    unsigned mbit = (mb >> 7) & 1;
                    mb <<= 1;
                    unsigned b = lz_bit(&rc, &probs[((1 + mbit) << 8) + sym]);
                    sym = (sym << 1) | b;
                    if (mbit != b) break;
                } while (sym < 0x100);
            }
            while (sym < 0x100) sym = (sym << 1) | lz_bit(&rc, &probs[sym]);
            PUT(sym);
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        unsigned len;
        if (lz_bit(&rc, &isRep[state])) {
            if (!processed) goto fail;
            if (!lz_bit(&rc, &isRepG0[state])) {
                if (!lz_bit(&rc, &isRep0Long[(state << 4) + posState])) {
                    state = state < 7 ? 9 : 11;
                    unsigned b = dict[(pos + dictSize - rep0 - 1) % dictSize];
                    PUT(b);
                    continue;
                }
            } else {
                uint32_t dist;
                if (!lz_bit(&rc, &isRepG1[state])) dist = rep1;
                else {
                    if (!lz_bit(&rc, &isRepG2[state])) dist = rep2;
                    else { dist = rep3; rep3 = rep2; }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = dist;
            }
            len = lz_len(&rc, &repLen, posState);
            state = state < 7 ? 8 : 11;
        } else {
            rep3 = rep2; rep2 = rep1; rep1 = rep0;
            len = lz_len(&rc, &lenDec, posState);
            state = state < 7 ? 7 : 10;
            unsigned ls = len < 4 ? len : 3;
            unsigned slot = lz_tree(&rc, posSlot[ls], 6);
            if (slot < 4) rep0 = slot;
            else {
                unsigned nd = (slot >> 1) - 1;
                uint32_t dist = (2 | (slot & 1)) << nd;
                if (slot < 14) dist += lz_tree_rev(&rc, posDec + dist - slot, (int)nd);
                else {
                    dist += lz_direct(&rc, (int)nd - 4) << 4;
                    dist += lz_tree_rev(&rc, align, 4);
                }
                rep0 = dist;
            }
            if (rep0 == 0xFFFFFFFFu) { ok = 1; break; }   /* end marker */
        }
        len += 2;
        if (rep0 >= processed || rep0 >= dictSize) goto fail;
        while (len--) {
            unsigned b = dict[(pos + dictSize - rep0 - 1) % dictSize];
            PUT(b);
            if (known && processed >= usize) break;
        }
    }
    ok = 1;
    /* the encoder normalises after each bit, this decoder before: take the byte that is still due so that the next stream of a concatenation starts at the right place */
    if (rc.range < (1u << 24)) { rc.range <<= 8; rc.code = (rc.code << 8) | lz_byte(in); }
    if (pos > flushed && !sink(sink_ctx, dict + flushed, pos - flushed)) ok = 0;
    if (out_total) *out_total = processed;
    free(lit);
    free(dict);
    return ok && !in->err;
fail:
    free(lit);
    free(dict);
    return 0;
#undef PUT
}

/* is there more input (the next stream of a concatenation)? */
static int lz_more(LzmaIn *s) {
    if (s->p != s->end) return 1;
    size_t n = 0;
    const unsigned char *b = NULL;
    if (!s->refill(s->ctx, &b, &n) || !n) return 0;
    s->p = b;
    s->end = b + n;
    return 1;
}

/* Decodes streams one after the other until the input ends (the volumes of make_assets.py hold many independent streams so that the compression can use several cores). */
static int lzma_decode_all(LzmaIn *in, LzmaSink sink, void *sink_ctx, uint64_t *out_total) {
    uint64_t sum = 0;
    int n = 0;
    while (lz_more(in)) {
        uint64_t t = 0;
        if (!lzma_decode(in, sink, sink_ctx, &t)) return 0;
        sum += t;
        n++;
    }
    if (out_total) *out_total = sum;
    return n > 0;
}
#endif
