// kbzpack: compress a converted zone (.kbz) for the Switch, losslessly.
//
// Output (T5Jool, "KBZF"): the original size (u64, little endian), the frame size and frame count (u32 each),
// each frame's compressed size (u32), then the frames: independent zstd frames (with content checksum) of
// 4 MiB of the original each. The game decompresses them on several cores while it loads the zone
// (src/database/db_kbz_storage.cpp), and this tool compresses them on several cores too.
// The older "KBZZ" (the original size, then one zstd stream) still loads, and is repacked when given as input.
//
//   kbzpack [-l level] in.kbz out.kbz   compress, or repack a KBZZ file (default level 9)
//   kbzpack -d in.kbz out.kbz           decompress (a plain .kbz is copied)
//   kbzpack -t in.kbz                   compress in memory and check the round trip
#include <zstd.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <atomic>
#include <thread>

namespace {
const char PackedMagic[4] = {'K', 'B', 'Z', 'Z'};
const char FramedMagic[4] = {'K', 'B', 'Z', 'F'};
const size_t FrameSize = 4u << 20;

uint32_t get32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
void put32(unsigned char *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (unsigned char)(v >> (8 * i)); }
unsigned threadCount()
{
    const unsigned n = std::thread::hardware_concurrency();
    return std::max(1u, std::min(n ? n : 4u, 8u));
}

bool read_all(const char *path, std::vector<unsigned char> &out)
{
    FILE *f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(size > 0 ? size_t(size) : 0);
    const bool ok = size >= 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

bool write_all(const char *path, const unsigned char *data, size_t size)
{
    FILE *f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data, 1, size, f) == size;
    return std::fclose(f) == 0 && ok;
}

bool unpack(const std::vector<unsigned char> &in, std::vector<unsigned char> &out);

bool pack(const std::vector<unsigned char> &given, int level, std::vector<unsigned char> &out)
{
    std::vector<unsigned char> plain;
    const std::vector<unsigned char> *source = &given;
    if (given.size() >= 4 && (!std::memcmp(given.data(), PackedMagic, 4) || !std::memcmp(given.data(), FramedMagic, 4))) {
        if (!unpack(given, plain)) return false;   // repack an already compressed zone
        source = &plain;
    }
    const std::vector<unsigned char> &in = *source;
    if (in.size() < 4 || std::memcmp(in.data(), "KBZ1", 4) != 0) {
        std::fprintf(stderr, "kbzpack: not a converted zone (no KBZ1 header)\n");
        return false;
    }
    const size_t frames = (in.size() + FrameSize - 1) / FrameSize;
    std::vector<std::vector<unsigned char>> packed(frames);
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    auto work = [&] {
        ZSTD_CCtx *cctx = ZSTD_createCCtx();
        if (!cctx) { failed = true; return; }
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level);
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_checksumFlag, 1);
        for (size_t f; !failed && (f = next.fetch_add(1)) < frames; ) {
            const size_t begin = f * FrameSize, size = std::min(FrameSize, in.size() - begin);
            std::vector<unsigned char> &dst = packed[f];
            dst.resize(ZSTD_compressBound(size));
            const size_t n = ZSTD_compress2(cctx, dst.data(), dst.size(), in.data() + begin, size);
            if (ZSTD_isError(n)) {
                std::fprintf(stderr, "kbzpack: %s\n", ZSTD_getErrorName(n));
                failed = true;
                break;
            }
            dst.resize(n);
        }
        ZSTD_freeCCtx(cctx);
    };
    std::vector<std::thread> threads;
    for (unsigned t = 1; t < threadCount(); ++t) threads.emplace_back(work);
    work();
    for (auto &t : threads) t.join();
    if (failed) return false;
    size_t total = 20 + 4 * frames;
    for (auto &f : packed) total += f.size();
    out.assign(total, 0);
    std::memcpy(out.data(), FramedMagic, 4);
    const uint64_t original = in.size();
    for (int i = 0; i < 8; ++i) out[4 + i] = (unsigned char)(original >> (8 * i));
    put32(&out[12], uint32_t(FrameSize));
    put32(&out[16], uint32_t(frames));
    size_t at = 20 + 4 * frames;
    for (size_t f = 0; f < frames; ++f) {
        put32(&out[20 + 4 * f], uint32_t(packed[f].size()));
        std::memcpy(&out[at], packed[f].data(), packed[f].size());
        at += packed[f].size();
    }
    return true;
}

bool unpack(const std::vector<unsigned char> &in, std::vector<unsigned char> &out)
{
    const bool framed = in.size() >= 20 && !std::memcmp(in.data(), FramedMagic, 4);
    if (!framed && (in.size() < 12 || std::memcmp(in.data(), PackedMagic, 4) != 0)) {
        out = in;   // already plain
        return true;
    }
    uint64_t original = 0;
    for (int i = 0; i < 8; ++i) original |= uint64_t(in[4 + i]) << (8 * i);
    out.resize(size_t(original));
    if (!framed) {
        const size_t n = ZSTD_decompress(out.data(), out.size(), in.data() + 12, in.size() - 12);
        if (ZSTD_isError(n) || n != original) {
            std::fprintf(stderr, "kbzpack: damaged stream (%s)\n", ZSTD_isError(n) ? ZSTD_getErrorName(n) : "size");
            return false;
        }
        return true;
    }
    const size_t frameSize = get32(&in[12]), frames = get32(&in[16]);
    if (!frameSize || in.size() < 20 + 4 * frames || frames != (original + frameSize - 1) / frameSize) {
        std::fprintf(stderr, "kbzpack: damaged frame table\n");
        return false;
    }
    size_t at = 20 + 4 * frames;
    for (size_t f = 0; f < frames; ++f) {
        const size_t csize = get32(&in[20 + 4 * f]), begin = f * frameSize;
        const size_t size = std::min(frameSize, size_t(original) - begin);
        if (at + csize > in.size()) return false;
        const size_t n = ZSTD_decompress(out.data() + begin, size, in.data() + at, csize);
        if (ZSTD_isError(n) || n != size) {
            std::fprintf(stderr, "kbzpack: damaged frame %zu\n", f);
            return false;
        }
        at += csize;
    }
    return at == in.size();
}
}

int main(int argc, char **argv)
{
    int level = 9;
    char mode = 'c';
    int arg = 1;
    while (arg < argc && argv[arg][0] == '-') {
        if (!std::strcmp(argv[arg], "-l") && arg + 1 < argc) { level = std::atoi(argv[arg + 1]); arg += 2; }
        else if (!std::strcmp(argv[arg], "-d")) { mode = 'd'; ++arg; }
        else if (!std::strcmp(argv[arg], "-t")) { mode = 't'; ++arg; }
        else break;
    }
    if (argc - arg < (mode == 't' ? 1 : 2)) {
        std::fprintf(stderr, "usage: kbzpack [-l level] in.kbz out.kbz | -d in.kbz out.kbz | -t in.kbz\n");
        return 2;
    }
    std::vector<unsigned char> in, out, back;
    if (!read_all(argv[arg], in)) {
        std::fprintf(stderr, "kbzpack: cannot read %s\n", argv[arg]);
        return 1;
    }
    if (mode == 'd') return unpack(in, out) && write_all(argv[arg + 1], out.data(), out.size()) ? 0 : 1;
    if (!pack(in, level, out)) return 1;
    if (mode == 't') {
        const bool same = unpack(out, back) && back == in;
        std::printf("%s: %zu -> %zu bytes (x%.2f) round trip %s\n", argv[arg], in.size(), out.size(),
                    double(in.size()) / double(out.size()), same ? "OK" : "FAILED");
        return same ? 0 : 1;
    }
    return write_all(argv[arg + 1], out.data(), out.size()) ? 0 : 1;
}
