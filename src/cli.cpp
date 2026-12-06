#include "taskledger/queue.hpp"
#include <charconv>
#include <iostream>
#include <string_view>
#include <string>
#include <chrono>

namespace {
template<class T> T number(std::string_view s) {
    T value{};
    auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),value);
    if(e!=std::errc{} || p!=s.data()+s.size()) throw tl::Error("invalid numeric argument");
    return value;
}
tl::Time when(std::string_view s) {
    if(s=="now") return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return number<tl::Time>(s);
}
std::string quote(std::string_view s) {
    std::string out="\""; constexpr char hex[]="0123456789abcdef";
    for(unsigned char c:s) {
        if(c=='"' || c=='\\') { out+='\\'; out+=static_cast<char>(c); }
        else if(c<32) { out+="\\u00"; out+=hex[c>>4]; out+=hex[c&15]; }
        else out+=static_cast<char>(c);
    }
    return out+'"';
}
void print_job(const tl::Job& j) {
    std::cout<<"{\"id\":"<<j.id<<",\"state\":"<<quote(tl::state_name(j.state))
             <<",\"key\":"<<quote(j.key)<<",\"payload\":"<<quote(j.payload)
             <<",\"attempts\":"<<j.attempts<<",\"max_attempts\":"<<j.max_attempts
             <<",\"available_at\":"<<j.available_at<<",\"lease_until\":"<<j.lease_until
             <<",\"token\":"<<j.token<<",\"worker\":"<<quote(j.worker)
             <<",\"last_error\":"<<quote(j.last_error)<<"}";
}
void usage() {
    std::cerr<<"Usage: tl WAL COMMAND [arguments]\n"
        "  enqueue PAYLOAD KEY|- AVAILABLE_MS|now MAX_ATTEMPTS\n"
        "  reserve WORKER NOW_MS|now LEASE_MS\n"
        "  ack ID TOKEN NOW_MS|now\n"
        "  fail ID TOKEN NOW_MS|now RETRY_DELAY_MS REASON\n"
        "  reap NOW_MS|now\n"
        "  get ID\n  list\n  recovery\n";
}
}
int main(int argc,char** argv) {
    if(argc<3) {usage(); return 2;}
    try {
        std::string_view cmd=argv[2];
        // Validate command shape before opening or creating any file.
        if(!((cmd=="enqueue"&&argc==7)||(cmd=="reserve"&&argc==6)||
             (cmd=="ack"&&argc==6)||(cmd=="fail"&&argc==8)||
             (cmd=="reap"&&argc==4)||(cmd=="get"&&argc==4)||
             (cmd=="list"&&argc==3)||(cmd=="recovery"&&argc==3))) {
            usage(); return 2;
        }
        tl::Queue q(argv[1]);
        if(cmd=="enqueue") {
            std::string key=argv[4]; if(key=="-") key.clear();
            auto id=q.enqueue(argv[3],key,when(argv[5]),number<std::uint32_t>(argv[6]));
            std::cout<<"{\"id\":"<<id<<"}\n";
        } else if(cmd=="reserve") {
            auto j=q.reserve(argv[3],when(argv[4]),number<tl::Time>(argv[5]));
            if(j) print_job(*j); else std::cout<<"null";
            std::cout<<"\n";
        } else if(cmd=="ack") {
            q.ack(number<tl::Id>(argv[3]),number<tl::Id>(argv[4]),when(argv[5]));
            std::cout<<"{\"ok\":true}\n";
        } else if(cmd=="fail") {
            q.fail(number<tl::Id>(argv[3]),number<tl::Id>(argv[4]),when(argv[5]),
                   number<tl::Time>(argv[6]),argv[7]);
            std::cout<<"{\"ok\":true}\n";
        } else if(cmd=="reap") {
            std::cout<<"{\"reaped\":"<<q.reap(when(argv[3]))<<"}\n";
        } else if(cmd=="get") {
            auto j=q.get(number<tl::Id>(argv[3]));
            if(j) print_job(*j); else std::cout<<"null";
            std::cout<<"\n";
        } else if(cmd=="list") {
            auto jobs=q.list();
            std::cout<<"[";
            bool first=true;
            for(const auto& j:jobs) {if(!first) std::cout<<","; first=false; print_job(j);}
            std::cout<<"]\n";
        } else {
            auto r=q.recovery();
            std::cout<<"{\"records\":"<<r.records<<",\"discarded_tail_bytes\":"
                     <<r.discarded_tail_bytes<<"}\n";
        }
        return 0;
    } catch(const tl::Conflict& e) {
        std::cerr<<"conflict: "<<e.what()<<"\n"; return 3;
    } catch(const std::exception& e) {
        std::cerr<<"error: "<<e.what()<<"\n"; return 1;
    }
}
