#include "db_kbz_storage.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#include <unistd.h>
#include <zstd.h>

namespace {
constexpr size_t ReadSize = 256 * 1024;
constexpr unsigned RuntimeBlock = 1;

// T5Jool: a "KBZF" zone is made of independent 4 MiB zstd frames. Worker threads decompress the next frames
// (a few ahead of the reader, so memory stays small) while the loader copies the current one: the single
// zstd stream of a "KBZZ" zone decompressed on one core only, which made big mods slow to load on phones
// with many slow cores.
class FramePipeline {
public:
    bool start(FILE *file, size_t total, size_t frameSize, unsigned frames, std::vector<uint32_t> sizes, long dataStart)
    {
        m_fd = fileno(file);
        m_total = total;
        m_frameSize = frameSize;
        m_frames = frames;
        m_offsets.resize(frames);
        uint64_t at = uint64_t(dataStart);
        for (unsigned f = 0; f < frames; ++f) {
            m_offsets[f] = at;
            at += sizes[f];
        }
        m_sizes = std::move(sizes);
        m_end = at;
        unsigned threads = std::thread::hardware_concurrency();
        threads = std::max(1u, std::min(threads ? threads - 1 : 2u, 6u));
        m_window = threads * 2;
        m_slots.resize(m_window);
        m_ready.assign(m_window, ~0u);
        for (unsigned t = 0; t < threads; ++t)
            m_threads.emplace_back([this] { work(); });
        return true;
    }
    ~FramePipeline()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_quit = true;
        }
        m_cv.notify_all();
        for (auto &t : m_threads) t.join();
    }
    // The decompressed bytes of frame f (waits for them); nullptr on an error.
    const uint8_t *get(unsigned f, size_t &size)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait(lock, [&] { return m_failed || m_ready[f % m_window] == f; });
        if (m_failed) return nullptr;
        size = frameBytes(f);
        return m_slots[f % m_window].data();
    }
    void release(unsigned f)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_consumed = f + 1;
        }
        m_cv.notify_all();
    }
    uint64_t end() const { return m_end; }

private:
    size_t frameBytes(unsigned f) const { return std::min(m_frameSize, m_total - size_t(f) * m_frameSize); }
    void work()
    {
        ZSTD_DCtx *dctx = ZSTD_createDCtx();
        std::vector<uint8_t> in;
        for (;;) {
            unsigned f;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [&] { return m_quit || m_failed || (m_next < m_frames && m_next < m_consumed + m_window); });
                if (m_quit || m_failed || m_next >= m_frames) break;
                f = m_next++;
            }
            bool ok = dctx != nullptr;
            const size_t want = frameBytes(f);
            std::vector<uint8_t> &out = m_slots[f % m_window];
            if (ok) {
                in.resize(m_sizes[f]);
                size_t got = 0;
                while (got < in.size()) {
                    const ssize_t n = pread(m_fd, in.data() + got, in.size() - got, off_t(m_offsets[f] + got));
                    if (n <= 0) break;
                    got += size_t(n);
                }
                out.resize(m_frameSize);
                ok = got == in.size();
                if (ok) {
                    const size_t n = ZSTD_decompressDCtx(dctx, out.data(), want, in.data(), in.size());
                    ok = !ZSTD_isError(n) && n == want;
                }
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (ok) m_ready[f % m_window] = f;
                else m_failed = true;
            }
            m_cv.notify_all();
        }
        if (dctx) ZSTD_freeDCtx(dctx);
    }

    int m_fd = -1;
    size_t m_total = 0, m_frameSize = 0;
    unsigned m_frames = 0, m_window = 1, m_next = 0, m_consumed = 0;
    uint64_t m_end = 0;
    std::vector<uint64_t> m_offsets;
    std::vector<uint32_t> m_sizes;
    std::vector<std::vector<uint8_t>> m_slots;
    std::vector<unsigned> m_ready;
    std::vector<std::thread> m_threads;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_quit = false, m_failed = false;
};

struct Reader {
    FILE *file;
    size_t total, completed;
    KbzProgress progress;
    FramePipeline *frames = nullptr;   // a KBZF zone
    unsigned frame = 0, frameCount = 0;
    const uint8_t *frameData = nullptr;
    size_t framePos = 0, frameSize = 0;
    ZSTD_DStream *stream = nullptr;
    uint8_t *buffer = nullptr;
    ZSTD_inBuffer input{};
    bool frameEnded = false;

    bool decompress(void *destination, size_t size, size_t &written) {
        if (frameEnded) return false;
        if (input.pos == input.size) {
            input = {buffer, fread(buffer, 1, ReadSize, file), 0};
            if (!input.size && ferror(file)) return false;
        }
        ZSTD_outBuffer output{destination, size, 0};
        const size_t before = input.pos;
        const size_t remaining = ZSTD_decompressStream(stream, &output, &input);
        if (ZSTD_isError(remaining)) return false;
        frameEnded = remaining == 0;
        written = output.pos;
        return frameEnded || written != 0 || input.pos != before;
    }

    bool readFramed(uint8_t *out, size_t size) {
        while (size) {
            if (framePos == frameSize) {
                if (frameData) frames->release(frame++);
                if (frame >= frameCount) return false;
                frameData = frames->get(frame, frameSize);
                framePos = 0;
                if (!frameData) return false;
            }
            const size_t n = std::min(size, frameSize - framePos);
            memcpy(out, frameData + framePos, n);
            framePos += n;
            out += n;
            size -= n;
            completed += n;
            if (progress) progress(completed, total);
        }
        return true;
    }

    bool finish() {
        if (completed != total) return false;
        if (frames) return frame + 1 == frameCount && framePos == frameSize;
        if (!stream) return true;
        uint8_t extra;
        while (!frameEnded) {
            size_t written;
            if (!decompress(&extra, 1, written) || written) return false;
        }
        return input.pos == input.size && fgetc(file) == EOF && !ferror(file);
    }

    bool read(void *destination, size_t size) {
        if (size > total - completed) return false;
        if (frames) return readFramed(static_cast<uint8_t *>(destination), size);
        auto *out = static_cast<uint8_t *>(destination);
        while (size) {
            size_t count = std::min(size, ReadSize);
            if (stream) {
                if (!decompress(out, count, count)) return false;
            } else if (fread(out, 1, count, file) != count) {
                return false;
            }
            out += count;
            size -= count;
            completed += count;
            if (progress) progress(completed, total);
        }
        return true;
    }
};

struct Cursor {
    const uint8_t *p;
    size_t remaining;

    bool skip(size_t size) {
        if (size > remaining) return false;
        p += size;
        remaining -= size;
        return true;
    }
    template<typename T> bool take(T &value) {
        if (sizeof(T) > remaining) return false;
        memcpy(&value, p, sizeof(T));
        return skip(sizeof(T));
    }
};

bool contains(const KbzStorage &storage, uint8_t block, uint32_t offset, size_t size) {
    return block < storage.blockCount && storage.blocks[block]
        && offset <= storage.sizes[block] && size <= storage.sizes[block] - offset;
}

bool validate(const KbzStorage &storage) {
    Cursor cursor{storage.metadata, storage.metadataSize};
    for (uint32_t i = 0; i < storage.relocCount; ++i) {
        uint8_t source, target;
        uint32_t offset, targetOffset;
        if (!cursor.take(source) || !cursor.take(offset)
            || !cursor.take(target) || !cursor.take(targetOffset)
            || !contains(storage, source, offset, sizeof(void *))
            || !contains(storage, target, targetOffset, 0)) return false;
    }
    for (uint32_t i = 0; i < storage.assetCount; ++i) {
        uint8_t block;
        uint32_t type, offset;
        if (!cursor.take(type) || !cursor.take(block) || !cursor.take(offset)
            || !contains(storage, block, offset, 1)) return false;
    }
    if (storage.version >= 2) {
        uint32_t strings, slots;
        if (!cursor.take(strings) || strings > cursor.remaining / 2) return false;
        for (uint32_t i = 0; i < strings; ++i) {
            uint16_t length;
            if (!cursor.take(length) || !cursor.skip(length)) return false;
        }
        if (!cursor.take(slots) || slots > cursor.remaining / 5) return false;
        for (uint32_t i = 0; i < slots; ++i) {
            uint8_t block;
            uint32_t offset;
            uint16_t index;
            if (!cursor.take(block) || !cursor.take(offset)
                || !contains(storage, block, offset, sizeof(index))) return false;
            memcpy(&index, storage.blocks[block] + offset, sizeof(index));
            if (index >= strings) return false;
        }
    }
    if (storage.version >= 3) {
        uint32_t slots;
        if (!cursor.take(slots) || slots > cursor.remaining / 5) return false;
        for (uint32_t i = 0; i < slots; ++i) {
            uint8_t block;
            uint32_t offset;
            if (!cursor.take(block) || !cursor.take(offset)
                || !contains(storage, block, offset, sizeof(void *))) return false;
        }
    }
    return cursor.remaining == 0;
}

bool readStorage(Reader &reader, KbzStorage &storage) {
    char magic[4];
    if (!reader.read(magic, sizeof(magic)) || memcmp(magic, "KBZ1", 4)
        || !reader.read(&storage.version, 4) || storage.version < 1 || storage.version > 3
        || !reader.read(&storage.blockCount, 4) || !storage.blockCount || storage.blockCount > 16
        || !reader.read(storage.sizes, storage.blockCount * 4)
        || !reader.read(&storage.relocCount, 4) || !reader.read(&storage.assetCount, 4)) return false;

    uint64_t storedBytes = 0;
    for (unsigned i = 0; i < storage.blockCount; ++i)
        if (i != RuntimeBlock) storedBytes += storage.sizes[i];
    const uint64_t tableBytes = uint64_t(storage.relocCount) * 10 + uint64_t(storage.assetCount) * 9;
    if (storedBytes + tableBytes > reader.total - reader.completed) return false;
    storage.metadataSize = reader.total - reader.completed - size_t(storedBytes);

    for (unsigned i = 0; i < storage.blockCount; ++i) {
        if (!storage.sizes[i]) continue;
        storage.blocks[i] = static_cast<uint8_t *>(i == RuntimeBlock
            ? calloc(1, storage.sizes[i]) : malloc(storage.sizes[i]));
        if (!storage.blocks[i]) return false;
        if (i != RuntimeBlock && !reader.read(storage.blocks[i], storage.sizes[i])) return false;
    }
    storage.metadata = static_cast<uint8_t *>(malloc(std::max(size_t(1), storage.metadataSize)));
    return storage.metadata && reader.read(storage.metadata, storage.metadataSize)
        && reader.finish() && validate(storage);
}
}

int DB_ReadKbz(const char *path, KbzStorage **storage, KbzProgress progress) {
    *storage = nullptr;
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? 0 : -1;
    long length = -1;
    if (fseek(file, 0, SEEK_END) == 0) length = ftell(file);
    if (length < 20 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    auto *result = static_cast<KbzStorage *>(calloc(1, sizeof(KbzStorage)));
    Reader reader{file, size_t(length), 0, progress};
    std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)> stream(nullptr, ZSTD_freeDStream);
    std::unique_ptr<uint8_t, decltype(&free)> buffer(nullptr, free);
    std::unique_ptr<FramePipeline> pipeline;
    char magic[4];
    bool ready = fread(magic, 1, sizeof(magic), file) == sizeof(magic);
    if (ready && memcmp(magic, "KBZZ", 4) == 0) {
        uint8_t lengthBytes[8];
        ready = fread(lengthBytes, 1, sizeof(lengthBytes), file) == sizeof(lengthBytes);
        if (ready) {
            uint64_t uncompressedLength = 0;
            for (unsigned i = 0; i < sizeof(lengthBytes); ++i)
                uncompressedLength |= uint64_t(lengthBytes[i]) << (8 * i);
            ready = uncompressedLength >= 20 && uncompressedLength <= std::numeric_limits<size_t>::max();
            if (ready) {
                stream.reset(ZSTD_createDStream());
                buffer.reset(static_cast<uint8_t *>(malloc(ReadSize)));
                ready = stream && buffer && !ZSTD_isError(ZSTD_initDStream(stream.get()));
                reader.total = size_t(uncompressedLength);
                reader.stream = stream.get();
                reader.buffer = buffer.get();
            }
        }
    } else if (ready && memcmp(magic, "KBZF", 4) == 0) {
        uint8_t head[16];
        ready = fread(head, 1, sizeof(head), file) == sizeof(head);
        uint64_t uncompressedLength = 0;
        uint32_t frameSize = 0, frameCount = 0;
        if (ready) {
            for (unsigned i = 0; i < 8; ++i) uncompressedLength |= uint64_t(head[i]) << (8 * i);
            for (unsigned i = 0; i < 4; ++i) frameSize |= uint32_t(head[8 + i]) << (8 * i);
            for (unsigned i = 0; i < 4; ++i) frameCount |= uint32_t(head[12 + i]) << (8 * i);
            ready = uncompressedLength >= 20 && uncompressedLength <= std::numeric_limits<size_t>::max()
                && frameSize >= 4096 && frameCount == (uncompressedLength + frameSize - 1) / frameSize;
        }
        std::vector<uint32_t> sizes(ready ? frameCount : 0);
        for (uint32_t f = 0; ready && f < frameCount; ++f) {
            uint8_t b[4];
            ready = fread(b, 1, 4, file) == 4;
            sizes[f] = b[0] | b[1] << 8 | b[2] << 16 | uint32_t(b[3]) << 24;
        }
        if (ready) {
            pipeline.reset(new FramePipeline);
            pipeline->start(file, size_t(uncompressedLength), frameSize, frameCount, std::move(sizes), ftell(file));
            ready = pipeline->end() == uint64_t(length);
            reader.total = size_t(uncompressedLength);
            reader.frames = pipeline.get();
            reader.frameCount = frameCount;
        }
    } else if (ready) {
        ready = fseek(file, 0, SEEK_SET) == 0;
    }
    if (ready && progress) progress(0, reader.total);
    const bool ok = ready && result && readStorage(reader, *result);
    pipeline.reset();   // stops the workers before the file closes
    fclose(file);
    if (!ok) {
        DB_FreeKbzStorage(result);
        return -1;
    }
    if (stream)
        printf("[kbz] packed zone (openblops-kbzz-1): %s, %zu bytes unpacked\n", path, reader.total);
    else if (reader.frames)
        printf("[kbz] packed zone (t5jool-kbzf, %u frames on several cores): %s, %zu bytes unpacked\n",
               reader.frameCount, path, reader.total);
    *storage = result;
    return 1;
}

void DB_FreeKbzStorage(KbzStorage *storage) {
    if (!storage) return;
    for (auto *block : storage->blocks) free(block);
    free(storage->metadata);
    free(storage);
}
