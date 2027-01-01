#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <zstd.h>
#include "../../../src/database/db_kbz_storage.h"

static std::map<void *, size_t> allocations;
static size_t liveBytes, peakBytes, allocationCalls, failAllocation, reads, failRead;
static void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
static void *allocate(size_t count, size_t size, bool zero) {
    if (++allocationCalls == failAllocation) return nullptr;
    void *p = zero ? calloc(count, size) : malloc(count * size);
    if (p) { allocations[p] = count * size; liveBytes += count * size; peakBytes = std::max(peakBytes, liveBytes); }
    return p;
}
static void *trackedMalloc(size_t size) { return allocate(1, size, false); }
static void *trackedCalloc(size_t count, size_t size) { return allocate(count, size, true); }
static void trackedFree(void *p) {
    if (!p) return;
    require(allocations.count(p), "double free or foreign allocation");
    liveBytes -= allocations.at(p); allocations.erase(p); free(p);
}
static size_t trackedRead(void *p, size_t size, size_t count, FILE *file) {
    if (++reads == failRead) return 0;
    return fread(p, size, count, file);
}
#define malloc trackedMalloc
#define calloc trackedCalloc
#define free trackedFree
#define fread trackedRead
#include "../../../src/database/db_kbz_storage.cpp"
#undef malloc
#undef calloc
#undef free
#undef fread

#if !defined(_WIN32)
#define __cdecl
#endif
#define __int8 char
#define __int16 short
#define __debugbreak() throw std::runtime_error("engine assertion")
#include "zone-types.inc"
static XZone g_zones[32];
static int g_zoneCount;
static struct { char name[64]; } g_zoneNames[33];
static unsigned pmemFrees;
static void Com_Printf(int, const char *, ...) {}
static bool Assert_MyHandler(const char *, int, int, const char *, ...) { return false; }
static void PMem_Free(const char *) { ++pmemFrees; }
static std::mutex s_storageLock;
static std::vector<const KbzStorage *> s_storages;
static void DB_FreeXBlocks(XBlock *blocks, int) {
    for (int i = 0; i < 7; ++i)
        require(!blocks[i].data && !blocks[i].size, "KBZ blocks passed to the wrong allocator");
}
#include "zone-unload.inc"

template<typename T> static void append(std::vector<uint8_t> &data, T value) {
    const auto *p = reinterpret_cast<const uint8_t *>(&value);
    data.insert(data.end(), p, p + sizeof(value));
}
static std::vector<uint8_t> fixture(uint32_t version) {
    std::vector<uint8_t> data{'K','B','Z','1'};
    for (auto value : {version, 2u, 600000u, 32u, 1u, 0u}) append(data, value);
    data.resize(data.size() + 600000, 0x5a);
    data[28 + 16] = 0; data[28 + 17] = 0;
    append<uint8_t>(data, 0); append<uint32_t>(data, 0);
    append<uint8_t>(data, 1); append<uint32_t>(data, 32); // One-past pointer is legal.
    if (version >= 2) {
        append<uint32_t>(data, 1); append<uint16_t>(data, 4);
        data.insert(data.end(), {'t','e','s','t'});
        append<uint32_t>(data, 1); append<uint8_t>(data, 0); append<uint32_t>(data, 16);
    }
    if (version >= 3) { append<uint32_t>(data, 1); append<uint8_t>(data, 0); append<uint32_t>(data, 24); }
    return data;
}
static std::vector<uint8_t> packFixture(const std::vector<uint8_t> &data) {
    auto *context = ZSTD_createCCtx();
    require(context != nullptr, "could not create zstd context");
    require(!ZSTD_isError(ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1)), "could not set checksum");
    std::vector<uint8_t> packed{'K', 'B', 'Z', 'Z'};
    append<uint64_t>(packed, data.size());
    const size_t headerSize = packed.size();
    packed.resize(headerSize + ZSTD_compressBound(data.size()));
    const size_t length = ZSTD_compress2(context, packed.data() + headerSize,
                                       packed.size() - headerSize, data.data(), data.size());
    ZSTD_freeCCtx(context);
    require(!ZSTD_isError(length), "could not compress fixture");
    packed.resize(headerSize + length);
    return packed;
}
// T5Jool: "KBZF", independent zstd frames (small frames here so the reader's window wraps many times)
static std::vector<uint8_t> packFramed(const std::vector<uint8_t> &data, uint32_t frameSize) {
    const uint32_t frames = uint32_t((data.size() + frameSize - 1) / frameSize);
    std::vector<uint8_t> packed{'K', 'B', 'Z', 'F'};
    append<uint64_t>(packed, data.size());
    append<uint32_t>(packed, frameSize);
    append<uint32_t>(packed, frames);
    std::vector<std::vector<uint8_t>> bodies(frames);
    for (uint32_t f = 0; f < frames; ++f) {
        const size_t begin = size_t(f) * frameSize, size = std::min<size_t>(frameSize, data.size() - begin);
        auto *context = ZSTD_createCCtx();
        ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1);
        bodies[f].resize(ZSTD_compressBound(size));
        const size_t n = ZSTD_compress2(context, bodies[f].data(), bodies[f].size(), data.data() + begin, size);
        ZSTD_freeCCtx(context);
        require(!ZSTD_isError(n), "could not compress frame");
        bodies[f].resize(n);
        append<uint32_t>(packed, uint32_t(n));
    }
    for (auto &b : bodies) packed.insert(packed.end(), b.begin(), b.end());
    return packed;
}
static size_t previousProgress;
static void progress(size_t completed, size_t total) {
    require(completed <= total && (!completed || completed >= previousProgress), "invalid read progress");
    previousProgress = completed;
}
static void write(const std::filesystem::path &path, const std::vector<uint8_t> &data) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(data.data()), data.size());
}
int main(int argc, char **argv) {
    try {
        require(argc >= 2, "missing output directory");
        auto path = std::filesystem::path(argv[1]) / "storage.kbz";
        KbzStorage *storage = nullptr;
        for (uint32_t version = 1; version <= 3; ++version) {
            auto data = fixture(version); write(path, data);
            peakBytes = allocationCalls = reads = 0;
            require(DB_ReadKbz(path.string().c_str(), &storage, progress) == 1, "valid fixture rejected");
            const size_t successfulAllocations = allocationCalls, successfulReads = reads;
            require(previousProgress == data.size(), "progress did not reach EOF");
            require(storage->blocks[0][599999] == 0x5a, "resident block bytes changed");
            for (unsigned i = 0; i < 32; ++i) require(storage->blocks[1][i] == 0, "runtime block not zeroed");
            require(peakBytes == sizeof(KbzStorage) + 600000 + 32 + storage->metadataSize,
                    "loader allocated an extra copy of the zone");
            DB_FreeKbzStorage(storage); require(!liveBytes, "unload leaked memory");
            for (size_t i = 1; i <= successfulAllocations; ++i) {
                allocationCalls = 0; failAllocation = i;
                require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                        "allocation failure leaked or published a zone");
            }
            failAllocation = 0;
            for (size_t i = 1; i <= successfulReads; ++i) {
                reads = 0; failRead = i;
                require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                        "short read leaked or published a zone");
            }
            failRead = 0;
            for (size_t length : {size_t(0), size_t(11), size_t(27), size_t(300000), data.size()-1}) {
                write(path, {data.begin(), data.begin() + length});
                require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !liveBytes, "truncated zone accepted");
            }
            auto bad = data; bad[4] = 99; write(path, bad);
            require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !liveBytes, "unknown version accepted");
            bad = data; std::memset(bad.data() + 600028 + 1, 0xff, 4); write(path, bad);
            require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !liveBytes, "overflowing relocation accepted");
        }
        const auto unpacked = fixture(3);
        const auto packed = packFixture(unpacked);
        write(path, packed);
        peakBytes = 0;
        require(DB_ReadKbz(path.string().c_str(), &storage, progress) == 1, "packed zone rejected");
        require(previousProgress == unpacked.size(), "packed progress did not reach EOF");
        require(storage->blocks[0][599999] == 0x5a && !storage->blocks[1][31], "packed zone data changed");
        require(peakBytes <= sizeof(KbzStorage) + 600000 + 32 + storage->metadataSize + ReadSize,
                "packed loader allocated a second copy");
        DB_FreeKbzStorage(storage);
        require(!liveBytes, "packed unload leaked memory");
        {
            const auto framed = packFramed(unpacked, 4096);
            write(path, framed);
            previousProgress = 0;
            require(DB_ReadKbz(path.string().c_str(), &storage, progress) == 1, "framed zone rejected");
            require(previousProgress == unpacked.size(), "framed progress did not reach EOF");
            require(storage->blocks[0][599999] == 0x5a && !storage->blocks[1][31], "framed zone data changed");
            DB_FreeKbzStorage(storage);
            for (size_t length : {size_t(20), size_t(framed.size() / 2), framed.size() - 1}) {
                write(path, {framed.begin(), framed.begin() + length});
                require(DB_ReadKbz(path.string().c_str(), &storage) == -1, "truncated framed zone accepted");
            }
            auto bad = framed; bad[bad.size() - 40] ^= 0xff; write(path, bad);
            require(DB_ReadKbz(path.string().c_str(), &storage) == -1, "damaged framed zone accepted");
            for (int i = 0; i < 20; ++i) {   // load/unload cycles with the worker threads
                write(path, framed);
                require(DB_ReadKbz(path.string().c_str(), &storage) == 1, "framed reload failed");
                DB_FreeKbzStorage(storage);
            }
            puts("framed (KBZF) zone: OK");
        }
        for (size_t length : {size_t(4), size_t(12), packed.size() - 1}) {
            write(path, {packed.begin(), packed.begin() + length});
            require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                    "truncated packed zone accepted");
        }
        auto badPacked = packed;
        badPacked.back() ^= 1;
        write(path, badPacked);
        require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                "damaged packed checksum accepted");
        badPacked = packed;
        badPacked[4] ^= 1;
        write(path, badPacked);
        require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                "incorrect expanded size accepted");
        badPacked = packed;
        badPacked.push_back(0);
        write(path, badPacked);
        require(DB_ReadKbz(path.string().c_str(), &storage) == -1 && !storage && !liveBytes,
                "trailing packed bytes accepted");
        require(DB_ReadKbz((path.string()+".missing").c_str(), &storage) == 0 && !storage, "missing file not distinguished");
        write(path, fixture(3));
        for (unsigned i = 0; i < 3; ++i) {
            g_zones[i].index = i + 1;
            strcpy(g_zoneNames[i + 1].name, i == 0 ? "code" : "map");
            require(DB_ReadKbz(path.string().c_str(), &g_zones[i].kbz) == 1, "zone setup failed");
        }
        g_zoneCount = 3;
        const size_t oneZone = liveBytes / 3;
        auto *retained = g_zones[2].kbz;
        DB_UnloadXAssetsMemory(&g_zones[1]);
        require(g_zoneCount == 2 && g_zones[1].kbz == retained && liveBytes == 2 * oneZone,
                "zone compaction lost ownership or freed a surviving zone");
        require(!g_zoneNames[2].name[0] && g_zoneNames[3].name[0], "wrong zone name released");
        for (unsigned cycle = 0; cycle < 100; ++cycle) {
            g_zoneCount = 3;
            g_zones[2] = {}; g_zones[2].index = 2; g_zones[2].flags = 0x40000000;
            const auto previousFrees = pmemFrees;
            require(DB_ReadKbz(path.string().c_str(), &g_zones[2].kbz) == 1, "reload failed");
            DB_UnloadXAssetsMemory(&g_zones[2]);
            require(liveBytes == 2 * oneZone && !g_zones[2].kbz && pmemFrees == previousFrees,
                    "reload leaked or used the PMem allocator for a heap zone");
        }
        DB_UnloadXAssetsMemory(&g_zones[1]); DB_UnloadXAssetsMemory(&g_zones[0]);
        require(!g_zoneCount && !liveBytes, "zone shutdown leaked memory");
        for (int i = 2; i < argc; ++i) {
            require(DB_ReadKbz(argv[i], &storage) == 1, argv[i]);
            DB_FreeKbzStorage(storage); require(!liveBytes, "retail zone leaked");
        }
        puts("PASS: KBZ and KBZZ reads, malformed frames, allocation/I/O failures, progress and 100 unload/reload cycles");
    } catch (const std::exception &error) { fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
