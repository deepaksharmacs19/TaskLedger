#include "taskledger/queue.hpp"
#include "wal.hpp"
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

namespace tl {
std::string_view state_name(State s) {
    switch(s) {
    case State::ready: return "ready";
    case State::leased: return "leased";
    case State::succeeded: return "succeeded";
    case State::dead: return "dead";
    }
    return "unknown";
}
namespace {
Time add_time(Time now, Time delay) {
    if(now<0 || delay<0 || now>std::numeric_limits<Time>::max()-delay)
        throw Error("invalid or overflowing timestamp");
    return now+delay;
}
void check_text(std::string_view s, std::size_t max, const char* label) {
    if(s.size()>max) throw Error(std::string(label)+" exceeds size limit");
}
void clear_lease(Job& j) {
    j.worker.clear(); j.token=0; j.lease_until=0;
}
using Index=std::set<std::pair<Time,Id>>;
}
struct Queue::Impl {
    mutable std::mutex mutex;
    detail::Wal wal;
    std::map<Id,Job> jobs;
    std::unordered_map<std::string,Id> keys;
    Index ready, leased;
    Recovery recovered;
    bool poisoned=false;

    Impl(const std::filesystem::path& path, Options opts)
        : wal(path,std::move(opts)) {
        recovered=wal.replay([this](Id seq,const Job& j){apply(seq,j);});
    }
    void healthy() const {
        if(poisoned) throw StorageError("queue is poisoned; close and reopen to resolve commit outcome");
    }
    void remove_index(const Job& j) {
        if(j.state==State::ready) ready.erase({j.available_at,j.id});
        if(j.state==State::leased) leased.erase({j.lease_until,j.id});
    }
    void add_index(const Job& j) {
        if(j.state==State::ready) ready.emplace(j.available_at,j.id);
        if(j.state==State::leased) leased.emplace(j.lease_until,j.id);
    }
    // Same transition validator is used for live commits and recovery.
    void validate_transition(Id seq,const Job& j) const {
        detail::validate_job(j);
        auto it=jobs.find(j.id);
        if(it==jobs.end()) {
            if(j.id!=seq || j.state!=State::ready || j.attempts!=0 ||
               (!j.key.empty() && keys.contains(j.key)))
                throw Corruption("invalid enqueue transition");
            return;
        }
        const Job& old=it->second;
        if(j.key!=old.key || j.payload!=old.payload || j.max_attempts!=old.max_attempts)
            throw Corruption("immutable job fields changed");
        if(old.state==State::ready && j.state==State::leased) {
            if(j.attempts!=old.attempts+1 || j.token!=seq ||
               j.available_at!=old.available_at)
                throw Corruption("invalid reservation transition");
        } else if(old.state==State::leased && j.state!=State::leased) {
            if(j.attempts!=old.attempts)
                throw Corruption("invalid completion attempt count");
        } else throw Corruption("illegal job state transition");
    }
    void apply(Id seq,const Job& j) {
        validate_transition(seq,j);
        auto it=jobs.find(j.id);
        if(it!=jobs.end()) remove_index(it->second);
        else if(!j.key.empty()) keys.emplace(j.key,j.id);
        jobs.insert_or_assign(j.id,j);
        add_index(j);
    }
    void commit(const Job& j) {
        auto seq=wal.next_sequence();
        validate_transition(seq,j);
        // Never publish volatile state before durable append. Any exception during
        // append or publication has an ambiguous outcome: poison until replay.
        try {
            wal.append(j);
            apply(seq,j);
        } catch(...) {
            poisoned=true;
            throw;
        }
    }
    Job checked_lease(Id id,Id token,Time now) const {
        if(now<0) throw Error("negative time");
        auto it=jobs.find(id);
        if(it==jobs.end()) throw Conflict("unknown job");
        const Job& j=it->second;
        if(j.state!=State::leased || j.token!=token || !token || now>=j.lease_until)
            throw Conflict("stale, missing or expired lease");
        return j;
    }
    void retry_or_dead(Job j,Time available,std::string reason) {
        j.state=j.attempts>=j.max_attempts?State::dead:State::ready;
        j.available_at=available;
        j.last_error=std::move(reason);
        clear_lease(j); commit(j);
    }
    std::size_t reap_locked(Time now) {
        if(now<0) throw Error("negative time");
        std::size_t count=0;
        while(!leased.empty() && leased.begin()->first<=now) {
            auto id=leased.begin()->second;
            retry_or_dead(jobs.at(id),now,"lease expired");
            ++count;
        }
        return count;
    }
};
Queue::Queue(const std::filesystem::path& path, Options opts)
    : impl_(std::make_unique<Impl>(path,std::move(opts))) {}
Queue::~Queue()=default;
Id Queue::enqueue(std::string payload,std::string key,Time available,std::uint32_t max_attempts) {
    std::lock_guard lock(impl_->mutex);
    auto& q=*impl_; q.healthy();
    check_text(payload,detail::max_payload,"payload");
    check_text(key,detail::max_text,"key");
    if(available<0 || !max_attempts || max_attempts>1000)
        throw Error("invalid availability or max attempts");
    if(!key.empty()) {
        auto it=q.keys.find(key);
        if(it!=q.keys.end()) {
            const auto& j=q.jobs.at(it->second);
            if(j.payload!=payload || j.max_attempts!=max_attempts)
                throw Conflict("idempotency key already used with different job data");
            return j.id;
        }
    }
    Job j;
    j.id=q.wal.next_sequence(); j.payload=std::move(payload); j.key=std::move(key);
    j.max_attempts=max_attempts; j.available_at=available;
    q.commit(j); return j.id;
}
std::optional<Job> Queue::reserve(std::string worker,Time now,Time lease_ms) {
    std::lock_guard lock(impl_->mutex);
    auto& q=*impl_; q.healthy();
    check_text(worker,detail::max_text,"worker");
    if(worker.empty() || lease_ms<=0) throw Error("worker and positive lease required");
    auto deadline=add_time(now,lease_ms);
    q.reap_locked(now);
    if(q.ready.empty() || q.ready.begin()->first>now) return std::nullopt;
    Job j=q.jobs.at(q.ready.begin()->second);
    j.state=State::leased; ++j.attempts;
    j.token=q.wal.next_sequence(); j.worker=std::move(worker); j.lease_until=deadline;
    q.commit(j); return j;
}
void Queue::ack(Id id,Id token,Time now) {
    std::lock_guard lock(impl_->mutex);
    auto& q=*impl_; q.healthy();
    Job j=q.checked_lease(id,token,now);
    j.state=State::succeeded; clear_lease(j); q.commit(j);
}
void Queue::fail(Id id,Id token,Time now,Time delay,std::string reason) {
    std::lock_guard lock(impl_->mutex);
    auto& q=*impl_; q.healthy();
    check_text(reason,detail::max_text,"reason");
    auto available=add_time(now,delay);
    q.retry_or_dead(q.checked_lease(id,token,now),available,std::move(reason));
}
std::size_t Queue::reap(Time now) {
    std::lock_guard lock(impl_->mutex);
    impl_->healthy(); return impl_->reap_locked(now);
}
std::optional<Job> Queue::get(Id id) const {
    std::lock_guard lock(impl_->mutex); impl_->healthy();
    auto it=impl_->jobs.find(id);
    if(it==impl_->jobs.end()) return std::nullopt;
    return it->second;
}
std::vector<Job> Queue::list() const {
    std::lock_guard lock(impl_->mutex); impl_->healthy();
    std::vector<Job> out; out.reserve(impl_->jobs.size());
    for(const auto& [id,j]:impl_->jobs) out.push_back(j);
    return out;
}
Recovery Queue::recovery() const {
    std::lock_guard lock(impl_->mutex); impl_->healthy(); return impl_->recovered;
}
}
