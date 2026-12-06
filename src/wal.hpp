#pragma once
#include "codec.hpp"
#include "native_file.hpp"
namespace tl::detail {
constexpr std::size_t header_size=24;
class Wal {
public:
    Wal(const std::filesystem::path& path, Options options);
    Recovery replay(const std::function<void(Id,const Job&)>& apply);
    Id next_sequence() const;
    void append(const Job& job);
private:
    NativeFile file_;
    Options options_;
    Id seq_{};
};
}
