/*
 * PKWARE Data Compression Library "explode" (implode decompressor), used by
 * the InstallShield 3 launcher for _INST32I.EX_.
 *
 * Based on blast.c by Mark Adler (zlib license):
 *   Copyright (C) 2003, 2012, 2013 Mark Adler
 *   This software is provided 'as-is', without any express or implied
 *   warranty. Permission is granted to anyone to use this software for any
 *   purpose, including commercial applications, and to alter it and
 *   redistribute it freely, subject to the restrictions of the zlib license.
 *
 * Changes for pe.exe (no C library, no stack probes): input from memory,
 * all state static, errors without longjmp.
 *
 * Included by pe.c (keeps the makefile unchanged).
 */

/* no library calls: pe.exe has no memset/memmove */
#pragma GCC push_options
#pragma GCC optimize ("no-tree-loop-distribute-patterns")

#define BLAST_MAXBITS 13
#define BLAST_MAXWIN  4096

typedef int (*blast_out)(void *how, unsigned char *buf, unsigned len);

typedef struct {
    short *count;
    short *symbol;
} blast_huffman;

static struct {
    const unsigned char *in;
    unsigned left;
    int bitbuf;
    int bitcnt;
    int err;
    unsigned next;
    int first;
    unsigned char out[BLAST_MAXWIN];
    blast_out outfun;
    void *outhow;
} bs;

static int blast_bits(int need)
{
    int val = bs.bitbuf;

    while (bs.bitcnt < need) {
        if (bs.left == 0) {
            bs.err = 1;
            return 0;
        }
        val |= (int)(*bs.in++) << bs.bitcnt;
        bs.left--;
        bs.bitcnt += 8;
    }
    bs.bitbuf = val >> need;
    bs.bitcnt -= need;
    return val & ((1 << need) - 1);
}

static int blast_decode(blast_huffman *h)
{
    int len, code, first, count, index, bitbuf, left;
    short *next;

    bitbuf = bs.bitbuf;
    left = bs.bitcnt;
    code = first = index = 0;
    len = 1;
    next = h->count + 1;
    for (;;) {
        while (left--) {
            code |= (bitbuf & 1) ^ 1;           /* invert code */
            bitbuf >>= 1;
            count = *next++;
            if (code < first + count) {
                bs.bitbuf = bitbuf;
                bs.bitcnt = (bs.bitcnt - len) & 7;
                return h->symbol[index + (code - first)];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
            len++;
        }
        left = (BLAST_MAXBITS + 1) - len;
        if (left == 0)
            break;
        if (bs.left == 0) {
            bs.err = 1;
            return 0;
        }
        bitbuf = *bs.in++;
        bs.left--;
        if (left > 8)
            left = 8;
    }
    bs.err = 1;
    return 0;
}

static short blast_length[256];

static int blast_construct(blast_huffman *h, const unsigned char *rep, int n)
{
    int symbol, len, left;
    short offs[BLAST_MAXBITS + 1];

    symbol = 0;
    do {
        len = *rep++;
        left = (len >> 4) + 1;
        len &= 15;
        do {
            blast_length[symbol++] = len;
        } while (--left);
    } while (--n);
    n = symbol;

    for (len = 0; len <= BLAST_MAXBITS; len++)
        h->count[len] = 0;
    for (symbol = 0; symbol < n; symbol++)
        (h->count[blast_length[symbol]])++;
    if (h->count[0] == n)
        return 0;

    left = 1;
    for (len = 1; len <= BLAST_MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }

    offs[1] = 0;
    for (len = 1; len < BLAST_MAXBITS; len++)
        offs[len + 1] = offs[len] + h->count[len];
    for (symbol = 0; symbol < n; symbol++)
        if (blast_length[symbol] != 0)
            h->symbol[offs[blast_length[symbol]]++] = symbol;
    return left;
}

static int blast_flush(void)
{
    if (bs.next) {
        if (bs.outfun(bs.outhow, bs.out, bs.next)) {
            bs.err = 2;
            return 1;
        }
    }
    bs.next = 0;
    bs.first = 0;
    return 0;
}

/* returns 0 on success */
static int blast_mem(const unsigned char *in, unsigned inlen, blast_out outfun, void *outhow)
{
    static int virgin = 1;
    static short litcnt[BLAST_MAXBITS + 1], litsym[256];
    static short lencnt[BLAST_MAXBITS + 1], lensym[16];
    static short distcnt[BLAST_MAXBITS + 1], distsym[64];
    static blast_huffman litcode = {litcnt, litsym};
    static blast_huffman lencode = {lencnt, lensym};
    static blast_huffman distcode = {distcnt, distsym};
    static const unsigned char litlen[] = {
        11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8,
        9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5,
        7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12,
        8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27,
        44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45,
        44, 173};
    static const unsigned char lenlen[] = {2, 35, 36, 53, 38, 23};
    static const unsigned char distlen[] = {2, 20, 53, 230, 247, 151, 248};
    static const short base[16] = {
        3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264};
    static const char extra[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    int lit, dict, symbol, len;
    unsigned dist, copy;
    unsigned char *from, *to;

    if (virgin) {
        blast_construct(&litcode, litlen, sizeof(litlen));
        blast_construct(&lencode, lenlen, sizeof(lenlen));
        blast_construct(&distcode, distlen, sizeof(distlen));
        virgin = 0;
    }

    bs.in = in;
    bs.left = inlen;
    bs.bitbuf = 0;
    bs.bitcnt = 0;
    bs.err = 0;
    bs.next = 0;
    bs.first = 1;
    bs.outfun = outfun;
    bs.outhow = outhow;

    lit = blast_bits(8);
    if (lit > 1)
        return -1;
    dict = blast_bits(8);
    if (dict < 4 || dict > 6)
        return -2;

    for (;;) {
        if (bs.err)
            return -10;
        if (blast_bits(1)) {
            symbol = blast_decode(&lencode);
            len = base[symbol] + blast_bits(extra[symbol]);
            if (bs.err)
                return -10;
            if (len == 519)
                break;                          /* end code */

            symbol = len == 2 ? 2 : dict;
            dist = blast_decode(&distcode) << symbol;
            dist += blast_bits(symbol);
            dist++;
            if (bs.err)
                return -10;
            if (bs.first && dist > bs.next)
                return -3;                      /* distance too far back */

            do {
                to = bs.out + bs.next;
                from = to - dist;
                copy = BLAST_MAXWIN;
                if (bs.next < dist) {
                    from += copy;
                    copy = dist;
                }
                copy -= bs.next;
                if (copy > (unsigned)len)
                    copy = len;
                len -= copy;
                bs.next += copy;
                do {
                    *to++ = *from++;
                } while (--copy);
                if (bs.next == BLAST_MAXWIN && blast_flush())
                    return -4;
            } while (len != 0);
        }
        else {
            symbol = lit ? blast_decode(&litcode) : blast_bits(8);
            if (bs.err)
                return -10;
            bs.out[bs.next++] = symbol;
            if (bs.next == BLAST_MAXWIN && blast_flush())
                return -4;
        }
    }
    if (blast_flush())
        return -4;
    return 0;
}

#pragma GCC pop_options
