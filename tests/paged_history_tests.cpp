#include "app/viewer/paged_history.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
struct Sample {
    std::uint64_t clockMs = 123u;
    std::array<std::uint64_t, 100u> payload{};
};
void Require(bool condition) {
    if (!condition) throw std::runtime_error("paged history regression");
}
std::optional<foreverviewer::HistoryIo> failedOperation;
bool InjectFailure(foreverviewer::HistoryIo operation) noexcept {
    return failedOperation == operation;
}
void TestFailure(foreverviewer::HistoryIo operation, const std::filesystem::path &directory) {
    using foreverviewer::HistoryIo;
    foreverviewer::PagedHistory<Sample, 3u> history;
    history.SetDirectory(directory);
    const bool atOpen = operation == HistoryIo::Directory || operation == HistoryIo::Open;
    failedOperation = atOpen ? std::optional<HistoryIo>(operation) : std::nullopt;
    foreverviewer::historyIoFailure = InjectFailure;
    for (std::uint64_t i = 0u; i < 1000u; ++i) {
        Sample sample;
        sample.clockMs = i * 10u;
        sample.payload.fill(i);
        history.push_back(sample);
    }
    if (!atOpen) {
        Require(!history.ArchiveFailed());
        Require(history.Find(100u) && history.Find(999u));
        failedOperation = operation;
        if (operation == HistoryIo::Read || operation == HistoryIo::ShortRead || operation == HistoryIo::EmptyRead || operation == HistoryIo::Seek) {
            history.Find(0u);
        } else if (operation == HistoryIo::Truncate) {
            history.resize(951u);
        } else {
            for (std::uint64_t i = 1000u; i < 1200u; ++i) history.push_back(Sample{i * 10u, {}});
        }
    }
    Require(history.ArchiveFailed());
    if (operation == HistoryIo::Read || operation == HistoryIo::ShortRead || operation == HistoryIo::EmptyRead || operation == HistoryIo::Seek)
        Require(history.Find(100u) && history.Find(999u));
    foreverviewer::historyIoFailure = nullptr;
    Require(history.CachedBytes() < 102400u);
    std::vector<std::size_t> resident;
    for (std::size_t i = 0u; i < history.size(); ++i) {
        if (const auto *sample = history.Find(i)) {
            Require(sample->clockMs == i * 10u);
            resident.push_back(i);
        }
    }
    Require(!resident.empty() && resident.size() < history.size());
    for (std::uint64_t time = 0u; time < 13000u; time += 37u) {
        const auto it = std::lower_bound(resident.begin(), resident.end(), time,
                [](auto index, auto clock) { return index * 10u < clock; });
        const auto bound = history.Bound([&](const auto &sample) { return sample.clockMs < time; });
        Require(bound == (it == resident.end() ? history.size() : *it));
        const auto previous = history.Previous(bound);
        Require(previous == (it == resident.begin() ? std::nullopt : std::optional<std::size_t>(*(it - 1))));
    }
    const auto from = history.size();
    for (std::size_t i = from; i < from + 10000u; ++i) history.push_back(Sample{i * 10u, {}});
    Require(history.Find(from) == nullptr);
    Require(history.Last() && history.Last()->clockMs == (history.size() - 1u) * 10u);
    Require(history.CachedBytes() < 102400u);
    history.resize(11u);
    history.resize(from + 10000u);
    Require(!history.Find(from));
}

void TestLargeOffsetsAndCleanup(const std::filesystem::path &directory) {
    const auto filesBefore = std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{});
    {
        foreverviewer::PagedHistory<std::optional<std::uint64_t>, 1u> sparse;
        sparse.SetDirectory(directory.u8string());
        constexpr std::size_t beyond4GB = 300000000u;
        static_assert(beyond4GB * sizeof(std::optional<std::uint64_t>) > 0x100000000ull);
        sparse.resize(beyond4GB + 1u);
        sparse[beyond4GB] = 0xabcdef1234567890ull;
        sparse[0u] = 17u;  // Evicts the high page: seek/write beyond 4 GiB.
        Require(!sparse.ArchiveFailed());
        Require(sparse.Find(beyond4GB) && *sparse.Find(beyond4GB) == 0xabcdef1234567890ull);
        Require(sparse.Find(0u) && *sparse.Find(0u) == 17u);
#ifdef _WIN32
        const auto liveFiles = std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{});
        Require(liveFiles == filesBefore + 1);
        for (const auto &file : std::filesystem::directory_iterator(directory)) {
            Require(file.file_size() > 0x100000000ull);
            std::cout << "Windows temporary archive bytes=" << file.file_size() << '\n';
        }
#else
        Require(std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{}) == filesBefore);
#endif
    }
    Require(std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{}) == filesBefore);
    std::cout << "temporary archive cleanup verified\n";
}
}

int main() {
    const auto directory = std::filesystem::temp_directory_path() /
#ifdef _WIN32
            (L"fv-history-\u00e9-" + std::to_wstring(_getpid()));
#else
            ("fv-history-test-" + std::to_string(getpid()));
#endif
    std::filesystem::create_directories(directory);
    TestLargeOffsetsAndCleanup(directory);
#ifndef _WIN32
    {
        struct rlimit saved;
        Require(getrlimit(RLIMIT_FSIZE, &saved) == 0);
        auto limited = saved;
        limited.rlim_cur = std::min<rlim_t>(saved.rlim_max, 65536u);
        Require(setrlimit(RLIMIT_FSIZE, &limited) == 0);
        foreverviewer::PagedHistory<Sample, 1u> capped;
        capped.SetDirectory(directory);
        for (std::size_t i = 0u; i < 1000u; ++i) capped.push_back(Sample{i, {}});
        Require(capped.ArchiveFailed() && capped.Last()->clockMs == 999u);
        Require(setrlimit(RLIMIT_FSIZE, &saved) == 0);
    }
#endif
    for (auto operation : {foreverviewer::HistoryIo::Directory, foreverviewer::HistoryIo::Open,
            foreverviewer::HistoryIo::Seek, foreverviewer::HistoryIo::Write,
            foreverviewer::HistoryIo::ShortWrite, foreverviewer::HistoryIo::Read,
            foreverviewer::HistoryIo::ShortRead, foreverviewer::HistoryIo::EmptyRead, foreverviewer::HistoryIo::Flush,
            foreverviewer::HistoryIo::Truncate}) TestFailure(operation, directory);
    {
        const auto invalid = directory / "not-a-directory";
        { std::ofstream file(invalid); file << "x"; }
        foreverviewer::PagedHistory<Sample, 1u> unwritable;
        unwritable.SetDirectory(invalid / "child");
        for (std::size_t i = 0u; i < 100u; ++i) unwritable.push_back(Sample{i, {}});
        Require(unwritable.ArchiveFailed() && unwritable.Last()->clockMs == 99u);
    }
    std::filesystem::remove_all(directory);
    foreverviewer::PagedHistory<Sample, 3u> history;
    history.SetDirectory(std::filesystem::temp_directory_path());
    for (std::uint64_t i = 0u; i < 240000u; ++i) {
        Sample sample;
        sample.clockMs = i * 10u;
        sample.payload.fill(i ^ 0xfeedbeefu);
        history.push_back(sample);
    }
    Require(history.CachedBytes() < 102400u);
    const auto &read = history;
    for (std::size_t i = history.size(); i-- > 0u;) {
        Require(read[i].clockMs == i * 10u);
        for (auto value : read[i].payload) Require(value == (i ^ 0xfeedbeefu));
    }
    for (std::size_t i = 0u; i < 240000u; i += 379u) {
        auto after = std::lower_bound(history.begin(), history.end(), i * 10u,
                [](const Sample &s, auto time) { return s.clockMs < time; });
        Require(after - history.begin() == static_cast<std::ptrdiff_t>(i));
    }
    history.erase(history.begin() + 101, history.end());
    history.resize(240000u);
    Require(read[100u].clockMs == 1000u);
    Require(read[101u].clockMs == 123u);
    Require(read[100000u].clockMs == 123u);
    history[200000u].clockMs = 42u;
    history.resize(0u);
    history.resize(240000u);
    Require(read[200000u].clockMs == 123u);
    history.push_back(Sample{});
    auto moved = std::move(history);
    Require(moved.size() == 240001u && moved[240000u].clockMs == 123u);

    foreverviewer::PagedHistory<std::optional<std::uint32_t>, 2u> hud;
    hud.resize(240000u);
    hud[239999u] = 17u;
    Require(!hud[0u] && !hud[100000u] && hud[239999u] == 17u);
    hud.resize(238001u);
    hud.resize(240000u);
    Require(!hud[239999u]);
    foreverviewer::PagedHistory<std::optional<std::uint32_t>, 2u> failedHud;
    failedHud.SetDirectory(std::filesystem::temp_directory_path() / "fv-invalid-directory" / "child");
    failedOperation = foreverviewer::HistoryIo::Open;
    foreverviewer::historyIoFailure = InjectFailure;
    failedHud.resize(240001u);
    failedHud[240000u] = 17u;
    failedHud[100000u] = 18u;
    failedHud[0u] = 19u;
    foreverviewer::historyIoFailure = nullptr;
    Require(failedHud.ArchiveFailed() && failedHud.size() == 240001u);
    Require(!failedHud.Find(240000u));
    Require(failedHud.Find(100000u) && *failedHud.Find(100000u) == 18u);
    failedHud[239999u] = 20u;
    Require(failedHud.size() == 240001u && *failedHud.Find(239999u) == 20u);
    foreverviewer::PagedHistory<Sample, 3u> edited;
    edited.SetDirectory(std::filesystem::temp_directory_path());
    std::vector<Sample> expected;
    std::uint32_t random = 17u;
    const auto next = [&] { random = random * 1664525u + 1013904223u; return random; };
    for (unsigned edit = 0u; edit < 1000u; ++edit) {
        if (next() % 3u == 0u) {
            const auto count = next() % 10000u;
            edited.resize(count);
            expected.resize(count);
        } else {
            Sample sample;
            sample.clockMs = next();
            sample.payload.fill(next());
            edited.push_back(sample);
            expected.push_back(sample);
        }
        const auto &readEdited = edited;
        for (unsigned check = 0u; check < 16u && !expected.empty(); ++check) {
            const auto index = next() % expected.size();
            Require(readEdited[index].clockMs == expected[index].clockMs);
            Require(readEdited[index].payload == expected[index].payload);
        }
    }
    std::cout << "40-minute archive, reverse reads, sparse gaps, truncate/regrow, move; "
            "all I/O failures, bounded fallback, >4-GiB seek/read/write, file cleanup: passed\n";
}
