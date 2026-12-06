#include "native_file.hpp"
#include "taskledger/queue.hpp"
#include <algorithm>
#include <limits>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace tl::detail {
namespace {
#ifdef _WIN32
[[noreturn]] void fail(const char* op) {
    throw StorageError(std::string(op) + " failed (Win32 " +
                       std::to_string(GetLastError()) + ")");
}
void seek(void* h, std::uint64_t pos, DWORD origin = FILE_BEGIN) {
    if (pos > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max()))
        throw StorageError("file offset overflow");
    LARGE_INTEGER value{};
    value.QuadPart = static_cast<LONGLONG>(pos);
    if (!SetFilePointerEx(h, value, nullptr, origin)) fail("seek");
}
#else
[[noreturn]] void fail(const char* op) {
    const int code = errno;
    throw StorageError(std::string(op) + ": " + std::strerror(code));
}
off_t offset(std::uint64_t value) {
    if (value > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()))
        throw StorageError("file offset overflow");
    return static_cast<off_t>(value);
}
void sync_fd(int fd) {
    int rc;
    do { rc = ::fsync(fd); } while (rc < 0 && errno == EINTR);
    if (rc < 0) fail("fsync");
}
#endif
}
NativeFile::NativeFile(const std::filesystem::path& path) {
#ifdef _WIN32
    // No sharing: another process cannot open or delete the active WAL.
    handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                          nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE) { handle_=nullptr; fail("open WAL"); }
#else
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd_ < 0) fail("open WAL");
    try {
        if (::flock(fd_, LOCK_EX | LOCK_NB) < 0) fail("lock WAL");
        struct stat st{};
        if (::fstat(fd_, &st) < 0) fail("fstat");
        if (!S_ISREG(st.st_mode)) throw StorageError("WAL must be a regular file");
        // Make a newly created directory entry durable before acknowledging writes.
        auto parent = path.parent_path();
        if (parent.empty()) parent = ".";
        int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir < 0) fail("open WAL parent");
        try { sync_fd(dir); } catch (...) { ::close(dir); throw; }
        ::close(dir);
    } catch (...) {
        ::close(fd_); fd_=-1; throw;
    }
#endif
}
NativeFile::~NativeFile() noexcept {
#ifdef _WIN32
    if (handle_) CloseHandle(handle_);
#else
    if (fd_ >= 0) ::close(fd_);
#endif
}
std::uint64_t NativeFile::size() {
#ifdef _WIN32
    LARGE_INTEGER n{};
    if (!GetFileSizeEx(handle_, &n)) fail("size");
    return static_cast<std::uint64_t>(n.QuadPart);
#else
    struct stat st{};
    if (::fstat(fd_, &st) < 0) fail("fstat");
    return static_cast<std::uint64_t>(st.st_size);
#endif
}
void NativeFile::read_at(std::uint64_t pos, std::span<std::byte> bytes) {
#ifdef _WIN32
    seek(handle_, pos);
#endif
    while (!bytes.empty()) {
#ifdef _WIN32
        DWORD count{};
        auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u<<20));
        if (!ReadFile(handle_, bytes.data(), chunk, &count, nullptr)) fail("read");
#else
        auto count = ::pread(fd_, bytes.data(), std::min<std::size_t>(bytes.size(), 1u<<20), offset(pos));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) fail("pread");
#endif
        if (count == 0) throw StorageError("unexpected end of WAL");
        auto n = static_cast<std::size_t>(count);
        bytes = bytes.subspan(n); pos += n;
    }
}
void NativeFile::append(std::span<const std::byte> bytes) {
#ifdef _WIN32
    seek(handle_, 0, FILE_END);
#else
    if (::lseek(fd_, 0, SEEK_END) < 0) fail("seek end");
#endif
    while (!bytes.empty()) {
#ifdef _WIN32
        DWORD count{};
        auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u<<20));
        if (!WriteFile(handle_, bytes.data(), chunk, &count, nullptr)) fail("write");
#else
        auto count = ::write(fd_, bytes.data(), std::min<std::size_t>(bytes.size(), 1u<<20));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) fail("write");
#endif
        if (count == 0) throw StorageError("zero-byte WAL write");
        bytes = bytes.subspan(static_cast<std::size_t>(count));
    }
}
void NativeFile::truncate(std::uint64_t n) {
#ifdef _WIN32
    seek(handle_, n);
    if (!SetEndOfFile(handle_)) fail("truncate");
#else
    if (::ftruncate(fd_, offset(n)) < 0) fail("truncate");
#endif
}
void NativeFile::sync() {
#ifdef _WIN32
    if (!FlushFileBuffers(handle_)) fail("flush WAL");
#else
    sync_fd(fd_);
#endif
}
}
