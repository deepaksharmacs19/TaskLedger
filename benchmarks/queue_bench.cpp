#include "taskledger/queue.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
#include <atomic>
#include <charconv>
#include <iomanip>
namespace {
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point a,Clock::time_point b){
    return std::chrono::duration<double,std::milli>(b-a).count();
}
struct Temp {
    std::filesystem::path dir;
    Temp(){
        auto base=std::filesystem::temp_directory_path();
        std::random_device rng;
        for(int i=0;i<100;++i) {
            dir=base/("tl-bench-"+std::to_string(rng()));
            if(std::filesystem::create_directory(dir))return;
        }
        throw std::runtime_error("cannot make benchmark directory");
    }
    ~Temp(){std::error_code ec;std::filesystem::remove_all(dir,ec);}
};
void run(unsigned count,unsigned workers){
    Temp t;auto log=t.dir/"bench.wal";
    std::vector<double> latency;
    double enqueue_ms{},process_ms{},replay_ms{};
    std::mutex lock;std::exception_ptr failure;
    {
        tl::Queue q(log);
        auto start=Clock::now();
        for(unsigned i=0;i<count;++i)q.enqueue("benchmark payload","",0);
        enqueue_ms=ms(start,Clock::now());
        std::vector<std::thread> pool;start=Clock::now();
        for(unsigned w=0;w<workers;++w) pool.emplace_back([&,w]{
            try{
                while(true){
                    auto a=Clock::now();auto j=q.reserve("worker-"+std::to_string(w),0,100);
                    if(!j)break;
                    q.ack(j->id,j->token,1);
                    auto elapsed=ms(a,Clock::now());
                    std::lock_guard guard(lock);latency.push_back(elapsed);
                }
            }catch(...){std::lock_guard guard(lock);failure=std::current_exception();}
        });
        for(auto& th:pool)th.join();
        if(failure)std::rethrow_exception(failure);
        process_ms=ms(start,Clock::now());
        if(latency.size()!=count)throw std::runtime_error("lost jobs");
    }
    auto start=Clock::now();
    {
        tl::Queue q(log); replay_ms=ms(start,Clock::now());
        for(const auto& j:q.list())if(j.state!=tl::State::succeeded)throw std::runtime_error("invalid replay");
    }
    std::sort(latency.begin(),latency.end());
    auto p95=latency[(latency.size()-1)*95/100];
    std::cout<<workers<<","<<count<<","<<std::fixed<<std::setprecision(3)
             <<enqueue_ms<<","<<process_ms<<","<<count*1000.0/process_ms<<","
             <<p95<<","<<replay_ms<<","<<std::filesystem::file_size(log)<<"\n";
}
}
int main(int argc,char** argv){
    try{
        unsigned n=1000;
        if(argc>2)return 2;
        if(argc==2){
            std::string_view s=argv[1];
            auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),n);
            if(e!=std::errc{}||p!=s.data()+s.size()||n<1||n>100000)return 2;
        }
        std::cout<<"workers,jobs,enqueue_ms,process_ms,jobs_per_second,p95_claim_ack_ms,replay_ms,wal_bytes\n";
        for(unsigned w:{1u,2u,4u,8u})run(n,w);
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
