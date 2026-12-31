#pragma once
#include <bit>
#include <map>
#include <unordered_map>
#include <Geode/binding/GJSpriteColor.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <Geode/binding/ColorActionSprite.hpp>
namespace {
struct EndPass {
    using Obj=GameObject;
    Pool* workers=nullptr;
    sched::Feedback* feedback=nullptr;
    sched::Pressure* pressure=nullptr;
    void attach(Pool* w,sched::Feedback& f,sched::Pressure& p){
        workers=w;feedback=&f;pressure=&p;
        if(w){
            originals.reserve(26000);current.reserve(26000);packed.reserve(26000);
            slots.reserve(capacity);
        }
    }
    struct Prediction {
        Obj* obj;
        std::array<unsigned char,sizeof(Obj)> bytes;
    };
    std::vector<Prediction> predicted;
    std::vector<Obj*> originals;
    std::ofstream check;
    int full=0;
    bool ready=false;
    int previous=-1;
    size_t hits=0,frames=0;
    std::array<size_t,24> stats{};
    // Test-only. Bytes in unused cache fields can differ on entry, before
    // any batch work runs. Compare actual transitions separately from the
    // full checksum of object IDs, coordinates, visibility and animation.
    struct State { ccColor3B rgb; short primary,secondary; };
    std::vector<State> before;
    std::ofstream changes;
    static State value(Obj* o){
        if(!o)return {};
        return {o->m_groupColor,o->m_colorType,o->m_childColorType};
    }
    void capture(GJBaseGameLayer& g){
        before.resize(g.m_activeObjectsCount);
        for(int i=0;i<g.m_activeObjectsCount;++i)before[i]=value(g.m_activeObjects[i]);
    }
    void compare(GJBaseGameLayer& g){
        if(before.empty())return;
        if(!changes.is_open())changes.open("group-writes.csv");
        if(before.size()!=size_t(g.m_activeObjectsCount)){changes<<"size mismatch"<<std::endl;before.clear();return;}
        uint64_t hash=17;
        auto mix=[&](uint64_t v){hash=(hash^v)*1099511628211ull;};
        int rgb=0,base=0,detail=0;
        for(size_t i=0;i<before.size();++i){
            auto& v=before[i];auto after=value(g.m_activeObjects[i]);
            if(memcmp(&v.rgb,&after.rgb,sizeof(ccColor3B))){
                ++rgb;mix(i*3);mix(after.rgb.r);mix(after.rgb.g);mix(after.rgb.b);
            }
            if(v.primary!=after.primary){++base;mix(i*3+1);mix(uint16_t(after.primary));}
            if(v.secondary!=after.secondary){++detail;mix(i*3+2);mix(uint16_t(after.secondary));}
        }
        changes<<g.m_gameState.m_currentProgress<<','<<rgb<<','<<base<<','<<detail<<','<<hash<<std::endl;
        before.clear();
    }
    void reset(){
        workers=nullptr;feedback=nullptr;pressure=nullptr;
        before.clear();
        if(changes.is_open())changes.close();
        hits=frames=0;planned=false;ready=false;previous=-1;full=0;
        originals.clear();predicted.clear();stats={};
        if(check.is_open())check.close();
    }
    void predict(Obj* o){
        predicted.emplace_back();
        auto& pred=predicted.back();
        pred.obj=o;
        auto b=pred.bytes.data();
        memcpy(b,o,sizeof(Obj));
        const float xy[2]={float(o->m_positionX),float(o->m_positionY)};
        memcpy(b+offsetof(Obj,m_obPosition),xy,sizeof xy);
        b[offsetof(Obj,m_bPositionDirty)]=1;
        b[offsetof(Obj,m_bDirty)]=1;
        b[offsetof(Obj,m_bRecursiveDirty)]=1;
        b[offsetof(Obj,m_shouldDeactivate)]=0;
    }
    static void move(Obj* o){
        o->m_obPosition.x=float(o->m_positionX);
        o->m_obPosition.y=float(o->m_positionY);
        o->m_bPositionDirty=true;
        o->m_bDirty=true;o->m_bRecursiveDirty=true;
        o->m_shouldDeactivate=false;
    }
    template<bool Audit> bool permitted(Obj* o){
#define TEST(num, cond) if(!(cond)){if constexpr(Audit)++stats[num]; return false;}
        TEST(0,o && o->m_bVisible && o->m_pobBatchNode && !o->m_bTransformDirty);
        TEST(1,!o->m_bHasChildren && !o->m_colorSprite && !o->m_glowSprite);
        TEST(2,o->m_isDecoration2 && int(o->m_objectType)==7 && int(o->m_classType)==0);
        TEST(3,o->m_isActivated && o->m_shouldDeactivate && !o->m_isInvisible && !o->m_isDisabled && !o->m_isGroupDisabled);
        TEST(4,o->m_isDontFade && o->m_isDontEnter && !o->m_hasParticles && !o->m_hasGroupParent && !o->m_hasAreaParent);
        TEST(5,o->m_activeMainColorID>=959 && o->m_activeMainColorID<=989);
        TEST(6,o->m_positionXOffset==0 && o->m_positionYOffset==0 && !o->m_isObjectPosDirty && !o->m_hasAnimatedChild && !o->m_usesAudioScale);
        TEST(7,o->m_groups && (o->m_groupCount==3 || o->m_groupCount==4));
        int mask=0;
        for(int k=0;k<o->m_groupCount;++k){
            int id=(*o->m_groups)[k];
            if(id==82)mask|=1;
            else if(id==914)mask|=2;
            else if(id==177)mask|=4;
            else {TEST(8,id==981 || id==982 || id==983 || id==984 || id==985 || id==986 || id==988);}
        }
        TEST(9,mask==7 && !o->getHasSyncedAnimation() && !o->getHasRotateAction());
#undef TEST
        return true;
    }
    // Only continuously active, already initialized leaves are eligible.
    // The table never owns objects. Pointers are compared against live entries
    // from GD and are never dereferenced after the object leaves this list.
    struct Slot { Obj* ptr; uint32_t seen; short color; short colorType; uint32_t key; uint32_t ticket=0; };
    static constexpr unsigned capacity=65536;
    std::vector<Slot> slots;
    bool planned=false;
    uint32_t serial=0;
    static unsigned address(Obj* o){
        return (uint32_t(uintptr_t(o)>>4)*2654435761u)>>16;
    }
    Slot& find(Obj* o){
        unsigned i=address(o);
        while(slots[i].ptr && slots[i].ptr!=o)i=(i+1)&(capacity-1);
        return slots[i];
    }
    struct Color {
        unsigned stamp=0;
        ColorActionSprite* source=nullptr;
        ccColor3B rgb{},copy{},pulse{};
        float opacity=0;
        bool same=false;
        bool stable(ColorActionSprite* s,unsigned tick){
            if(stamp==tick)return source==s && same;
            same=stamp+1==tick && s==source && (!s || (
                s->m_opacity==opacity && !memcmp(&s->m_color,&rgb,sizeof rgb) &&
                !memcmp(&s->m_copyColor,&copy,sizeof copy) && !memcmp(&s->m_pulseColor,&pulse,sizeof pulse)));
            stamp=tick;source=s;
            if(s){ rgb=s->m_color;copy=s->m_copyColor;pulse=s->m_pulseColor;opacity=s->m_opacity; }
            return same;
        }
    };
    std::array<Color,31> colors{};
    std::array<float,10> opacity{};
    bool unchanged(GJBaseGameLayer& g){
        if(!g.m_effectManager)return false;
        auto& actions=g.m_effectManager->m_opacityEffectMap;
        int groups[]={82,177,914,981,982,983,984,985,986,988};
        bool same=true;
        for(int i=0;i<10;++i){
            auto it=actions.find(groups[i]);
            auto alpha=it==actions.end() ? 1.f : it->second.m_currentValue;
            same &= opacity[i]==alpha;opacity[i]=alpha;
        }
        return same;
    }
    // GD can save a computed RGB value on the first occurrence of a
    // material in the active traversal. Always let GD visit both endpoints
    // of each material, even as the traversal order changes between grids.
    struct Ends {int first=-1,last=-1;};
    std::vector<Ends> spans;
    std::vector<Slot*> current;
    using Key=std::array<uint32_t,8>;
    static Key material(const Obj* o){
        Key k={unsigned(o->m_activeMainColorID),unsigned(o->m_mainColorKeyIndex),
               unsigned(o->m_baseUsesHSV),0,0,0,0,0};
        if(o->m_baseColor && o->m_baseUsesHSV){
            auto& hsv=o->m_baseColor->m_hsv;
            k[3]=std::bit_cast<uint32_t>(hsv.h);k[4]=std::bit_cast<uint32_t>(hsv.s);k[5]=std::bit_cast<uint32_t>(hsv.v);
            k[6]=unsigned(hsv.absoluteSaturation)+2u*unsigned(hsv.absoluteBrightness);
        }
        if(o->m_groupCount==4)for(int i=0;i<4;++i){
            int id=(*o->m_groups)[i];
            if(id!=82 && id!=177 && id!=914)k[7]=unsigned(id);
        }
        return k;
    }
    template<bool Audit> void prepare(GJBaseGameLayer& g){
        slots.assign(capacity,{});
        colors={};serial=1;
        struct Hash {
            size_t operator()(Key const& k) const noexcept {
                size_t h=14695981039346656037ull;
                for(unsigned v:k)h=(h^v)*1099511628211ull;
                return h;
            }
        };
        std::unordered_map<Key,uint32_t,Hash> keys;
        if(workers)keys.reserve(512);
        auto list=g.m_activeObjects.data();
        for(int i=0;i<g.m_activeObjectsCount;++i){
            Obj* o=list[i];
            if(workers && i+18<g.m_activeObjectsCount){
                const char* next=reinterpret_cast<char const*>(list[i+18]);
                if(next)for(int k:{0,0x111,0x178,0x290,0x311,0x3de,0x410,0x488,0x502})
                    _mm_prefetch(next+k,_MM_HINT_T0);
            }
            if(!permitted<Audit>(o))continue;
            auto index=keys.try_emplace(material(o),uint32_t(keys.size())).first->second;
            find(o)={o,1,short(o->m_activeMainColorID),o->m_colorType,index};
            colors[o->m_activeMainColorID-959].stable(o->m_mainActionSprite,serial);
        }
        spans.resize(keys.size());
        unchanged(g);
        planned=true;
    }
    template<bool Shared=false> bool qualifies(Obj* o,Slot& v){
        if(!v.ptr || v.seen+1!=serial)return false;
        if(!o->m_bVisible || !o->m_pobBatchNode || o->m_bHasChildren || o->m_bTransformDirty ||
            !o->m_isActivated || !o->m_shouldDeactivate || o->m_isInvisible || o->m_isDisabled ||
            o->m_isGroupDisabled || o->m_hasAnimatedChild || o->m_activeMainColorID!=v.color ||
            o->m_positionXOffset!=0 || o->m_positionYOffset!=0 || o->m_usesAudioScale)return false;
        v.seen=serial;
        auto& c=colors[v.color-959];
        bool same;
        if constexpr(Shared)same=c.source==o->m_mainActionSprite && c.stamp==serial && c.same;
        else same=c.stable(o->m_mainActionSprite,serial);
        if(o->m_colorType!=v.colorType){v.colorType=o->m_colorType;return false;}
        return same && !o->m_bDirty && !o->m_isObjectPosDirty &&
            (o->m_obPosition.x!=float(o->m_positionX) || o->m_obPosition.y!=float(o->m_positionY));
    }
    // The main thread snapshots shared channels and has already verified
    // distinct live object pointers. Workers own their slots, mask bytes
    // and the same plain decoration fields used by the serial fast path.
    std::vector<unsigned char> packed;
    struct Slice {
        EndPass* owner;
        Obj** list;
        int n;
        float cx,cy,w,h;
        alignas(64) std::atomic<int> next{0};
        size_t process(){
            size_t done=0;
            for(;;){
                int first=next.fetch_add(192,std::memory_order_relaxed);
                if(first>=n)return done;
                int stop=std::min(first+192,n);
                done+=stop-first;
                for(int i=first;i<stop;++i){
                    if(i+15<stop){
                        auto p=reinterpret_cast<char const*>(list[i+15]);
                        if(p){
                            _mm_prefetch(p+0x178,_MM_HINT_T0);_mm_prefetch(p+0x3de,_MM_HINT_T0);
                            _mm_prefetch(p+0x290,_MM_HINT_T0);_mm_prefetch(p+0x305,_MM_HINT_T0);
                        }
                    }
                    auto o=list[i];auto v=owner->current[i];
                    bool skip=false;
                    if(v && owner->qualifies<true>(o,*v)){
                        auto& ends=owner->spans[v->key];
                        float x=float(o->m_positionX)-cx,y=float(o->m_positionY)-cy;
                        skip=ends.first!=i && ends.last!=i && x>=0 && x<=w && y>=0 && y<=h;
                        if(skip)move(o);
                    }
                    owner->packed[i]=skip;
                }
            }
        }
    };
    bool split(GJBaseGameLayer& g,int n){
        if(!workers || !workers->count || !feedback || !pressure)return false;
        auto list=g.m_activeObjects.data();
        auto t=Clock::now();
        const auto camera=g.m_gameState.m_cameraPosition;
        auto cap=pressure->capacity(workers->count,workers->topo.cores,t);
        auto use=feedback->choose(cap,n,serial<5);
        packed.resize(n);
        Slice work{this,list,n,camera.x,camera.y,g.m_cameraWidth,g.m_cameraHeight};
        double wait=0;
        auto helped=workers->dispatch(work,use,&wait);
        int dest=0;
        for(int i=0;i<n;++i)if(!packed[i])list[dest++]=list[i];
        feedback->record(use,n,std::chrono::duration<double,std::micro>(Clock::now()-t).count(),helped,wait,false);
        full=n;g.m_activeObjectsCount=dest;
        hits+=n-dest;++frames;
        return true;
    }
    template<bool Audit> void work(GJBaseGameLayer& g,bool apply){
        // Outside the camera GD can populate a separate group-color cache,
        // including the case where the sprite still overlaps a visible edge.
        // Never coalesce that path. The original code handles these entries.
        const auto camera=g.m_gameState.m_cameraPosition;
        const float w=g.m_cameraWidth,h=g.m_cameraHeight;
        auto n=g.m_activeObjectsCount;
        auto list=g.m_activeObjects.data();
        if(apply)originals.assign(list,list+n);
        bool staged=apply && workers && workers->count && feedback && pressure;
        current.resize(n);
        std::fill(spans.begin(),spans.end(),Ends{});
        for(int i=0;i<n;++i){
            auto* obj=list[i];
            if(i+20<n)_mm_prefetch((char*)&slots[address(list[i+20])],_MM_HINT_T0);
            auto* slot=obj?&find(obj):nullptr;
            current[i]=slot;
            if(slot && slot->ptr){
                auto& span=spans[slot->key];
                if(span.first<0)span.first=i;
                span.last=i;
                // Validate unique live leaves and sample shared channels in
                // the same ordered walk. No GD calls from pool workers.
                if(staged && slot->seen+1==serial){
                    if(slot->ticket==serial){staged=false;continue;}
                    slot->ticket=serial;
                    auto& c=colors[slot->color-959];
                    if(c.stamp!=serial)c.stable(obj->m_mainActionSprite,serial);
                }
            }
        }
        if(staged && split(g,n))return;
        int dest=0;
        for(int i=0;i<n;++i){
            if(i+20<n){
                auto p=reinterpret_cast<char const*>(list[i+20]);
                if(p){
                    _mm_prefetch(p+0x178,_MM_HINT_T0);_mm_prefetch(p+0x3de,_MM_HINT_T0);
                    _mm_prefetch(p+0x290,_MM_HINT_T0);_mm_prefetch(p+0x305,_MM_HINT_T0);
                    _mm_prefetch((char*)&slots[address(list[i+20])],_MM_HINT_T0);
                }
            }
            Obj* o=list[i];
            Slot* slot=current[i];
            if(!slot || !qualifies(o,*slot) || spans[slot->key].first==i || spans[slot->key].last==i){
                if(apply)list[dest]=o;
                ++dest;continue;
            }
            auto x=float(o->m_positionX)-camera.x,y=float(o->m_positionY)-camera.y;
            if(!(x>=0.f && x<=w && y>=0.f && y<=h)){
                if(apply)list[dest]=o;
                ++dest;continue;
            }
            if(apply)move(o);
            else if constexpr(Audit)predict(o);
        }
        if(apply){full=n;g.m_activeObjectsCount=dest;}
        hits+=n-dest;++frames;
    }
    void start(GJBaseGameLayer& g,bool apply,bool audit){
        int n=g.m_activeObjectsCount,stamp=g.m_gameState.m_currentProgress;
        if(n<12000 || n>26000 || size_t(n)>g.m_activeObjects.size() || stamp<32442 || static_cast<PlayLayer&>(g).m_isPaused){ready=false;return;}
        if(audit)capture(g);
        bool stable=ready && previous<=stamp && stamp-previous<=96;
        ready=true;previous=stamp;
        if(!stable){planned=false;return;}
        if(!planned){
            if(audit)prepare<true>(g);else prepare<false>(g);
            return;
        }
        if(!unchanged(g) || ++serial>65535){planned=false;return;}
        if(audit)work<true>(g,apply);
        else if(apply)work<false>(g,true);
    }
    void finish(PlayLayer& g,bool audit){
        if(full){
            if(g.m_activeObjects.size()>=size_t(full)){
                memcpy(g.m_activeObjects.data(),originals.data(),full*sizeof(Obj*));
                g.m_activeObjectsCount=full;
            }
            full=0;
        }
        if(!audit)return;
        compare(g);
        if(!frames)return;
        if(!check.is_open())check.open("ending.txt");
        int diffs=0;
        std::array<int,sizeof(Obj)> counts{};
        for(auto& p:predicted){
            if(memcmp(p.obj,p.bytes.data(),p.bytes.size())==0)continue;
            auto b=(unsigned char const*)p.obj;
            for(size_t i=0;i<p.bytes.size();++i)if(b[i]!=p.bytes[i])counts[i]++;
            if(diffs<2)check<<p.obj->m_objectID<<" ";
            ++diffs;
        }
        check<<g.m_gameState.m_currentProgress<<" frames "<<frames<<" hits "<<hits<<" checked "<<predicted.size()<<" different "<<diffs<<" ";
        for(size_t i=0;i<counts.size();++i)if(counts[i])check<<std::hex<<i<<std::dec<<":"<<counts[i]<<" ";
        check<<"stats ";for(size_t i=0;i<10;++i)check<<stats[i]<<" ";check<<std::endl;
        predicted.clear();
    }
} lastPass;
}
