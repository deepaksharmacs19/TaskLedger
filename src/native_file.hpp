#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <cstddef>
namespace tl::detail {
// Exclusive process ownership for the lifetime of the descriptor/handle.
class NativeFile {
public:
    explicit NativeFile(const std::filesystem::path& path);
    ~NativeFile() noexcept;
    NativeFile(const NativeFile&) = delete;
    NativeFile& operator=(const NativeFile&) = delete;
    std::uint64_t size();
    void read_at(std::uint64_t offset, std::span<std::byte> bytes);
    void append(std::span<const std::byte> bytes);
    void truncate(std::uint64_t size);
    void sync();
private:
#ifdef _WIN32
    void* handle_{};
#else
    int fd_{-1};
#endif
};
}
