#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace foreverviewer {

// Internal test injection, shared by all seven histories. No host API or env
// switch is involved; production leaves this null.
enum class HistoryIo {
    Directory,
    Open,
    Seek,
    Write,
    ShortWrite,
    Read,
    ShortRead,
    EmptyRead,
    Flush,
    Truncate
};
inline bool (*historyIoFailure)(HistoryIo) noexcept = nullptr;
inline bool HistoryIoFails(HistoryIo operation) noexcept {
    return historyIoFailure && historyIoFailure(operation);
}
inline void ReportHistoryIoFailure(const char *operation) noexcept {
    static std::atomic<bool> reported{false};
    if (!reported.exchange(true))
        std::fprintf(stderr,
                     "race presentation history: archive %s failed; "
                     "keeping bounded RAM history, older rewind uses camera/HUD fallback\n",
                     operation);
}

// Session-local history, not an interchange format. Sparse, automatically
// removed backing files retain old samples without pinning elapsed-time RAM.
template <class T, std::size_t CachePages = 64u>
class PagedHistory {
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(std::is_trivially_copy_assignable_v<T>);
    static_assert(CachePages > 0u);
    static constexpr std::size_t Elements = std::max<std::size_t>(1u, 32768u / sizeof(T));
    static constexpr std::uint64_t Magic = 0x4656484953544f52ull;
    using Valid = std::bitset<Elements>;
    static_assert(std::is_trivially_copyable_v<Valid>);
    static constexpr std::uint64_t PageBytes = sizeof(Magic) + Elements * sizeof(T) + sizeof(Valid);
    struct Page {
        std::array<T, Elements> values{};
        Valid valid;
        std::uint64_t used = 0u;
        bool dirty = false;
    };
    struct CloseFile {
        void operator()(std::FILE *file) const noexcept {
            if (std::fclose(file) != 0) ReportHistoryIoFailure("close");
        }
    };

  public:
    void SetDirectory(const std::string &directory) noexcept {
        try {
            SetDirectory(std::filesystem::u8path(directory));
        } catch (...) {
            Fail("directory");
        }
    }
    void SetDirectory(const std::filesystem::path &directory) noexcept {
        try {
            if (file_) {
                Fail("directory change");
                return;
            }
            directory_ = directory;
            if (!directory_.empty()) return;
#ifdef _WIN32
            if (const char *cache = std::getenv("LOCALAPPDATA"))
                directory_ = std::filesystem::path(cache) / "ForeverViewer";
#else
            if (const char *cache = std::getenv("XDG_CACHE_HOME"))
                directory_ = std::filesystem::path(cache) / "foreverviewer";
            else if (const char *home = std::getenv("HOME"))
                directory_ = std::filesystem::path(home) / ".cache/foreverviewer";
#endif
        } catch (...) {
            Fail("directory");
        }
    }
    class const_iterator {
      public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = const T *;
        using reference = const T &;
        const_iterator() = default;
        const_iterator(const PagedHistory *owner, difference_type index)
            : owner_(owner), index_(index) {}
        reference operator*() const { return (*owner_)[index_]; }
        pointer operator->() const { return &**this; }
        const_iterator &operator++() {
            ++index_;
            return *this;
        }
        const_iterator &operator--() {
            --index_;
            return *this;
        }
        const_iterator operator++(int) {
            auto copy = *this;
            ++*this;
            return copy;
        }
        const_iterator operator--(int) {
            auto copy = *this;
            --*this;
            return copy;
        }
        const_iterator &operator+=(difference_type n) {
            index_ += n;
            return *this;
        }
        const_iterator &operator-=(difference_type n) {
            index_ -= n;
            return *this;
        }
        const_iterator operator+(difference_type n) const {
            auto copy = *this;
            return copy += n;
        }
        const_iterator operator-(difference_type n) const {
            auto copy = *this;
            return copy -= n;
        }
        friend const_iterator operator+(difference_type n, const_iterator it) { return it + n; }
        difference_type operator-(const_iterator rhs) const { return index_ - rhs.index_; }
        reference operator[](difference_type n) const { return *(*this + n); }
        bool operator==(const_iterator rhs) const { return index_ == rhs.index_; }
        bool operator!=(const_iterator rhs) const { return !(*this == rhs); }
        bool operator<(const_iterator rhs) const { return index_ < rhs.index_; }
        bool operator>(const_iterator rhs) const { return rhs < *this; }
        bool operator<=(const_iterator rhs) const { return !(rhs < *this); }
        bool operator>=(const_iterator rhs) const { return !(*this < rhs); }

      private:
        const PagedHistory *owner_ = nullptr;
        difference_type index_ = 0;
    };

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0u; }
    std::size_t CachedBytes() const { return pages_.size() * sizeof(Page); }
    bool ArchiveFailed() const { return failed_; }
    const T *Find(std::size_t index) const {
        if (index >= size_) return nullptr;
        const auto *page = ReadPage(index / Elements);
        return page && page->valid[index % Elements] ? &page->values[index % Elements] : nullptr;
    }
    // Camera clocks are ordered by logical index. On I/O failure, search only
    // still-resident valid samples, never default values in lost archive pages.
    template <class Before>
    std::size_t Bound(Before before) const {
        if (!failed_) {
            std::size_t from = 0u, to = size_;
            while (from < to) {
                const auto middle = from + (to - from) / 2u;
                const auto *sample = Find(middle);
                if (failed_) break;
                if (sample && before(*sample))
                    from = middle + 1u;
                else
                    to = middle;
            }
            if (!failed_) return from;
        }
        for (const auto &entry : pages_) {
            const auto base = entry.first * Elements;
            const auto &page = *entry.second;
            for (std::size_t slot = 0u; slot < Elements && base + slot < size_; ++slot)
                if (page.valid[slot] && !before(page.values[slot])) return base + slot;
        }
        return size_;
    }
    std::optional<std::size_t> Previous(std::size_t index) const {
        if (index == 0u) return std::nullopt;
        if (!failed_) return index - 1u;
        for (auto it = pages_.rbegin(); it != pages_.rend(); ++it) {
            const auto base = it->first * Elements;
            if (base >= index) continue;
            for (auto slot = std::min(Elements, index - base); slot-- > 0u;)
                if (it->second->valid[slot]) return base + slot;
        }
        return std::nullopt;
    }
    const T *Last() const {
        const auto index = Previous(size_);
        return index ? Find(*index) : nullptr;
    }
    const_iterator begin() const { return {this, 0}; }
    const_iterator end() const { return {this, static_cast<std::ptrdiff_t>(size_)}; }
    const T &operator[](std::size_t index) const {
        const auto *value = Find(index);
        return value ? *value : emptyValue_;
    }
    T &operator[](std::size_t index) {
        auto &page = GetPage(index / Elements);
        page.dirty = true;
        page.valid.set(index % Elements);
        return page.values[index % Elements];
    }
    const T &back() const { return (*this)[size_ - 1u]; }
    void push_back(const T &value) {
        const auto index = size_++;
        (*this)[index] = value;
    }
    void erase(const_iterator from, const_iterator to) {
        if (to != end()) throw std::logic_error("history only erases its tail");
        resize(static_cast<std::size_t>(from - begin()));
    }
    void resize(std::size_t count) {
        if (count >= size_) {
            size_ = count;
            return;
        }
        // Preserve the partial last page, but never resurrect a truncated tail.
        const auto remainder = count % Elements;
        if (remainder != 0u) {
            auto &tail = GetPage(count / Elements);
            std::fill(tail.values.begin() + remainder, tail.values.end(), T{});
            for (auto slot = remainder; slot < Elements; ++slot) tail.valid.reset(slot);
            tail.dirty = true;
        }
        const auto keepPages = count / Elements + (remainder != 0u ? 1u : 0u);
        pages_.erase(pages_.lower_bound(keepPages), pages_.end());
        if (file_) {
            if (HistoryIoFails(HistoryIo::Flush) || std::fflush(file_.get()) != 0) Fail("flush");
            const auto bytes = keepPages * PageBytes;
            if (file_ && HistoryIoFails(HistoryIo::Truncate)) Fail("truncate");
            if (file_ && FileSizeAllowed(bytes)) {
#ifdef _WIN32
                if (_chsize_s(_fileno(file_.get()), bytes) != 0)
                    Fail("truncate");
                else
                    archiveBytes_ = bytes;
#else
                if (ftruncate(fileno(file_.get()), static_cast<off_t>(bytes)) != 0)
                    Fail("truncate");
                else
                    archiveBytes_ = bytes;
#endif
            }
        }
        size_ = count;
    }

  private:
    bool FileSizeAllowed(std::uint64_t bytes) const noexcept {
#ifndef _WIN32
        // Preflight whole pages before any write: RLIMIT_FSIZE otherwise sends
        // SIGXFSZ before stdio can return EFBIG to the caller.
        struct rlimit limit;
        if (getrlimit(RLIMIT_FSIZE, &limit) != 0) {
            Fail("file size limit query");
            return false;
        }
        if (limit.rlim_cur != RLIM_INFINITY && bytes > limit.rlim_cur) {
            Fail("file size limit");
            return false;
        }
#else
        (void)bytes;
#endif
        return true;
    }
    void Fail(const char *operation) const noexcept {
        failed_ = true;
        ReportHistoryIoFailure(operation);
        file_.reset();
    }
    bool Seek(std::uint64_t offset) const noexcept {
        if (failed_) return false;
        try {
            if (!file_) {
                if (HistoryIoFails(HistoryIo::Open)) {
                    Fail("open");
                    return false;
                }
                // The host's disk cache is preferred over /tmp (often a RAM disk).
                if (directory_.empty()) {
                    file_.reset(std::tmpfile());
                } else {
                    std::error_code error;
                    if (HistoryIoFails(HistoryIo::Directory)) {
                        Fail("directory");
                        return false;
                    }
                    std::filesystem::create_directories(directory_, error);
                    if (error) {
                        Fail("directory");
                        return false;
                    }
#ifdef _WIN32
                    for (unsigned attempt = 0u; attempt < 100u && !file_; ++attempt) {
                        const auto path = directory_ / ("fv-history-" + std::to_string(_getpid()) +
                                                        "-" + std::to_string(sequence_++));
                        const int fd = _wopen(
                            path.c_str(), _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY | _O_TEMPORARY,
                            _S_IREAD | _S_IWRITE);
                        if (fd >= 0) {
                            file_.reset(_fdopen(fd, "w+b"));
                            if (!file_) _close(fd);
                        }
                    }
#else
                    auto pattern = (directory_ / "fv-history-XXXXXX").string();
                    std::vector<char> name(pattern.begin(), pattern.end());
                    name.push_back('\0');
                    const int fd = mkstemp(name.data());
                    if (fd >= 0) {
                        if (unlink(name.data()) != 0) {
                            close(fd);
                            Fail("unlink");
                            return false;
                        }
                        file_.reset(fdopen(fd, "w+b"));
                        if (!file_) close(fd);
                    }
#endif
                }
                if (!file_) {
                    Fail("open");
                    return false;
                }
            }
            if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
                HistoryIoFails(HistoryIo::Seek)) {
                Fail("seek");
                return false;
            }
#ifdef _WIN32
            if (_fseeki64(file_.get(), offset, SEEK_SET) != 0) {
                Fail("seek");
                return false;
            }
#else
            if (fseeko(file_.get(), static_cast<off_t>(offset), SEEK_SET) != 0) {
                Fail("seek");
                return false;
            }
#endif
            return true;
        } catch (...) {
            Fail("open");
            return false;
        }
    }
    void Flush(std::size_t index, Page &page) const {
        if (!page.dirty || failed_) return;
        if (!FileSizeAllowed((index + 1u) * PageBytes)) return;
        if (!Seek(index * PageBytes)) return;
        const std::uint64_t magic = Magic;
        const auto headerBytes =
            HistoryIoFails(HistoryIo::ShortWrite) ? sizeof(magic) / 2u : sizeof(magic);
        if (HistoryIoFails(HistoryIo::Write) ||
            std::fwrite(&magic, 1u, headerBytes, file_.get()) != sizeof(magic) ||
            std::fwrite(page.values.data(), sizeof(T), Elements, file_.get()) != Elements ||
            std::fwrite(&page.valid, sizeof(page.valid), 1u, file_.get()) != 1u) {
            Fail("write");
            return;
        }
        if (HistoryIoFails(HistoryIo::Flush) || std::fflush(file_.get()) != 0) {
            Fail("flush");
            return;
        }
        archiveBytes_ = std::max(archiveBytes_, (index + 1u) * PageBytes);
        page.dirty = false;
    }
    const Page *ReadPage(std::size_t index) const {
        auto found = pages_.find(index);
        if (found != pages_.end()) {
            found->second->used = ++clock_;
            return found->second.get();
        }
        return failed_ ? nullptr : &GetPage(index);
    }
    Page &GetPage(std::size_t index) const {
        auto found = pages_.find(index);
        if (found != pages_.end()) {
            found->second->used = ++clock_;
            return *found->second;
        }
        if (pages_.size() == CachePages) {
            auto oldest = std::min_element(
                pages_.begin(), pages_.end(),
                [](const auto &a, const auto &b) { return a.second->used < b.second->used; });
            Flush(oldest->first, *oldest->second);
            pages_.erase(oldest);
        }
        auto page = std::make_unique<Page>();
        if (file_ && Seek(index * PageBytes)) {
            std::uint64_t magic = 0u;
            if (HistoryIoFails(HistoryIo::Read)) {
                Fail("read");
            } else {
                const auto headerBytes =
                    HistoryIoFails(HistoryIo::EmptyRead)
                        ? 0u
                        : (HistoryIoFails(HistoryIo::ShortRead) ? sizeof(magic) / 2u
                                                                : sizeof(magic));
                const auto read = std::fread(&magic, 1u, headerBytes, file_.get());
                // EOF is normal only beyond our known file extent. Inside it,
                // even a zero-byte read is a lost archive, not a sparse hole.
                if (std::ferror(file_.get()) ||
                    (read != sizeof(magic) && (read != 0u || index * PageBytes < archiveBytes_))) {
                    Fail("read");
                } else if (read == sizeof(magic) && magic != 0u) {
                    if (magic != Magic ||
                        std::fread(page->values.data(), sizeof(T), Elements, file_.get()) !=
                            Elements ||
                        std::fread(&page->valid, sizeof(page->valid), 1u, file_.get()) != 1u)
                        Fail("read");
                }
            }
            // A short read may leave partial object bytes. Never expose them;
            // subsequent writes replace a whole trivially assignable value.
            if (failed_) page->valid.reset();
        }
        page->used = ++clock_;
        return *pages_.emplace(index, std::move(page)).first->second;
    }
    std::size_t size_ = 0u;
    inline static const T emptyValue_{};
    std::filesystem::path directory_;
#ifdef _WIN32
    inline static std::atomic<std::uint64_t> sequence_{0u};
#endif
    mutable std::uint64_t clock_ = 0u;
    mutable std::uint64_t archiveBytes_ = 0u;
    mutable bool failed_ = false;
    mutable std::map<std::size_t, std::unique_ptr<Page>> pages_;
    mutable std::unique_ptr<std::FILE, CloseFile> file_;
};

}  // namespace foreverviewer
