#include "engine/core/fast_string.h"
#include "engine/resources/system_file_name.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_file_operations.h"
#include "engine/resources/system_manager_file.h"
#include "platform/native/native_system_file_operations.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace {
bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}
CFastStringInt EngineName(const std::filesystem::path &path, bool directory = false) {
    auto text = path.u8string();
    if (directory) text += '/';
    CFastStringInt result;
    result.SetUtf8(SStringParam(text));
    CSystemFileName::Normalize(result, 0);
    return result;
}
struct TemporaryDirectory {
    std::filesystem::path path;
    ~TemporaryDirectory() { std::filesystem::remove_all(path); }
};
}  // namespace

int main() {
    bool okay = true;
    auto *previous = tmnf::platform::GetSystemFileOperations();
    tmnf::platform::SetSystemFileOperations(nullptr);
    std::uint64_t sentinel = 123u;
    okay &= Check(!CSystemManagerFile::GetTimeWrite(CFastStringInt(L"missing"), sentinel) && sentinel == 123u,
                  "absent file backend overwrote timestamp output");
    tmnf::platform::InstallNativeSystemFileOperations();
    TemporaryDirectory temporary;
    for (unsigned attempt = 0; ; ++attempt) {
        temporary.path = std::filesystem::temp_directory_path() / ("fv-file-time-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(attempt));
        if (std::filesystem::create_directory(temporary.path)) break;
    }
    const auto file = temporary.path / "source.zip";
    std::ofstream(file, std::ios::binary) << "timestamp fixture";
    okay &= Check(CSystemManagerFile::IsFileExists(EngineName(file)) &&
                  !CSystemManagerFile::IsFolderExists(EngineName(file)),
                  "native backend confused a file with a folder");
    okay &= Check(!CSystemManagerFile::IsFileExists(EngineName(temporary.path)) &&
                  CSystemManagerFile::IsFolderExists(EngineName(temporary.path, true)),
                  "native backend confused a folder with a file");
    okay &= Check(!CSystemManagerFile::IsFileExists(EngineName(temporary.path / "missing")) &&
                  !CSystemManagerFile::IsFolderExists(EngineName(temporary.path / "missing", true)),
                  "native backend admitted a missing path");
    {
        const auto folder = temporary.path / "Includes";
        std::filesystem::create_directory(folder);
        std::ofstream(folder / "shader.txt", std::ios::binary) << "native include";
        CSystemEngine engine;
        CSystemEngine::Scope scope(engine);
        CSystemFidsDrive root;
        root.SetDirName(EngineName(temporary.path));
        const CFastStringInt query("Includes\\shader.txt");
        okay &= Check(root.FindFid(query, 0, CSystemFids::FindWay_ChildrenOnly) == nullptr,
                      "non-browsing lookup discovered an unregistered file");
        auto *fid = dynamic_cast<CSystemFidFile *>(root.FindFid(query, 1, CSystemFids::FindWay_ChildrenOnly));
        okay &= Check(fid != nullptr && fid->FileByteSize() == 14u && fid->FileExists(),
                      "physical folder/file discovery did not populate metadata");
        okay &= Check(fid && root.FindFid(query, 0, CSystemFids::FindWay_ChildrenOnly) == fid,
                      "discovered file identity was not retained");
        auto *buffer = fid ? fid->BufferOpen(CClassicBuffer::EMode::Read) : nullptr;
        char actual[14]{};
        okay &= Check(buffer && buffer->Read(actual, sizeof actual) == sizeof actual &&
                      std::string_view(actual, sizeof actual) == "native include",
                      "discovered physical include payload differs");
        if (buffer) fid->BufferClose(buffer);
    }
    const std::int64_t seconds[] = {-1, 0, 1, 1760000000};
    const long nanos[] = {999999999l, 0l, 123456789l, 987654300l};
    for (unsigned i = 0; i < 4; ++i) {
        const std::uint64_t expected = (static_cast<std::uint64_t>(seconds[i]) + 11644473600ull) * 10000000ull + nanos[i] / 100u;
#ifdef _WIN32
        const HANDLE handle = ::CreateFileW(file.c_str(), FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const FILETIME time{static_cast<DWORD>(expected), static_cast<DWORD>(expected >> 32u)};
        okay &= Check(handle != INVALID_HANDLE_VALUE && ::SetFileTime(handle, nullptr, nullptr, &time),
                      "cannot set test file timestamp");
        if (handle != INVALID_HANDLE_VALUE) ::CloseHandle(handle);
#else
        const timespec times[] = {{seconds[i], nanos[i]}, {seconds[i], nanos[i]}};
        okay &= Check(::utimensat(AT_FDCWD, file.c_str(), times, 0) == 0, "cannot set test file timestamp");
#endif
        std::uint64_t actual = 0;
        okay &= Check(CSystemManagerFile::GetTimeWrite(EngineName(file), actual) && actual == expected,
                      "file timestamp lost its FILETIME epoch, sign or 100-nanosecond precision");
    }
    std::uint64_t actual = 123u;
    okay &= Check(!CSystemManagerFile::GetTimeWrite(EngineName(temporary.path / "missing"), actual) && actual == 123u,
                  "missing file overwrote timestamp output");
    okay &= Check(!CSystemManagerFile::GetTimeWrite(EngineName(temporary.path), actual) && actual == 123u,
                  "non-directory filename accepted a directory handle");
    okay &= Check(CSystemManagerFile::GetTimeWrite(EngineName(temporary.path, true), actual),
                  "normalized directory name did not enable directory timestamp access");
    tmnf::platform::SetSystemFileOperations(previous);
    return okay ? 0 : 1;
}
