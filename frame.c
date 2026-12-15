// FruitBasket BC7 encoder adapted from Digamma and FruityFish cover.c.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <string.h>
#include "frame.h"

// ---- BC7 mode 6 (one subset, RGBA 7+7 bit endpoints with a p-bit each, 4-bit indices) ----
static const int W4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

// endpoint v[4] (0..255) -> 7-bit c[4] + p, chosen for the smallest error; e = the decoded endpoint
static void quant(const float v[4], int c[4], int *p, int e[4]) {
    int best = 1 << 30;
    for (int pp = 0; pp < 2; pp++) {
        int cc[4], ee[4], err = 0;
        for (int k = 0; k < 4; k++) {
            int q = (int)((v[k] - pp) / 2.0f + 0.5f);
            if (q < 0) q = 0;
            if (q > 127) q = 127;
            cc[k] = q; ee[k] = (q << 1) | pp;
            int d = ee[k] - (int)(v[k] + 0.5f); err += d * d;
        }
        if (err < best) { best = err; *p = pp; memcpy(c, cc, sizeof cc); memcpy(e, ee, sizeof ee); }
    }
}

static void pack_mode6(const int c0[4], const int c1[4], int p0, int p1,
                       const int idx[16], uint8_t out[16]) {
    uint64_t low = UINT64_C(0x40) | (uint64_t)p0 << 63;
    uint64_t high = (uint64_t)p1 | (uint64_t)idx[0] << 1;
    for (unsigned a = 0; a < 4; ++a) {
        low |= (uint64_t)c0[a] << (7 + a * 14);
        low |= (uint64_t)c1[a] << (14 + a * 14);
    }
    for (unsigned i = 1; i < 16; ++i) high |= (uint64_t)idx[i] << (i * 4);
    for (unsigned i = 0; i < 8; ++i) {
        out[i] = (uint8_t)(low >> (i * 8));
        out[i + 8] = (uint8_t)(high >> (i * 8));
    }
}

static int encode_solid(const uint8_t px[16][4], uint8_t out[16]) {
    for (int i = 1; i < 16; ++i)
        if (memcmp(px[0], px[i], 4)) return 0;
    /* The letterbox fills many blocks with one color. They have identical
     * endpoints and zero indices, so no axis or palette search is needed. */
    static const int indices[16] = {0};
    float color[4];
    for (int channel = 0; channel < 4; ++channel) color[channel] = px[0][channel];
    int endpoint[4], decoded[4], p;
    quant(color, endpoint, &p, decoded);
    pack_mode6(endpoint, endpoint, p, p, indices, out);
    return 1;
}

static void bc7_block(const uint8_t px[16][4], uint8_t out[16]) {
    if (encode_solid(px, out)) return;
    float mean[4] = {0}, cov[4][4] = {{0}};
    for (int i = 0; i < 16; i++) for (int k = 0; k < 4; k++) mean[k] += px[i][k] / 16.0f;
    for (int i = 0; i < 16; i++) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++)
        cov[a][b] += (px[i][a] - mean[a]) * (px[i][b] - mean[b]);
    float ax[4] = { 1, 1, 1, 0.25f };                       // principal axis by power iteration
    for (int it = 0; it < 8; it++) {
        float nx[4] = {0}, m = 0;
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) nx[a] += cov[a][b] * ax[b];
        for (int a = 0; a < 4; a++) if (nx[a] * nx[a] > m) m = nx[a] * nx[a];
        if (m < 1e-6f) break;
        float s = 1.0f / __builtin_sqrtf(m);
        for (int a = 0; a < 4; a++) ax[a] = nx[a] * s;
    }
    float tmin = 1e9f, tmax = -1e9f, l2 = 0;
    for (int a = 0; a < 4; a++) l2 += ax[a] * ax[a];
    for (int i = 0; i < 16; i++) {
        float t = 0;
        for (int a = 0; a < 4; a++) t += (px[i][a] - mean[a]) * ax[a];
        t /= l2 > 1e-6f ? l2 : 1;
        if (t < tmin) tmin = t;
        if (t > tmax) tmax = t;
    }
    if (l2 <= 1e-6f) tmin = tmax = 0;
    float v0[4], v1[4];
    for (int a = 0; a < 4; a++) {
        v0[a] = mean[a] + tmin * ax[a]; v1[a] = mean[a] + tmax * ax[a];
        if (v0[a] < 0) v0[a] = 0;
        if (v0[a] > 255) v0[a] = 255;
        if (v1[a] < 0) v1[a] = 0;
        if (v1[a] > 255) v1[a] = 255;
    }
    int c0[4], c1[4], p0, p1, e0[4], e1[4];
    quant(v0, c0, &p0, e0); quant(v1, c1, &p1, e1);
    int pal[16][4], idx[16];
    for (int j = 0; j < 16; j++) for (int a = 0; a < 4; a++) pal[j][a] = ((64 - W4[j]) * e0[a] + W4[j] * e1[a] + 32) >> 6;
    for (int i = 0; i < 16; i++) {
        int best = 1 << 30, bj = 0;
        for (int j = 0; j < 16; j++) {
            int d = 0;
            for (int a = 0; a < 4; a++) { int x = pal[j][a] - px[i][a]; d += x * x; }
            if (d < best) { best = d; bj = j; }
        }
        idx[i] = bj;
    }
    if (idx[0] & 8) {                                       // anchor index has 3 bits: its top bit must be 0
        int t[4]; memcpy(t, c0, sizeof t); memcpy(c0, c1, sizeof t); memcpy(c1, t, sizeof t);
        int tp = p0; p0 = p1; p1 = tp;
        for (int i = 0; i < 16; i++) idx[i] = 15 - idx[i];
    }
    pack_mode6(c0, c1, p0, p1, idx, out);
}
// Row-major 16x16-block tiles in the FruitBasket SDK's picture ordering.
_Static_assert(VIDEO_WIDTH % 64 == 0 && VIDEO_HEIGHT % 64 == 0,
               "BC7 picture dimensions must contain complete tiles");
static unsigned tile_index(unsigned x, unsigned y) {
    unsigned tile = (y >> 4) * (VIDEO_WIDTH / 64) + (x >> 4);
    unsigned block = (y & 3) | (x & 3) << 2 | (y & 4) << 2 |
                     (x & 4) << 3 | (y & 8) << 3 | (x & 8) << 4;
    return tile * 256 + block;
}

void encode_video_frame(const uint8_t rgba[VIDEO_RGBA_BYTES], uint8_t bc7[VIDEO_BC7_BYTES]) {
    for (unsigned y = 0; y < VIDEO_HEIGHT / 4; ++y) {
        for (unsigned x = 0; x < VIDEO_WIDTH / 4; ++x) {
            uint8_t block[16][4];
            for (unsigned row = 0; row < 4; ++row)
                memcpy(block + 4 * row, rgba + ((4 * y + row) * VIDEO_WIDTH + 4 * x) * 4, 16);
            bc7_block(block, bc7 + tile_index(x, y) * 16);
        }
    }
}
