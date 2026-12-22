/* PS5Term - unpack.h: what lxrun needs to install a root folder by itself: SHA-256, gzip
 * (inflate) and a walk over a tar archive in memory.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Written from the format descriptions (FIPS 180-4, RFC 1951, RFC 1952, POSIX ustar with the
 * GNU long-name and pax path records). Everything works on whole buffers: the archives
 * lxrun installs are a few to a few hundred megabytes.
 */
#ifndef PS5TERM_UNPACK_H
#define PS5TERM_UNPACK_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- SHA-256 ------------------------------------------------------------------------------ */

struct sha256 { uint32_t h[8]; uint64_t size; uint8_t block[64]; };
static inline uint32_t sha_rotr(uint32_t x, int n) { return x >> n | x << (32 - n); }
static inline void sha256_block(struct sha256 *s, const uint8_t *p)
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64], a[8];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ w[i - 15] >> 3, s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(a, s->h, sizeof a);
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = a[7] + (sha_rotr(a[4], 6) ^ sha_rotr(a[4], 11) ^ sha_rotr(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + k[i] + w[i];
        uint32_t t2 = (sha_rotr(a[0], 2) ^ sha_rotr(a[0], 13) ^ sha_rotr(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
        a[7] = a[6]; a[6] = a[5]; a[5] = a[4]; a[4] = a[3] + t1; a[3] = a[2]; a[2] = a[1]; a[1] = a[0]; a[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) s->h[i] += a[i];
}
static inline void sha256_start(struct sha256 *s)
{
    static const uint32_t first[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, first, sizeof first);
    s->size = 0;
}
static inline void sha256_add(struct sha256 *s, const uint8_t *p, size_t n)
{
    while (n) {
        size_t have = (size_t)(s->size & 63), take = 64 - have < n ? 64 - have : n;
        memcpy(s->block + have, p, take);
        s->size += take; p += take; n -= take;
        if ((s->size & 63) == 0) sha256_block(s, s->block);
    }
}
static inline void sha256_end(struct sha256 *s, char hex[65])
{
    uint64_t bits = s->size * 8;
    uint8_t pad[72] = {0x80}, length[8];
    size_t have = (size_t)(s->size & 63), padding = have < 56 ? 56 - have : 120 - have;
    for (int i = 0; i < 8; i++) length[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_add(s, pad, padding);
    sha256_add(s, length, 8);
    for (int i = 0; i < 32; i++) {
        unsigned byte = s->h[i / 4] >> (24 - 8 * (i % 4)) & 0xff;
        hex[i * 2] = "0123456789abcdef"[byte >> 4]; hex[i * 2 + 1] = "0123456789abcdef"[byte & 15];
    }
    hex[64] = 0;
}

/* ---- inflate (RFC 1951) and the gzip wrapper (RFC 1952) --------------------------------------- */

struct inflate_state { const uint8_t *in; size_t in_size, in_at; uint8_t *out; size_t out_size, out_at; uint32_t bits; int bit_count, failed; };
struct inflate_code { uint16_t count[16], symbol[288]; };

static inline uint32_t inflate_bits(struct inflate_state *s, int need)
{
    uint32_t value;
    while (s->bit_count < need) {
        if (s->in_at >= s->in_size) { s->failed = 1; return 0; }
        s->bits |= (uint32_t)s->in[s->in_at++] << s->bit_count;
        s->bit_count += 8;
    }
    value = s->bits & (need == 32 ? ~0u : (1u << need) - 1);
    s->bits >>= need; s->bit_count -= need;
    return value;
}
static inline int inflate_table(struct inflate_code *code, const uint16_t *lengths, int n)
{
    uint16_t offsets[16];
    int left = 1;
    memset(code->count, 0, sizeof code->count);
    for (int i = 0; i < n; i++) code->count[lengths[i]]++;
    if (code->count[0] == n) return 0;
    for (int len = 1; len < 16; len++) { left = left * 2 - code->count[len]; if (left < 0) return -1; }
    offsets[1] = 0;
    for (int len = 1; len < 15; len++) offsets[len + 1] = (uint16_t)(offsets[len] + code->count[len]);
    for (int i = 0; i < n; i++) if (lengths[i]) code->symbol[offsets[lengths[i]]++] = (uint16_t)i;
    return left;
}
static inline int inflate_symbol(struct inflate_state *s, const struct inflate_code *code)
{
    int value = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        value |= (int)inflate_bits(s, 1);
        if (s->failed) return -1;
        int count = code->count[len];
        if (value - count < first) return code->symbol[index + (value - first)];
        index += count; first += count; first <<= 1; value <<= 1;
    }
    return -1;
}
static inline int inflate_block(struct inflate_state *s, const struct inflate_code *lengths, const struct inflate_code *distances)
{
    static const uint16_t length_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint16_t length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t distance_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint16_t distance_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int symbol = inflate_symbol(s, lengths);
        if (symbol < 0) return -1;
        if (symbol < 256) {
            if (s->out_at >= s->out_size) return -1;
            s->out[s->out_at++] = (uint8_t)symbol;
        } else if (symbol == 256) return 0;
        else {
            symbol -= 257;
            if (symbol >= 29) return -1;
            size_t length = length_base[symbol] + inflate_bits(s, length_extra[symbol]);
            int which = inflate_symbol(s, distances);
            if (which < 0 || which >= 30) return -1;
            size_t distance = distance_base[which] + inflate_bits(s, distance_extra[which]);
            if (s->failed || distance > s->out_at || s->out_at + length > s->out_size) return -1;
            for (; length; length--, s->out_at++) s->out[s->out_at] = s->out[s->out_at - distance];
        }
    }
}
/* Inflate `in` into `out`; returns the number of bytes produced, or -1. */
static inline long inflate_all(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
{
    struct inflate_state s = {in, in_size, 0, out, out_size, 0, 0, 0, 0};
    static struct inflate_code lengths, distances; /* large: not on the stack */
    for (int last = 0; !last;) {
        last = (int)inflate_bits(&s, 1);
        unsigned type = inflate_bits(&s, 2);
        if (s.failed) return -1;
        if (type == 0) { /* stored */
            s.bits = 0; s.bit_count = 0;
            if (s.in_at + 4 > s.in_size) return -1;
            unsigned length = s.in[s.in_at] | (unsigned)s.in[s.in_at + 1] << 8;
            if ((length ^ 0xffff) != (s.in[s.in_at + 2] | (unsigned)s.in[s.in_at + 3] << 8)) return -1;
            s.in_at += 4;
            if (s.in_at + length > s.in_size || s.out_at + length > s.out_size) return -1;
            memcpy(s.out + s.out_at, s.in + s.in_at, length);
            s.in_at += length; s.out_at += length;
        } else if (type == 1) { /* fixed codes */
            uint16_t sizes[288 + 30];
            int i = 0;
            for (; i < 144; i++) sizes[i] = 8;
            for (; i < 256; i++) sizes[i] = 9;
            for (; i < 280; i++) sizes[i] = 7;
            for (; i < 288; i++) sizes[i] = 8;
            for (i = 0; i < 30; i++) sizes[288 + i] = 5;
            inflate_table(&lengths, sizes, 288);
            inflate_table(&distances, sizes + 288, 30);
            if (inflate_block(&s, &lengths, &distances) != 0) return -1;
        } else if (type == 2) { /* codes sent with the block */
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint16_t sizes[288 + 32];
            int nlen = (int)inflate_bits(&s, 5) + 257, ndist = (int)inflate_bits(&s, 5) + 1, ncode = (int)inflate_bits(&s, 4) + 4, index = 0;
            if (s.failed || nlen > 286 || ndist > 30) return -1;
            memset(sizes, 0, sizeof sizes);
            for (int i = 0; i < ncode; i++) sizes[order[i]] = (uint16_t)inflate_bits(&s, 3);
            if (inflate_table(&lengths, sizes, 19) != 0) return -1;
            while (index < nlen + ndist) {
                int symbol = inflate_symbol(&s, &lengths), repeat;
                uint16_t value = 0;
                if (symbol < 0) return -1;
                if (symbol < 16) { sizes[index++] = (uint16_t)symbol; continue; }
                if (symbol == 16) { if (!index) return -1; value = sizes[index - 1]; repeat = 3 + (int)inflate_bits(&s, 2); }
                else if (symbol == 17) repeat = 3 + (int)inflate_bits(&s, 3);
                else repeat = 11 + (int)inflate_bits(&s, 7);
                if (s.failed || index + repeat > nlen + ndist) return -1;
                while (repeat--) sizes[index++] = value;
            }
            if (!sizes[256]) return -1;
            int left = inflate_table(&lengths, sizes, nlen);
            if (left < 0 || (left > 0 && nlen - lengths.count[0] != 1)) return -1;
            left = inflate_table(&distances, sizes + nlen, ndist);
            if (left < 0 || (left > 0 && ndist - distances.count[0] != 1)) return -1;
            if (inflate_block(&s, &lengths, &distances) != 0) return -1;
        } else return -1;
    }
    return (long)s.out_at;
}
/* For a gzip file held in memory: where its compressed data starts and how long the content
 * is when unpacked (the last four bytes say, for content under 4 GiB). Returns 0, or -1. */
static inline int gzip_layout(const uint8_t *file, size_t size, size_t *data_at, size_t *unpacked)
{
    size_t at = 10;
    if (size < 18 || file[0] != 0x1f || file[1] != 0x8b || file[2] != 8) return -1;
    unsigned flags = file[3];
    if (flags & 4) { if (at + 2 > size) return -1; at += 2 + (file[at] | (size_t)file[at + 1] << 8); }
    if (flags & 8) { while (at < size && file[at]) at++; at++; }
    if (flags & 16) { while (at < size && file[at]) at++; at++; }
    if (flags & 2) at += 2;
    if (at + 8 > size) return -1;
    *data_at = at;
    *unpacked = file[size - 4] | (size_t)file[size - 3] << 8 | (size_t)file[size - 2] << 16 | (size_t)file[size - 1] << 24;
    return 0;
}

/* ---- tar ---------------------------------------------------------------------------------- */

struct tar_entry { const char *path, *link; char type; unsigned mode; const uint8_t *data; size_t size; };
static inline uint64_t tar_number(const uint8_t *field, size_t size)
{
    uint64_t value = 0;
    if (field[0] & 0x80) { for (size_t i = 1; i < size; i++) value = value << 8 | field[i]; return value; } /* GNU: binary */
    for (size_t i = 0; i < size && field[i]; i++) if (field[i] >= '0' && field[i] <= '7') value = value * 8 + (uint64_t)(field[i] - '0');
    return value;
}
/* Call `each` for every entry of a tar archive in memory: type '0' a file, '5' a folder,
 * '2' a symbolic link, '1' a hard link (its `link` names the other file); other kinds are
 * skipped. `each` returns non-zero to stop; that value is returned. Returns -1 for a damaged
 * archive. */
static inline int tar_walk(const uint8_t *tar, size_t size, int (*each)(const struct tar_entry *, void *), void *context)
{
    static char path[4200], link[4200], long_path[4200], long_link[4200];
    long_path[0] = long_link[0] = 0;
    for (size_t at = 0;;) {
        if (at + 512 > size) return at == size && size ? 0 : -1; /* cut off before its end marker, unless it ends on an entry */
        const uint8_t *head = tar + at;
        int empty = 1;
        for (int i = 0; i < 512 && empty; i++) empty = head[i] == 0;
        if (empty) break;
        uint64_t length = tar_number(head + 124, 12);
        char type = (char)head[156];
        const uint8_t *data = head + 512;
        if (length > size - at - 512) return -1; /* also keeps the sums below from wrapping */
        size_t padded = (size_t)((length + 511) & ~511ull);
        if (padded > size - at - 512) return -1;
        at += 512 + padded;
        if (type == 'L' || type == 'K') { /* GNU: the next entry's long name or long link target */
            char *to = type == 'L' ? long_path : long_link;
            size_t n = length < 4199 ? (size_t)length : 4199;
            memcpy(to, data, n); to[n] = 0;
            continue;
        }
        if (type == 'x') { /* pax: "LENGTH key=value\n" records for the next entry */
            for (size_t p = 0; p < length;) {
                size_t record = 0, digits = p;
                while (digits < length && data[digits] >= '0' && data[digits] <= '9') record = record * 10 + (size_t)(data[digits++] - '0');
                if (!record || record > length - p || digits + 1 >= p + record) break;
                const char *key = (const char *)data + digits + 1, *end = (const char *)data + p + record - 1;
                if (end - key > 5 && !memcmp(key, "path=", 5) && end - key - 5 < 4199) { memcpy(long_path, key + 5, (size_t)(end - key - 5)); long_path[end - key - 5] = 0; }
                if (end - key > 9 && !memcmp(key, "linkpath=", 9) && end - key - 9 < 4199) { memcpy(long_link, key + 9, (size_t)(end - key - 9)); long_link[end - key - 9] = 0; }
                p += record;
            }
            continue;
        }
        if (type == 'g') continue;
        if (long_path[0]) { strcpy(path, long_path); long_path[0] = 0; }
        else {
            size_t n = 0;
            if (!memcmp(head + 257, "ustar", 5) && head[345]) { while (n < 155 && head[345 + n]) { path[n] = (char)head[345 + n]; n++; } path[n++] = '/'; }
            for (size_t i = 0; i < 100 && head[i]; i++) path[n++] = (char)head[i];
            path[n] = 0;
        }
        if (long_link[0]) { strcpy(link, long_link); long_link[0] = 0; }
        else { size_t n = 0; for (; n < 100 && head[157 + n]; n++) link[n] = (char)head[157 + n]; link[n] = 0; }
        struct tar_entry entry = {path, link, type == 0 ? '0' : type, (unsigned)tar_number(head + 100, 8) & 07777, data, (size_t)length};
        if (entry.type == '7') entry.type = '0';
        if (entry.type != '0' && entry.type != '5' && entry.type != '2' && entry.type != '1') continue;
        if (entry.type != '0') { entry.size = 0; entry.data = NULL; }
        int stop = each(&entry, context);
        if (stop) return stop;
    }
    return 0;
}
#endif
