// kestrel64-sdk - host side C kernel of k64pack.py: match finder, optimal parse and LZ4 encoder.
// Same output byte for byte as the Python code. Compiled once and loaded with ctypes.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MIN_MATCH 4
#define MAX_OFFSET 65535
#define LAST_LITERALS 5
#define MF_LIMIT 12
#define CHAIN 256

#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API
#endif

static uint32_t put_len(uint8_t *out, uint32_t p, int r)
{
    while (r >= 255) {
        out[p++] = 255;
        r -= 255;
    }
    out[p++] = (uint8_t)r;
    return p;
}

// n >= MF_LIMIT + 1. out holds at least n + n/255 + 16 bytes. *need = largest in-place margin mark.
// Returns the stream size, or -1 (no memory).
API int k64pack_lz4(const uint8_t *d, int n, uint8_t *out, int *need)
{
    int bits = 4;
    while ((1u << bits) < (uint32_t)n * 2u)
        bits++;
    uint32_t mask = (1u << bits) - 1;
    int *head = malloc(sizeof(int) << bits);            // key -> last position (open addressing)
    int *prev = malloc(sizeof(int) * n);
    int *mlen = calloc(n, sizeof(int)), *moff = calloc(n, sizeof(int));
    int *cost = malloc(sizeof(int) * (n + 1)), *choice = calloc(n + 1, sizeof(int));
    int ret = -1;
    if (!head || !prev || !mlen || !moff || !cost || !choice)
        goto end;
    memset(head, 0xff, sizeof(int) << bits);

    int end_match = n - LAST_LITERALS, pl = 0, po = 0;
    for (int i = 0; i <= n - MIN_MATCH; i++) {
        uint32_t key, k2;
        memcpy(&key, d + i, 4);
        uint32_t h = (key * 2654435761u) >> (32 - bits);
        while (head[h] >= 0) {
            memcpy(&k2, d + head[h], 4);
            if (k2 == key)
                break;
            h = (h + 1) & mask;
        }
        int j = head[h];
        prev[i] = j;
        head[h] = i;
        if (i > n - MF_LIMIT)
            continue;
        int lim = end_match - i;
        if (pl > 64) {      // inside a long match: its tail is (almost surely) the best here too
            pl = pl - 1 < lim ? pl - 1 : lim;
            mlen[i] = pl;
            moff[i] = po;
            continue;
        }
        int bl = 0, bo = 0, depth = CHAIN;
        while (j >= 0 && i - j <= MAX_OFFSET && depth) {
            depth--;
            if (bl == 0 || (bl < lim && d[j + bl] == d[i + bl])) {
                int l = 4;
                while (l + 8 <= lim && !memcmp(d + j + l, d + i + l, 8))
                    l += 8;
                while (l < lim && d[j + l] == d[i + l])
                    l++;
                if (l > bl) {
                    bl = l;
                    bo = i - j;
                    if (l >= lim)
                        break;
                }
            }
            j = prev[j];
        }
        if (bl >= MIN_MATCH) {
            mlen[i] = bl;
            moff[i] = bo;
        }
        pl = bl;
        po = bo;
    }

    cost[n] = 0;
    for (int i = n - 1; i >= 0; i--) {
        int c = cost[i + 1] + 1, ch = 0, ml = mlen[i];
        if (ml) {
            // every length up to the longest (up to 40), else 4..19 and the longest
            int top = ml <= 40 ? ml : 19;
            for (int l = MIN_MATCH; l <= top; l++) {
                int e = l - MIN_MATCH;
                int m = 3 + (e < 15 ? 0 : (e - 15) / 255 + 1) + cost[i + l];
                if (m < c)
                    c = m, ch = l;
            }
            if (ml > 40) {
                int m = 3 + (ml - MIN_MATCH - 15) / 255 + 1 + cost[i + ml];
                if (m < c)
                    c = m, ch = ml;
            }
        }
        cost[i] = c;
        choice[i] = ch;
    }

    uint32_t p = 0;
    int i = 0, start = 0, max = 0;
    for (;;) {
        int ml = i < n ? choice[i] : 0;
        if (i < n && !ml) {
            i++;
            continue;
        }
        int lit = i - start;
        int in_at = (int)p + 1 + (lit < 15 ? 0 : (lit - 15) / 255 + 1);
        int out_at = start;
        int tl = lit < 15 ? lit : 15;
        int tm = ml ? (ml - MIN_MATCH < 15 ? ml - MIN_MATCH : 15) : 0;
        out[p++] = (uint8_t)(tl << 4 | tm);
        if (lit >= 15)
            p = put_len(out, p, lit - 15);
        memcpy(out + p, d + start, lit);
        p += lit;
        int o = start + lit;
        if (ml) {
            out[p++] = (uint8_t)moff[i];
            out[p++] = (uint8_t)(moff[i] >> 8);
            if (ml - MIN_MATCH >= 15)
                p = put_len(out, p, ml - MIN_MATCH - 15);
            o += ml;
        }
        if (out_at - in_at > max)
            max = out_at - in_at;
        if (o - (int)p > max)
            max = o - (int)p;
        if (!ml)
            break;
        i += ml;
        start = i;
    }
    *need = max;
    ret = (int)p;
end:
    free(head);
    free(prev);
    free(mlen);
    free(moff);
    free(cost);
    free(choice);
    return ret;
}
