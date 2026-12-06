#pragma once
#include "taskledger/queue.hpp"
#include <cstddef>
#include <span>
#include <vector>
namespace tl::detail {
using Bytes = std::vector<std::byte>;
constexpr std::size_t max_payload = 1024*1024;
constexpr std::size_t max_text = 4096;
constexpr std::uint32_t max_record = 2*1024*1024;
std::uint32_t crc32(std::span<const std::byte> data);
void put32(Bytes&, std::uint32_t);
void put64(Bytes&, std::uint64_t);
std::uint32_t get32(std::span<const std::byte>, std::size_t&);
std::uint64_t get64(std::span<const std::byte>, std::size_t&);
Bytes encode(const Job&);
Job decode(std::span<const std::byte>);
void validate_job(const Job&);
}
