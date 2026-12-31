#pragma once
#include <array>
// Work submitted to the pool must not call GD, Geode, Cocos, or GL.
// Keep access to shared queues, section membership and visibility order
// exclusively on the caller. Pressure and decisions are main-thread only.
namespace sched {
struct Pressure {
    uint64_t idle=0,total=0;
    double spare=100.;
    Clock::time_point next{};
    size_t capacity(size_t count,size_t physical,Clock::time_point now) {
        if(!count)return 0;
        if(now>=next){
            next=now+std::chrono::milliseconds(160);
            FILETIME i,k,u;
            if(GetSystemTimes(&i,&k,&u)){
                auto toInt=[](FILETIME f){return (uint64_t(f.dwHighDateTime)<<32)|f.dwLowDateTime;};
                uint64_t t=toInt(k)+toInt(u),z=toInt(i);
                if(total && t>total && z>=idle){
                    double free=std::min(1.,double(z-idle)/double(t-total))*physical;
                    spare=spare>physical ? free : .60*free+.40*spare;
                }
                total=t;idle=z;
            }
        }
        return spare<.40?0:spare<1.35?1:count;
    }
};
struct Feedback {
    struct Sample { double norm=0,scatter=0; size_t calls=0; };
    std::array<Sample,3> slot{};
    unsigned phase=0,fast=2,misses=0,hold=0;
    std::array<unsigned,3> selected{};
    size_t borrowed=0;
    double waitUs=0;
    size_t choose(size_t available,size_t n,bool burst) {
        size_t limit=n<3072 ? std::min<size_t>(1,available):std::min<size_t>(2,available);
        if(hold){--hold;limit=std::min<size_t>(fast,limit);if(!hold)fast=2;}
        if(!limit)return 0;
        if(burst)return hold?std::min<size_t>(limit,fast):limit;
        ++phase;
        // Only compare modes on ordinary frames. Reserve the first heavy
        // call for useful work instead of a compulsory serial training run.
        if(!hold && (phase<=9 || phase%64==0))return (phase<=9?9-phase:phase/64)%(limit+1);
        size_t best=std::min<size_t>(limit,fast);
        auto score=[&](size_t id){
            const auto& s=slot[id];
            return s.calls ? s.norm+.4*s.scatter : 1e20;
        };
        for(size_t k=0;k<=limit;++k)if(score(k)<score(best)*.93)best=k;
        if(!hold && limit==2)fast=unsigned(best);
        return best;
    }
    void record(size_t used,size_t n,double elapsed,size_t helped,double wait,bool burst) {
        ++selected[used];borrowed+=helped;waitUs+=wait;
        if(used){
            const bool missed=helped<n/12 || (wait>100. && wait>.35*elapsed);
            misses=missed?misses+1:0;
            if(misses>=2 || (wait>600 && wait>.5*elapsed)){
                fast=unsigned(used-1); hold=16;misses=0;
            }
        }
        if(burst)return;
        auto& s=slot[used];
        double x=elapsed/double(n);
        if(s.calls>=3)x=std::clamp(x,.35*s.norm,2.5*s.norm);
        double delta=x-s.norm, weight=1./std::min<size_t>(10,++s.calls);
        s.norm+=delta*weight;
        if(s.calls>1)s.scatter+=(std::abs(delta)-s.scatter)*weight;
    }
};
// Validation of a large ordered array is linear, with a probe cap and
// a serial fallback. No claim of uniqueness unless every key was inserted.
struct Distinct {
    std::vector<uintptr_t> table;
    void reserve(){table.reserve(65536);}
    template<class T> bool check(T* const* members,size_t n) {
        if(!members || !n || n>131072)return false;
        const size_t cap=std::bit_ceil(n*2);
        table.assign(cap,0);
        const int shift=64-std::countr_zero(cap);
        for(size_t i=0;i<n;++i){
            auto key=reinterpret_cast<uintptr_t>(members[i]);
            if(!key)return false;
            size_t at=((key>>4)*11400714819323198485ull)>>shift;
            unsigned tries=0;
            while(table[at]){
                if(table[at]==key || ++tries>96)return false;
                at=(at+1)&(cap-1);
            }
            table[at]=key;
        }
        return true;
    }
};
}
