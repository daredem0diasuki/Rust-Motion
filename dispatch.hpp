#pragma once
extern "C" bool motion_begin(size_t,double,double,float,float,int*);
extern "C" size_t motion_span_tuned(Ptr const*,size_t,const unsigned char*,double,double,float,float,Ptr*,size_t);

constexpr size_t MinSplit = 1536;
struct Job {
    Ptr const* list;
    const unsigned char* flags;
    size_t size;
    double dx,dy;
    float fx,fy;
    Ptr* pending;
    uint32_t* counts;
    size_t chunk, ahead;
    unsigned csr = _mm_getcsr();
    alignas(64) std::atomic<size_t> next{0};
    size_t process() {
        size_t done=0;
        for (;;) {
            auto begin = next.fetch_add(chunk, std::memory_order_relaxed);
            if (begin >= size) return done;
            auto n = std::min(chunk, size-begin);
            counts[begin/chunk] = static_cast<uint32_t>(motion_span_tuned(list+begin,n,flags+begin,
                dx,dy,fx,fy,pending+begin,ahead));
            done += n;
        }
    }
};

// Only the game thread publishes or cancels work. A helper must claim the slot
// before reading any pointers. A late wakeup cannot access an expired Job.
class alignas(64) Helper {
    enum State : unsigned { Idle, Ready, Running, Stop };
    std::atomic<unsigned> state{Idle};
    void* task=nullptr;
    size_t (*process)(void*)=nullptr;
    unsigned csr=0;
    size_t done=0;
    std::thread thread;
    void loop() {
        for (;;) {
            unsigned s=state.load(std::memory_order_acquire);
            if (s==Idle) {
                for (int i=0; i<900 && state.load(std::memory_order_relaxed)==Idle; ++i)
                    _mm_pause();
                state.wait(Idle,std::memory_order_acquire);
                continue;
            }
            if (s==Stop) return;
            if (s!=Ready || !state.compare_exchange_strong(s,Running,std::memory_order_acquire))
                continue;
            _mm_setcsr(csr);
            done=process(task);
            state.store(Idle,std::memory_order_release);
            state.notify_one();
        }
    }
public:
    Helper() : thread([this]{ loop(); }) {}
    ~Helper() {
        // All dispatches complete synchronously before level teardown.
        state.store(Stop,std::memory_order_release);
        state.notify_one();
        thread.join();
    }
    template<class Task> void start(Task& work) {
        task=&work;csr=_mm_getcsr();
        process=[](void* data)->size_t{return static_cast<Task*>(data)->process();};
        state.store(Ready,std::memory_order_release);
        state.notify_one();
    }
    size_t collect() {
        unsigned s=Ready;
        if (state.compare_exchange_strong(s,Idle,std::memory_order_acq_rel)) return 0;
        for (int i=0; i<1800 && state.load(std::memory_order_relaxed)==Running; ++i)
            _mm_pause();
        state.wait(Running,std::memory_order_acquire);
        return done;
    }
};


// Count physical cores and use the smallest cache sharing domain. Windows
// keeps control over affinity, SMT, hybrid cores and background workloads.
struct Topology {
    size_t cores=0, l2=0,l3=0, chunk=256, limit=0;
    void inspect() {
        DWORD bytes=0;
        GetLogicalProcessorInformation(nullptr,&bytes);
        if(!bytes) return;
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> records(bytes/sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
        if(!GetLogicalProcessorInformation(records.data(),&bytes))return;
        DWORD_PTR available=0,system=0;
        if(!GetProcessAffinityMask(GetCurrentProcess(),&available,&system))return;
        for(auto const& info:records) {
            if(!(available & info.ProcessorMask)) continue;
            if(info.Relationship==RelationProcessorCore)++cores;
            if(info.Relationship!=RelationCache || info.Cache.Type==CacheInstruction)continue;
            auto size=size_t(info.Cache.Size);
            if(info.Cache.Level==2 && (!l2 || size<l2))l2=size;
            if(info.Cache.Level==3 && (!l3 || size<l3))l3=size;
        }
        limit=cores>=6?2:cores>=3?1:0;
        if(!l2) return;
        // Budget 1/8 L2 per tile and cap total tile footprint to 1/8 L3.
        // Four scattered 64-byte cache lines plus the ordered pointer arrays.
        size_t bytesPerTile=l2/8;
        if(l3)bytesPerTile=std::min(bytesPerTile,l3/(8*(1+limit)));
        chunk=std::clamp<size_t>((bytesPerTile/288/64)*64,128,512);
    }
};
struct Pool {
    Topology topo;
    size_t count=0;
    std::unique_ptr<Helper> helpers[2];
    bool initialized=false;
    void prepare() {
        if(initialized)return;
        initialized=true;
        topo.inspect();
        while(count<topo.limit) {
            try { helpers[count]=std::make_unique<Helper>(); ++count; }
            catch (std::system_error const&) {break;}
            catch (std::bad_alloc const&) {break;}
        }
    }
    template<class Task> size_t dispatch(Task& job,size_t n,double* wait=nullptr) {
        n=std::min(count,n);
        for(size_t i=0;i<n;++i)helpers[i]->start(job);
        job.process();
        auto barrier=wait?Clock::now():Clock::time_point{};
        size_t done=0;
        for(size_t i=0;i<n;++i)done+=helpers[i]->collect();
        if(wait)*wait=std::chrono::duration<double,std::micro>(Clock::now()-barrier).count();
        return done;
    }
};
struct Policy {
    size_t workers, ahead;
};
// Train per ordered group. The immediate main-thread path participates as
// the control and remains available even on large groups under CPU pressure.
constexpr Policy options[]={{0,12},{1,12},{1,24},{1,6},{2,12},{2,24},{2,6}};
struct Tune {
    struct Record { size_t calls=0,helped=0; double us=0,mean=0,dev=0; };
    Record record[7]{};
    size_t samples=0,selected=0;
    size_t choose(size_t available,size_t n) {
        size_t choices=available>=2 && n>=3072?7:available?4:1;
        if(samples<choices*4)return samples%choices;
        if(samples%96==0)return (samples/96)%choices;
        auto cost=[&](size_t i) {return record[i].mean+.25*record[i].dev;};
        size_t best=selected;
        for(size_t i=0;i<choices;++i)
            if(cost(i)<cost(best)*.965)best=i;
        return selected=best;
    }
    void observe(size_t id,double us,size_t helped) {
        auto& r=record[id];
        ++samples; ++r.calls; r.helped+=helped; r.us+=us;
        double weight=r.calls<8?1./r.calls:.0625;
        double gap=us-r.mean;
        r.mean+=weight*gap;
        if(r.calls>1)r.dev+=weight*(std::abs(gap)-r.dev);
    }
};

