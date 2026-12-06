#include "taskledger/queue.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    std::string_view mode=argv[2];
    if(mode=="hold") {
        tl::Queue q(argv[1]);
        std::cout<<"ready"<<std::endl;
        std::string line;std::getline(std::cin,line);
        return 0;
    }
    tl::Options opts;
    opts.fault_hook=[mode](tl::FaultPoint p) {
        if((mode=="header" && p==tl::FaultPoint::after_header) ||
           (mode=="payload" && p==tl::FaultPoint::after_payload) ||
           (mode=="sync" && p==tl::FaultPoint::after_sync)) std::_Exit(77);
    };
    tl::Queue q(argv[1],opts);
    q.enqueue("crash payload","crash-key",0);
    return 4; // selected crash point should never return
}
