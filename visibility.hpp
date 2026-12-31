#pragma once
namespace warm {
static_assert(offsetof(GJBaseGameLayer,m_activeObjects)==0x3380);
static_assert(offsetof(GJBaseGameLayer,m_activeObjectsCount)==0x3398);
static_assert(offsetof(GJBaseGameLayer,m_sections)==0x3698);
static_assert(offsetof(GJBaseGameLayer,m_sectionSizes)==0x3740);
static_assert(offsetof(GJBaseGameLayer,m_leftSectionIndex)==0x316c);

// Follow the engine's current section order, never the unused capacity
// remaining in an object vector after removals.
template<int Mode>
inline void hint(GameObject* p) {
    if (!p) return;
    const auto b=reinterpret_cast<char const*>(p);
    if constexpr (Mode==0) {
        _mm_prefetch(b+0x3ee,_MM_HINT_T0);
        _mm_prefetch(b+0x28e,_MM_HINT_T0);
        _mm_prefetch(b+0x305,_MM_HINT_T0);
        _mm_prefetch(b,_MM_HINT_T0);
    }
    if constexpr (Mode==1) {
        _mm_prefetch(b+0x530,_MM_HINT_T0);
        _mm_prefetch(b+0x3b8,_MM_HINT_T0);
        _mm_prefetch(b+0x298,_MM_HINT_T0);
        _mm_prefetch(b+0x3ee,_MM_HINT_T0);
    }

}
template<bool lean=false> inline size_t oldGrid(GJBaseGameLayer& g) {
    int x0=g.m_leftSectionIndex,x1=g.m_rightSectionIndex;
    int y0=g.m_bottomSectionIndex,y1=g.m_topSectionIndex;
    if (x0<0 || y0<0 || x1<x0 || y1<y0 || x1-x0>128 || y1-y0>128) return 0;
    size_t n=0;
    auto xs=std::min(g.m_sections.size(),g.m_sectionSizes.size());
    for (size_t x=x0;x<=size_t(x1) && x<xs;++x) {
        auto col=g.m_sections[x];
        auto sizes=g.m_sectionSizes[x];
        if (!col || !sizes) continue;
        auto ys=std::min(col->size(),sizes->size());
        for (size_t y=y0;y<=size_t(y1) && y<ys;++y) {
            auto cell=(*col)[y];
            int count=(*sizes)[y];
            if (!cell || count<1 || size_t(count)>cell->size()) continue;
            auto objects=cell->data();
            for(int i=0;i<count;++i){
                if constexpr(lean){
                    if(auto* obj=objects[i]){
                        auto c=reinterpret_cast<const char*>(obj);
                        _mm_prefetch(c+0x3ee,_MM_HINT_T0);
                        _mm_prefetch(c+0x28e,_MM_HINT_T0);
                        _mm_prefetch(c+0x305,_MM_HINT_T0);
                    }
                } else hint<0>(objects[i]);
            }
            n+=count;
        }
    }
    return n;
}
template<int Mode>
inline void active(GJBaseGameLayer& g) {
    int n=g.m_activeObjectsCount;
    if (n<=0 || size_t(n)>g.m_activeObjects.size()) return;
    auto objects=g.m_activeObjects.data();
    for (int i=0;i<n;++i) hint<Mode>(objects[i]);
}
}


namespace warm {
// Compare the two stages together, including the cost of touching pointer lists.
// Classify by last visible count and ignore individual scheduling outliers.
struct Budget {
    struct Time {
        double avg=0,spread=0;
        unsigned n=0;
        void push(double x){
            if(n>=4)x=std::clamp(x,.5*avg,2.*avg);
            ++n;
            double step=1./std::min(12u,n), delta=x-avg;
            avg+=delta*step;
            if(n>1)spread+=(std::abs(delta)-spread)*step;
        }
    };
    struct Bucket {
        Time times[4]{};
        unsigned calls=0, best=0;
        unsigned next() {
            ++calls;
            // Interleave the original path and three cache plans in both orders.
            if(calls<=24 || calls%32==0){
                auto n=calls<=24?calls-1:calls/32;
                return (n&4)?3-(n&3):(n&3);
            }
            auto score=[&](unsigned i){return times[i].avg+.15*times[i].spread;};
            for(unsigned i=0;i<4;++i)if(times[i].n && score(i)<score(best)*.975)best=i;
            return best;
        }
    } populations[4]{};
    unsigned policy=0;
    Bucket* active=nullptr;
    unsigned choose(int n){
        active=nullptr;
        if(n<384 || n>30000)return policy=0;
        active=&populations[(n>=1250)+(n>=2400)+(n>=4000)];
        return policy=active->next();
    }
    void finish(int n,double us) {
        if(active && n>=384)active->times[policy].push(us/n);
        active=nullptr;
    }
};
// Load the beginning of a long scan last so that it stays in the core's L2.
// Never index stale elements beyond the game's exact active count.
inline void front(GJBaseGameLayer& g) {
    int n=g.m_activeObjectsCount;
    if(n<=0 || size_t(n)>g.m_activeObjects.size())return;
    auto ptr=g.m_activeObjects.data();
    for(int i=std::min(n,1536);i-->0;)hint<1>(ptr[i]);
}
}

namespace warm {
static_assert(offsetof(GameObject,m_mainColorKeyIndex)==0x530);
static_assert(offsetof(GameObject,m_baseColor)==0x450);
static_assert(offsetof(GameObject,m_opacityGroups)==0x4b0);
static_assert(offsetof(GameObject,m_colorSprite)==0x380);
static_assert(offsetof(GameObject,m_colorGroups)==0x4a0);

// Two independent selectors. Measurements include the price of issuing the
// prefetches. Revisit a challenger both before and after the incumbent to
// avoid keeping a policy that happened to coincide with a short quiet phase.
template<unsigned Plans>
struct Picker {
    unsigned calls=0, best=Plans==3?2u:3u, challenger=0;
    double incumbent=0,other=0;
    unsigned win[Plans]{};
    unsigned choose() {
        const auto k=calls++;
        if(Plans<2)return 0;
        const auto warmup=(Plans-1)*16u;
        const auto position=k<warmup?k%4:k%24;
        if(position==0){
            do { challenger=(challenger+1)%Plans; }while(challenger==best);
            incumbent=other=0;
        }
        return position==1 || position==2?challenger:best;
    }
    void record(double cost){
        unsigned k=calls-1;
        unsigned phase=k<(Plans-1)*16u?k%4:k%24;
        if(phase==0 || phase==3)incumbent+=cost;
        if(phase==1 || phase==2)other+=cost;
        if(phase!=3 || !(other>0 && incumbent>0))return;
        // A single deschedule cannot promote a strategy. Require repeated
        // evidence and compare within a narrow local window.
        if(other<.985*incumbent && other>.45*incumbent) {
            if(++win[challenger]>=2){
                best=challenger;
                for(auto& w:win)w=0;
            }
        }else if(win[challenger])--win[challenger];
    }
};
inline int sizeClass(int n){return (n>=1200)+(n>=2300)+(n>=3200)+(n>=4400);}
struct Stages {
    Picker<3> grids[5];
    Picker<5> bodies[5];
    unsigned grid=0,body=0;
    int before=0,after=0;
    double pre=0;
    bool live=false,seen=false;
    void start(int n){
        live=n>=384 && n<=30000;
        seen=false;
        grid=body=0;
        before=n;
        pre=0.;
        if(live)grid=grids[sizeClass(n)].choose();
    }
    size_t sections(GJBaseGameLayer& g){
        if(!live || seen)return 0;
        return grid==2?oldGrid<true>(g):grid==1?oldGrid(g):0;
    }
    void startBody(int n,double elapsed) {
        if(!live || seen)return;
        after=n;pre=elapsed;seen=true;
        if(n>=384 && n<=30000)body=bodies[sizeClass(n)].choose();
    }
    void finish(double total) {
        if(live && seen){
            grids[sizeClass(before)].record(pre/std::max(384,after));
            if(after>=384 && after<=30000)bodies[sizeClass(after)].record(std::max(0.,total-pre)/after);
        }
        live=false;
    }
};
inline void touch(const void* ptr){
    if(ptr)_mm_prefetch(reinterpret_cast<const char*>(ptr),_MM_HINT_T0);
}
// Warm the active array after GD finished rebuilding it. Never read indirect
// data in helper threads. Ahead loads fetch pointer fields. The second pass
// issues hints for their targets, without changing any visual state.
template<bool child>
inline void dependencies(GJBaseGameLayer& g){
    int n=g.m_activeObjectsCount;
    if(n<=0 || size_t(n)>g.m_activeObjects.size())return;
    auto ptr=g.m_activeObjects.data();
    auto ahead=[](GameObject* p){
        if(!p)return;
        auto c=reinterpret_cast<const char*>(p);
        _mm_prefetch(c+0x450,_MM_HINT_T0);
        _mm_prefetch(c+0x380,_MM_HINT_T0);
        _mm_prefetch(c+0x4b0,_MM_HINT_T0);
        _mm_prefetch(c+0x530,_MM_HINT_T0);
        _mm_prefetch(c+0x298,_MM_HINT_T0);
    };
    constexpr int gap=24;
    // Larger footprints do better keeping the first native accesses hot.
    auto item=[&](int j){return ptr[child?n-1-j:j];};
    for(int j=0;j<std::min(n,gap);++j)ahead(item(j));
    for(int j=0;j<n;++j){
        if(j+gap<n)ahead(item(j+gap));
        auto* o=item(j);
        if(!o)continue;
        touch(o->m_baseColor);
        if(o->m_colorSprite)touch(o->m_detailColor);
        if constexpr(child){
            touch(o);
            if(auto* sprite=o->m_colorSprite){
                auto c=reinterpret_cast<const char*>(sprite);
                _mm_prefetch(c+0x148,_MM_HINT_T0);
            }
            if(o->m_colorGroupCount>0)touch(o->m_colorGroups);
            if(o->m_opacityGroupCount>0)touch(o->m_opacityGroups);
        }
    }
}
inline void prepare(GJBaseGameLayer& g,unsigned policy){
    switch(policy){
        case 1:front(g);break;
        case 2:active<1>(g);break;
        case 3:dependencies<false>(g);break;
        case 4:dependencies<true>(g);break;
    }
}
}

