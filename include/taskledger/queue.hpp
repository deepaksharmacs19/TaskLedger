#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tl {
using Id = std::uint64_t;
using Time = std::int64_t; // Unix milliseconds, supplied by caller.
enum class State : std::uint8_t { ready=1, leased=2, succeeded=3, dead=4 };
std::string_view state_name(State state);
class Error : public std::runtime_error {
public: using std::runtime_error::runtime_error;
};
class Corruption : public Error {
public: using Error::Error;
};
class Conflict : public Error {
public: using Error::Error;
};
class StorageError : public Error {
public: using Error::Error;
};
struct Job {
    Id id{};
    std::string key;
    std::string payload;
    State state{State::ready};
    std::uint32_t attempts{};
    std::uint32_t max_attempts{};
    Time available_at{};
    Time lease_until{};
    Id token{};
    std::string worker;
    std::string last_error;
    bool operator==(const Job&) const = default;
};
struct Recovery {
    std::uint64_t records{};
    std::uint64_t discarded_tail_bytes{};
};
enum class FaultPoint { after_header, after_payload, after_sync };
struct Options {
    // Test-only fault hook, invoked with queue lock held. Never reenter queue.
    std::function<void(FaultPoint)> fault_hook;
};
class Queue {
public:
    explicit Queue(const std::filesystem::path& log, Options options = {});
    ~Queue();
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;
    Queue(Queue&&) = delete;
    Queue& operator=(Queue&&) = delete;
    // Reusing a nonempty key returns the original id if payload/max_attempts match.
    // The original availability time is retained.
    Id enqueue(std::string payload, std::string key, Time available_at,
               std::uint32_t max_attempts = 3);
    std::optional<Job> reserve(std::string worker, Time now, Time lease_ms);
    void ack(Id id, Id token, Time now);
    void fail(Id id, Id token, Time now, Time retry_delay_ms, std::string reason);
    std::size_t reap(Time now);
    std::optional<Job> get(Id id) const;
    std::vector<Job> list() const;
    Recovery recovery() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace tl
