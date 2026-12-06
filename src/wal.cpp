#include "wal.hpp"
#include <array>
#include <limits>
namespace tl::detail {
namespace {
constexpr std::uint32_t magic=0x31474c54u; // "TLG1" little endian, format version 1
Bytes header(Id seq, std::span<const std::byte> body) {
    Bytes h;
    put32(h,magic); put32(h,static_cast<std::uint32_t>(body.size()));
    put64(h,seq); put32(h,crc32(body)); put32(h,crc32(h));
    return h;
}
}
Wal::Wal(const std::filesystem::path& path, Options options)
    : file_(path), options_(std::move(options)) {}
Id Wal::next_sequence() const {
    if(seq_==std::numeric_limits<Id>::max()) throw StorageError("WAL sequence exhausted");
    return seq_+1;
}
Recovery Wal::replay(const std::function<void(Id,const Job&)>& apply) {
    Recovery r{};
    auto size=file_.size();
    std::uint64_t pos=0;
    while(pos<size) {
        if(size-pos<header_size) break;
        std::array<std::byte,header_size> h{};
        file_.read_at(pos,h);
        std::size_t p=0;
        auto m=get32(h,p), len=get32(h,p);
        auto seq=get64(h,p);
        auto body_crc=get32(h,p), hdr_crc=get32(h,p);
        if(m!=magic || hdr_crc!=crc32(std::span(h).first(20)) ||
           !len || len>max_record || seq!=next_sequence())
            throw Corruption("invalid WAL header at byte "+std::to_string(pos));
        if(size-pos-header_size<len) break;
        Bytes body(len);
        file_.read_at(pos+header_size,body);
        if(crc32(body)!=body_crc)
            throw Corruption("WAL payload checksum mismatch at byte "+std::to_string(pos));
        auto j=decode(body);
        apply(seq,j);
        seq_=seq; ++r.records;
        pos+=header_size+len;
    }
    if(pos<size) {
        r.discarded_tail_bytes=size-pos;
        file_.truncate(pos);
    }
    // A complete record surviving a process crash may not have been synced.
    // Sync before exposing replayed state or accepting idempotent duplicates.
    file_.sync();
    return r;
}
void Wal::append(const Job& j) {
    auto body=encode(j);
    auto seq=next_sequence();
    auto h=header(seq,body);
    file_.append(h);
    if(options_.fault_hook) options_.fault_hook(FaultPoint::after_header);
    file_.append(body);
    if(options_.fault_hook) options_.fault_hook(FaultPoint::after_payload);
    file_.sync();
    if(options_.fault_hook) options_.fault_hook(FaultPoint::after_sync);
    seq_=seq;
}
}
