#include "codec.hpp"
#include <bit>
#include <limits>
namespace tl::detail {
std::uint32_t crc32(std::span<const std::byte> data) {
    std::uint32_t crc = 0xffffffffu;
    for (auto b : data) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i=0;i<8;++i)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
void put32(Bytes& b, std::uint32_t x) {
    for (unsigned i=0;i<4;++i) b.push_back(std::byte((x>>(8*i))&255u));
}
void put64(Bytes& b, std::uint64_t x) {
    for (unsigned i=0;i<8;++i) b.push_back(std::byte((x>>(8*i))&255u));
}
namespace {
void require(std::span<const std::byte> b, std::size_t pos, std::size_t n) {
    if (pos > b.size() || n > b.size()-pos) throw Corruption("truncated record body");
}
void string_put(Bytes& b, const std::string& s) {
    put32(b, static_cast<std::uint32_t>(s.size()));
    for (unsigned char c : s) b.push_back(std::byte(c));
}
std::string string_get(std::span<const std::byte> b, std::size_t& pos, std::size_t max) {
    auto n=get32(b,pos);
    if(n>max) throw Corruption("string length exceeds bound");
    require(b,pos,n);
    std::string s(reinterpret_cast<const char*>(b.data()+pos), n);
    pos+=n; return s;
}
}
std::uint32_t get32(std::span<const std::byte> b, std::size_t& pos) {
    require(b,pos,4); std::uint32_t x=0;
    for(unsigned i=0;i<4;++i) x|=std::to_integer<std::uint32_t>(b[pos++])<<(8*i);
    return x;
}
std::uint64_t get64(std::span<const std::byte> b, std::size_t& pos) {
    require(b,pos,8); std::uint64_t x=0;
    for(unsigned i=0;i<8;++i) x|=std::to_integer<std::uint64_t>(b[pos++])<<(8*i);
    return x;
}
void validate_job(const Job& j) {
    if(!j.id || j.payload.size()>max_payload || j.key.size()>max_text ||
       j.worker.size()>max_text || j.last_error.size()>max_text ||
       !j.max_attempts || j.max_attempts>1000 || j.attempts>j.max_attempts ||
       j.available_at<0 || j.lease_until<0)
        throw Corruption("invalid job fields");
    switch(j.state) {
    case State::ready:
        if(j.attempts>=j.max_attempts) throw Corruption("exhausted ready job");
        break;
    case State::leased:
        if(!j.attempts || !j.token || j.worker.empty() || !j.lease_until)
            throw Corruption("invalid lease");
        return;
    case State::succeeded:
        if(!j.attempts) throw Corruption("success without attempt");
        break;
    case State::dead:
        if(j.attempts!=j.max_attempts) throw Corruption("invalid dead job");
        break;
    default: throw Corruption("unknown job state");
    }
    if(j.token || j.lease_until || !j.worker.empty()) throw Corruption("stale lease fields");
}
Bytes encode(const Job& j) {
    validate_job(j);
    Bytes b;
    b.reserve(80+j.key.size()+j.payload.size()+j.worker.size()+j.last_error.size());
    put64(b,j.id); put32(b,static_cast<std::uint32_t>(j.state));
    put32(b,j.attempts); put32(b,j.max_attempts);
    put64(b,std::bit_cast<std::uint64_t>(j.available_at));
    put64(b,std::bit_cast<std::uint64_t>(j.lease_until)); put64(b,j.token);
    string_put(b,j.key); string_put(b,j.payload); string_put(b,j.worker); string_put(b,j.last_error);
    return b;
}
Job decode(std::span<const std::byte> b) {
    std::size_t p=0; Job j;
    j.id=get64(b,p);
    auto state=get32(b,p);
    if(state<1 || state>4) throw Corruption("unknown state");
    j.state=static_cast<State>(state);
    j.attempts=get32(b,p); j.max_attempts=get32(b,p);
    j.available_at=std::bit_cast<Time>(get64(b,p));
    j.lease_until=std::bit_cast<Time>(get64(b,p)); j.token=get64(b,p);
    j.key=string_get(b,p,max_text); j.payload=string_get(b,p,max_payload);
    j.worker=string_get(b,p,max_text); j.last_error=string_get(b,p,max_text);
    if(p!=b.size()) throw Corruption("extra record bytes");
    validate_job(j); return j;
}
}
