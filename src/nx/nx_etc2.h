// T5Jool: a small, fast ETC2 RGBA8 block encoder (ETC1-compatible colour + EAC alpha).
//
// GPUs without BC (DXT) textures, Mali and older Adreno, had the game's DXT textures decoded to RGBA8: four to
// eight times the memory and bandwidth of the DXT data. Every Vulkan GPU on Android reads ETC2, so each decoded
// 4x4 block is re-encoded here as ETC2_R8G8B8A8 (16 bytes, the size of a DXT5 block): a quarter of RGBA8.
//
// Colour: the ETC1 modes only (individual and differential, both flips), chosen by the smallest error; the
// T, H and planar modes of ETC2 are never produced (a differential block is written only when its second
// colour stays in range, so the decoder never reads it as one of them). Alpha: EAC, every table and a few
// multipliers around the block's range. Header-only so a desktop test can check it (tools/nx/tests/etc2.cpp).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <sys/stat.h>

namespace nxetc2 {

static const int kEtcTables[8][2] = { { 2, 8 }, { 5, 17 }, { 9, 29 }, { 13, 42 }, { 18, 60 }, { 24, 80 }, { 33, 106 }, { 47, 183 } };
static const int kEacTables[16][8] = {
    { -3, -6, -9, -15, 2, 5, 8, 14 }, { -3, -7, -10, -13, 2, 6, 9, 12 }, { -2, -5, -8, -13, 1, 4, 7, 12 },
    { -2, -4, -6, -13, 1, 3, 5, 12 }, { -3, -6, -8, -12, 2, 5, 7, 11 }, { -3, -7, -9, -11, 2, 6, 8, 10 },
    { -4, -7, -8, -11, 3, 6, 7, 10 }, { -3, -5, -8, -11, 2, 4, 7, 10 }, { -2, -6, -8, -10, 1, 5, 7, 9 },
    { -2, -5, -8, -10, 1, 4, 7, 9 }, { -2, -4, -8, -10, 1, 3, 7, 9 }, { -2, -5, -7, -10, 1, 4, 6, 9 },
    { -3, -4, -7, -10, 2, 3, 6, 9 }, { -1, -2, -3, -10, 0, 1, 2, 9 }, { -4, -6, -8, -9, 3, 5, 7, 8 },
    { -3, -5, -7, -9, 2, 4, 6, 8 } };

static inline int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// One half of the block (8 pixels) against base colour b: the best table, its error, the pixels' 2-bit indices.
// The table is chosen on each pixel's brightness offset from the base (ETC1 moves all three channels by the
// same amount), then the pixels' modifiers and the real error are worked out for that table only.
static inline unsigned fitHalf(const uint8_t (*px)[4], const int *idx, const int b[3], int &table, uint8_t sel[8])
{
    int dl[8];
    for (int i = 0; i < 8; ++i) {
        const uint8_t *p = px[idx[i]];
        dl[i] = ((p[0] - b[0]) * 2 + (p[1] - b[1]) * 4 + (p[2] - b[2])) / 7;
    }
    unsigned bestT = ~0u;
    table = 0;
    for (int t = 0; t < 8; ++t) {
        const int sa = kEtcTables[t][0], lb = kEtcTables[t][1];
        unsigned e = 0;
        for (int i = 0; i < 8; ++i) {
            const int d = dl[i] < 0 ? -dl[i] : dl[i];
            const int x = d < (sa + lb) / 2 ? d - sa : d - lb;
            e += unsigned(x * x);
        }
        if (e < bestT) { bestT = e; table = t; }
    }
    const int mods[4] = { kEtcTables[table][0], kEtcTables[table][1], -kEtcTables[table][0], -kEtcTables[table][1] };
    unsigned err = 0;
    for (int i = 0; i < 8; ++i) {
        const uint8_t *p = px[idx[i]];
        unsigned e0 = ~0u;
        for (int m = 0; m < 4; ++m) {
            const int dr = clamp255(b[0] + mods[m]) - p[0], dg = clamp255(b[1] + mods[m]) - p[1],
                      db = clamp255(b[2] + mods[m]) - p[2];
            const unsigned e = unsigned(dr * dr * 2 + dg * dg * 4 + db * db);   // a little weight for green
            if (e < e0) { e0 = e; sel[i] = uint8_t(m); }
        }
        err += e0;
    }
    return err;
}

static inline int expand4(int v) { return v << 4 | v; }
static inline int expand5(int v) { return v << 3 | v >> 2; }
static inline int quant(float v, int maxv) { int q = int(v * maxv / 255.0f + 0.5f); return q < 0 ? 0 : q > maxv ? maxv : q; }

// 16 RGBA pixels in rows (px[y * 4 + x]) -> 8 bytes of ETC1/ETC2 colour.
static inline void encodeColor(const uint8_t (*px)[4], uint8_t out[8])
{
    uint64_t bestWord = 0;
    unsigned bestErr = ~0u;
    for (int flip = 0; flip < 2; ++flip) {
        int idx[2][8];
        int n[2] = { 0, 0 };
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                const int half = flip ? (y >= 2) : (x >= 2);
                idx[half][n[half]++] = y * 4 + x;
            }
        float avg[2][3];
        for (int h = 0; h < 2; ++h)
            for (int c = 0; c < 3; ++c) {
                int s = 0;
                for (int i = 0; i < 8; ++i) s += px[idx[h][i]][c];
                avg[h][c] = s / 8.0f;
            }
        for (int diff = 1; diff >= 0; --diff) {
            int q[2][3], base[2][3];
            bool ok = true;
            for (int c = 0; c < 3; ++c) {
                if (diff) {
                    q[0][c] = quant(avg[0][c], 31);
                    q[1][c] = quant(avg[1][c], 31);
                    int d = q[1][c] - q[0][c];
                    if (d < -4 || d > 3) { ok = false; break; }
                    base[0][c] = expand5(q[0][c]);
                    base[1][c] = expand5(q[1][c]);
                } else {
                    q[0][c] = quant(avg[0][c], 15);
                    q[1][c] = quant(avg[1][c], 15);
                    base[0][c] = expand4(q[0][c]);
                    base[1][c] = expand4(q[1][c]);
                }
            }
            if (!ok) continue;
            int table[2];
            uint8_t sel[2][8];
            const unsigned err = fitHalf(px, idx[0], base[0], table[0], sel[0])
                               + fitHalf(px, idx[1], base[1], table[1], sel[1]);
            if (err >= bestErr) continue;
            bestErr = err;
            uint64_t w = 0;
            if (diff) {
                for (int c = 0; c < 3; ++c) {
                    const int d = (q[1][c] - q[0][c]) & 7;
                    w |= uint64_t(q[0][c] << 3 | d) << (56 - 8 * c);
                }
            } else {
                for (int c = 0; c < 3; ++c)
                    w |= uint64_t(q[0][c] << 4 | q[1][c]) << (56 - 8 * c);
            }
            w |= uint64_t(table[0]) << 37 | uint64_t(table[1]) << 34 | uint64_t(diff) << 33 | uint64_t(flip) << 32;
            // pixel indices: column-major (x * 4 + y); MSB in bits 16-31, LSB in 0-15. Our order m: 0 +a, 1 +b,
            // 2 -a, 3 -b; ETC1's: 00 +a, 01 +b, 10 -a, 11 -b, so m's bits are the index's.
            for (int h = 0; h < 2; ++h)
                for (int i = 0; i < 8; ++i) {
                    const int p = idx[h][i], x = p & 3, y = p >> 2, bit = x * 4 + y;
                    const int m = sel[h][i];
                    w |= uint64_t(m >> 1) << (16 + bit) | uint64_t(m & 1) << bit;
                }
            bestWord = w;
        }
    }
    for (int i = 0; i < 8; ++i) out[i] = uint8_t(bestWord >> (56 - 8 * i));
}

// 16 alpha values (rows) -> 8 bytes of EAC.
static inline void encodeAlpha(const uint8_t (*px)[4], uint8_t out[8])
{
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) { lo = px[i][3] < lo ? px[i][3] : lo; hi = px[i][3] > hi ? px[i][3] : hi; }
    uint64_t best = 0;
    if (lo == hi) {
        // table 13 has a 0 modifier at index 4: every pixel exactly the base
        best = uint64_t(lo) << 56 | uint64_t(1) << 52 | uint64_t(13) << 48;
        for (int i = 0; i < 16; ++i) best |= uint64_t(4) << (45 - 3 * i);
    } else {
        unsigned bestErr = ~0u;
        for (int t = 0; t < 16; ++t) {
            const int tmin = kEacTables[t][3], tmax = kEacTables[t][7];
            const int m0 = (hi - lo + (tmax - tmin) / 2) / (tmax - tmin);
            for (int m = m0 - 1; m <= m0 + 1; ++m) {
                if (m < 1 || m > 15) continue;
                const int base = clamp255((lo + hi + 1) / 2 - (tmin + tmax) * m / 2);
                unsigned err = 0;
                uint64_t w = uint64_t(base) << 56 | uint64_t(m) << 52 | uint64_t(t) << 48;
                for (int x = 0; x < 4 && err < bestErr; ++x)
                    for (int y = 0; y < 4; ++y) {
                        const int a = px[y * 4 + x][3];
                        unsigned e0 = ~0u;
                        int s = 0;
                        for (int k = 0; k < 8; ++k) {
                            const int d = clamp255(base + kEacTables[t][k] * m) - a;
                            const unsigned e = unsigned(d * d);
                            if (e < e0) { e0 = e; s = k; }
                        }
                        err += e0;
                        w |= uint64_t(s) << (45 - 3 * (x * 4 + y));
                    }
                if (err < bestErr) { bestErr = err; best = w; }
            }
        }
    }
    for (int i = 0; i < 8; ++i) out[i] = uint8_t(best >> (56 - 8 * i));
}

// 16 RGBA pixels (rows) -> one ETC2_R8G8B8A8 block: 8 bytes of EAC alpha, then 8 of colour.
static inline void encodeRgba(const uint8_t (*px)[4], uint8_t out[16])
{
    encodeAlpha(px, out);
    encodeColor(px, out + 8);
}

// A whole texture level: decode(blockPointer, px) turns one source block into 16 RGBA pixels, each block is
// encoded to 16 bytes of ETC2 at dst (rows of (w+3)/4 blocks). A big level (4096 blocks and more) runs on up
// to 6 threads and is kept in cacheDir/<hash>.etc when cacheDir is set, so the next time it is read back
// instead of encoded again (at most 1 GB written per run). The same for the Vulkan and the OpenGL ES renderer.
inline uint64_t levelHash(const uint8_t *src, size_t bytes, unsigned w, unsigned h, unsigned salt)
{
    uint64_t x = 0x9E3779B97F4A7C15ull ^ ((uint64_t)w << 40 | (uint64_t)h << 16 | salt);
    size_t i = 0;
    for (; i + 8 <= bytes; i += 8) {
        uint64_t v;
        memcpy(&v, src + i, 8);
        x = (x ^ v) * 0x100000001B3ull;
        x ^= x >> 29;
    }
    for (; i < bytes; ++i)
        x = (x ^ src[i]) * 0x100000001B3ull;
    return x ^ bytes;
}

template<class Decode>
void transcodeLevel(Decode decode, const uint8_t *src, unsigned pitch, unsigned blockBytes, unsigned w, unsigned h,
                    uint8_t *dst, const std::string &cacheDir, unsigned salt)
{
    const unsigned bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t out = (size_t)bw * bh * 16;
    const bool big = bw * bh >= 4096;
    char path[512] = "";
    if (big && !cacheDir.empty()) {
        snprintf(path, sizeof(path), "%s/%016llx.etc", cacheDir.c_str(),
                 (unsigned long long)levelHash(src, (size_t)pitch * bh, w, h, salt));
        if (FILE *f = fopen(path, "rb")) {
            const bool ok = fread(dst, 1, out, f) == out && fgetc(f) == EOF;
            fclose(f);
            if (ok)
                return;
        }
    }
    auto rows = [&](unsigned from, unsigned to) {
        for (unsigned by = from; by < to; ++by)
            for (unsigned bx = 0; bx < bw; ++bx) {
                uint8_t px[16][4];
                decode(src + (size_t)by * pitch + (size_t)bx * blockBytes, px);
                encodeRgba(px, dst + ((size_t)by * bw + bx) * 16);
            }
    };
    unsigned n = big ? std::thread::hardware_concurrency() : 1;
    n = n < 1 ? 1 : n > 6 ? 6 : n;
    if (n == 1 || bh < n) {
        rows(0, bh);
    } else {
        std::thread helpers[5];
        const unsigned step = (bh + n - 1) / n;
        for (unsigned k = 1; k < n; ++k) {
            const unsigned a = k * step < bh ? k * step : bh, b = (k + 1) * step < bh ? (k + 1) * step : bh;
            helpers[k - 1] = std::thread(rows, a, b);
        }
        rows(0, step < bh ? step : bh);
        for (unsigned k = 1; k < n; ++k)
            helpers[k - 1].join();
    }
    static std::atomic<uint64_t> s_written{0};
    if (!path[0] || s_written.load() > (1ull << 30))
        return;
    mkdir(cacheDir.c_str(), 0755);
    char tmp[560];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (FILE *f = fopen(tmp, "wb")) {
        const bool ok = fwrite(dst, 1, out, f) == out;
        if (fclose(f) == 0 && ok && rename(tmp, path) == 0)
            s_written += out;
        else
            remove(tmp);
    }
}

} // namespace nxetc2
