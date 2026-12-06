#include "taskledger/queue.hpp"
#include "codec.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>

namespace {
using namespace tl;
void check(bool ok,const char* expression,int line) {
    if(!ok) throw std::runtime_error("line "+std::to_string(line)+": "+expression);
}
#define CHECK(x) check(bool(x), #x, __LINE__)
template<class E,class F> void throws(F f) {
    try {f();} catch(const E&) {return;}
    throw std::runtime_error("expected exception");
}
struct Temp {
    std::filesystem::path dir;
    Temp() {
        auto base=std::filesystem::temp_directory_path();
        std::random_device rng;
        for(int i=0;i<100;++i) {
            dir=base/("tl-test-"+std::to_string(rng()));
            if(std::filesystem::create_directory(dir)) return;
        }
        throw std::runtime_error("cannot create temporary dir");
    }
    ~Temp(){std::error_code ec;std::filesystem::remove_all(dir,ec);}
    auto log() const {return dir/"queue.wal";}
};
void lifecycle() {
    Temp t; Queue q(t.log());
    auto id=q.enqueue("payload","unique",100,2);
    CHECK(q.enqueue("payload","unique",999,2)==id);
    throws<Conflict>([&]{q.enqueue("different","unique",100,2);});
    CHECK(!q.reserve("worker",99,10));
    auto j=q.reserve("worker",100,10).value();
    CHECK(j.id==id && j.attempts==1 && j.lease_until==110);
    CHECK(!q.reserve("other",100,10));
    throws<Conflict>([&]{q.ack(id,j.token+1,101);});
    q.fail(id,j.token,101,5,"network timeout");
    CHECK(!q.reserve("worker",105,10));
    auto j2=q.reserve("other",106,10).value();
    CHECK(j2.token!=j.token && j2.attempts==2);
    throws<Conflict>([&]{q.ack(id,j.token,107);});
    q.ack(id,j2.token,107);
    CHECK(q.get(id)->state==State::succeeded);
    throws<Conflict>([&]{q.ack(id,j2.token,108);});
    CHECK(!q.reserve("worker",1000,10));
}
void expiration_dead_letter() {
    Temp t; Queue q(t.log());
    auto id=q.enqueue("x","",0,2);
    auto a=q.reserve("A",0,5).value();
    throws<Conflict>([&]{q.ack(id,a.token,5);});
    auto b=q.reserve("B",5,5).value();
    CHECK(b.id==id && b.attempts==2 && b.token!=a.token);
    CHECK(q.reap(10)==1);
    auto j=q.get(id).value();
    CHECK(j.state==State::dead && j.last_error=="lease expired" && j.token==0);
    CHECK(q.reap(20)==0 && !q.reserve("C",20,1));
}
void ordering() {
    Temp t; Queue q(t.log());
    auto a=q.enqueue("a","",20);
    auto b=q.enqueue("b","",10);
    auto c=q.enqueue("c","",10);
    CHECK(q.reserve("w",20,10)->id==b);
    CHECK(q.reserve("w",20,10)->id==c);
    CHECK(q.reserve("w",20,10)->id==a);
}
void replay() {
    Temp t; std::vector<Job> expected;
    Id id;
    {
        Queue q(t.log()); id=q.enqueue("persist","key",0);
        auto j=q.reserve("worker",0,20).value();
        q.fail(id,j.token,1,20,"reason");
        q.enqueue(std::string("a\0b",3),"binary",0);
        expected=q.list();
    }
    {
        Queue q(t.log());
        CHECK(q.list()==expected);
        CHECK(q.recovery().records==4);
        CHECK(q.enqueue("persist","key",5)==id);
        CHECK(q.reserve("worker",21,20)->payload==std::string("a\0b",3));
    }
}
void validation() {
    Temp t; Queue q(t.log());
    throws<Error>([&]{q.enqueue("x","",-1);});
    throws<Error>([&]{q.enqueue("x","",0,0);});
    throws<Error>([&]{q.enqueue("x","",0,1001);});
    throws<Error>([&]{q.enqueue(std::string(1024*1024+1,'x'),"",0);});
    throws<Error>([&]{q.reserve("",0,1);});
    throws<Error>([&]{q.reserve("w",0,0);});
    throws<Error>([&]{q.reserve("w",std::numeric_limits<Time>::max(),1);});
    throws<Error>([&]{q.reap(-1);});
    CHECK(q.list().empty());
}
void codec_contract() {
    std::string sample="123456789";
    CHECK(detail::crc32(std::as_bytes(std::span(sample)))==0xcbf43926u);
    Job j; j.id=5;j.payload=std::string("a\0b",3);j.max_attempts=3;j.key="k";
    auto b=detail::encode(j);
    CHECK(detail::decode(b)==j);
    auto short_body=b;short_body.pop_back();
    throws<Corruption>([&]{detail::decode(short_body);});
    b.push_back(std::byte{0});
    throws<Corruption>([&]{detail::decode(b);});
}
void torn_header() {
    Temp t;
    {Queue q(t.log());q.enqueue("x","k",0);}
    auto size=std::filesystem::file_size(t.log());
    {std::ofstream f(t.log(),std::ios::binary|std::ios::app);f<<"torn";}
    {Queue q(t.log());CHECK(q.list().size()==1);CHECK(q.recovery().discarded_tail_bytes==4);}
    CHECK(std::filesystem::file_size(t.log())==size);
}
void corruption_fails_closed() {
    Temp t;
    {Queue q(t.log());q.enqueue("first","",0);q.enqueue("second","",0);}
    auto size=std::filesystem::file_size(t.log());
    {
        std::fstream f(t.log(),std::ios::binary|std::ios::in|std::ios::out);
        f.seekg(30);char c{};f.get(c);f.seekp(30);f.put(static_cast<char>(c^1));
    }
    throws<Corruption>([&]{Queue q(t.log());});
    CHECK(std::filesystem::file_size(t.log())==size);
}
void poison_and_reopen() {
    Temp t;
    {
        Options opt;opt.fault_hook=[](FaultPoint p){
            if(p==FaultPoint::after_sync) throw StorageError("simulated publication interruption");
        };
        Queue q(t.log(),opt);
        throws<StorageError>([&]{q.enqueue("x","k",0);});
        throws<StorageError>([&]{q.list();});
        throws<StorageError>([&]{q.enqueue("x","k",0);});
    }
    {Queue q(t.log());CHECK(q.list().size()==1);CHECK(q.enqueue("x","k",0)==1);}
}
void concurrent_workers() {
    Temp t; Queue q(t.log());
    constexpr int n=100;
    std::mutex m;std::set<Id> seen;std::exception_ptr failure;
    std::vector<std::thread> threads;
    // Duplicate submissions race for identical keys.
    for(int k=0;k<4;++k) threads.emplace_back([&]{
        try {for(int i=0;i<n;++i) q.enqueue("data","key-"+std::to_string(i),0);}
        catch(...) {std::lock_guard lock(m);failure=std::current_exception();}
    });
    for(auto& th:threads) th.join();
    if(failure) std::rethrow_exception(failure);
    CHECK(q.list().size()==n);threads.clear();
    for(int k=0;k<8;++k) threads.emplace_back([&,k]{
        try {
            while(auto j=q.reserve("worker-"+std::to_string(k),0,100)) {
                {std::lock_guard lock(m);CHECK(seen.insert(j->id).second);}
                q.ack(j->id,j->token,1);
            }
        } catch(...) {std::lock_guard lock(m);failure=std::current_exception();}
    });
    for(auto& th:threads) th.join();
    if(failure) std::rethrow_exception(failure);
    CHECK(seen.size()==n);
    for(const auto& j:q.list()) CHECK(j.state==State::succeeded && j.attempts==1);
}
// Independent oracle: full scans rather than engine indexes, independent
// sequence and transition tracking, deterministic pseudorandom actions.
void model_based() {
    Temp t;auto q=std::make_unique<Queue>(t.log());
    std::map<Id,Job> model;
    std::mt19937 rng(0x5eed);Id seq=0;Time now=0;
    auto clear=[](Job& j){j.token=0;j.worker.clear();j.lease_until=0;};
    auto expire=[&] {
        std::vector<std::pair<Time,Id>> due;
        for(auto& [id,j]:model)
            if(j.state==State::leased && j.lease_until<=now) due.emplace_back(j.lease_until,id);
        std::sort(due.begin(),due.end());
        for(auto [deadline,id]:due) {
            auto& j=model.at(id);++seq;
            j.state=j.attempts==j.max_attempts?State::dead:State::ready;
            j.available_at=now;j.last_error="lease expired";clear(j);
        }
        return due.size();
    };
    for(int step=0;step<600;++step) {
        now+=rng()%4;
        unsigned action=rng()%5;
        if(action==0 || model.empty()) {
            Job j;j.id=++seq;j.payload="job-"+std::to_string(step);
            j.max_attempts=1+rng()%4;j.available_at=now+rng()%8;
            CHECK(q->enqueue(j.payload,"",j.available_at,j.max_attempts)==j.id);
            model.emplace(j.id,j);
        } else if(action==1) {
            expire(); Job* candidate=nullptr;
            for(auto& [id,j]:model) if(j.state==State::ready && j.available_at<=now &&
                (!candidate || std::pair(j.available_at,id)<std::pair(candidate->available_at,candidate->id)))
                candidate=&j;
            auto actual=q->reserve("model",now,7);
            if(candidate) {
                candidate->state=State::leased;candidate->attempts++;
                candidate->token=++seq;candidate->worker="model";candidate->lease_until=now+7;
                CHECK(actual && *actual==*candidate);
            } else CHECK(!actual);
        } else if(action==2) {
            CHECK(q->reap(now)==expire());
        } else {
            auto it=model.begin();std::advance(it,rng()%model.size());
            Job& j=it->second;
            bool valid=j.state==State::leased && j.lease_until>now;
            if(!valid) {
                throws<Conflict>([&]{q->ack(j.id,j.token,now);});
            } else if(action==3) {
                q->ack(j.id,j.token,now);++seq;
                j.state=State::succeeded;clear(j);
            } else {
                q->fail(j.id,j.token,now,3,"retry");++seq;
                j.state=j.attempts==j.max_attempts?State::dead:State::ready;
                j.available_at=now+3;j.last_error="retry";clear(j);
            }
        }
        if(step%37==0) {q.reset();q=std::make_unique<Queue>(t.log());CHECK(q->recovery().records==seq);}
        std::vector<Job> expected;
        for(auto& [id,j]:model) expected.push_back(j);
        CHECK(q->list()==expected);
    }
}
void exclusive_owner() {
    Temp t; Queue q(t.log());
    throws<StorageError>([&]{Queue second(t.log());});
}
}
int main(){
    const std::pair<const char*,void(*)()> tests[]={
        {"lifecycle",lifecycle},{"expiration_dead_letter",expiration_dead_letter},
        {"ordering",ordering},{"replay",replay},{"validation",validation},
        {"codec_contract",codec_contract},{"torn_header",torn_header},
        {"corruption_fails_closed",corruption_fails_closed},{"poison_and_reopen",poison_and_reopen},
        {"concurrent_workers",concurrent_workers},{"model_based_600_actions",model_based},
        {"exclusive_owner",exclusive_owner}
    };
    int failures=0;
    for(auto [name,test]:tests) {
        try{test();std::cout<<"PASS "<<name<<"\n";}
        catch(const std::exception& e){++failures;std::cerr<<"FAIL "<<name<<": "<<e.what()<<"\n";}
    }
    std::cout<<std::size(tests)-static_cast<std::size_t>(failures)<<"/"<<std::size(tests)<<" test cases passed\n";
    return failures?1:0;
}
