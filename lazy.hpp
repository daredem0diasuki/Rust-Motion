#pragma once
#include <bcrypt.h>
namespace deferred {
struct alignas(32) Tile { double x[32], y[32]; };
static_assert(sizeof(Tile)==512);
extern "C" void lazy_advance(Tile*,uint32_t*,size_t,double,double,double);
}
#include <unordered_set>
namespace deferred {
#include "reviewed.inc"
enum class Revision { Other, Nullscapes, Andromeda, ThinkingSpaceII };
inline Revision identify(const std::string& data) {
    if(data.empty() || data.size()>8*1024*1024) return Revision::Other;
    BCRYPT_ALG_HANDLE algorithm{};
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return Revision::Other;
    unsigned char digest[32]{};
    const auto status=BCryptHash(algorithm,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),ULONG(data.size()),digest,sizeof digest);
    BCryptCloseAlgorithmProvider(algorithm,0);
    static constexpr unsigned char andromedaDigest[]={99,143,157,176,171,57,242,229,10,114,249,128,17,144,206,71,78,196,167,193,9,215,186,93,200,17,207,155,170,31,183,177};
    if(status<0)return Revision::Other;
    // Thinking Space II, ID 119544028, version 5. This map uses a 2D grid.
    // Do not inherit any remote decoration ranges from Nullscapes.
    static constexpr unsigned char thinkingDigest[]={24,45,165,212,157,194,0,226,115,166,202,200,106,17,170,11,64,75,94,114,9,120,0,130,179,35,133,187,143,111,182,183};
    if(!memcmp(digest,thinkingDigest,sizeof digest))return Revision::ThinkingSpaceII;
    if(!memcmp(digest,andromedaDigest,sizeof digest))return Revision::Andromeda;
    if(!memcmp(digest,reviewedDigest,sizeof digest))return Revision::Nullscapes;
    return Revision::Other;
}
inline bool camera(const GJBaseGameLayer& g) {
    const auto& s=g.m_gameState;
    return !g.m_isPracticeMode && s.m_cameraPosition.y < 2600.f
        && g.m_topSectionIndex<35 && s.m_cameraZoom>=0.70f && std::abs(s.m_cameraAngle)<0.5f
        && g.m_cameraHeight<1900.f && g.m_cameraWidth<3500.f
        && g.m_sectionXFactor==0.01f && g.m_sectionYFactor==0.01f;
}
// Native animation and audio remain eager. A group may mix both kinds.
// The entire original visual pass, including off/on-screen activation, still runs.
inline bool animated(GameObject* o) {
    return o->m_hasAnimatedChild || o->m_usesAudioScale
        || o->getHasRotateAction() || o->getHasSyncedAnimation();
}
inline bool remote(GameObject* o,double f) {
    if(!plain(o->m_objectID)||o->m_hasGroupParent||o->m_tempOffsetXRelated||
        !o->m_groups||o->m_groupCount<=0||o->m_groupCount>10||o->m_linkVisibleIndex>0) return false;
    bool member=false;
    for(int i=0;i<o->m_groupCount;i++) {
        auto id=(*o->m_groups)[i];
        if(!membership(id))return false;
        member|=id==group;
    }
    double x=o->m_positionX,y=o->m_positionY;
    return member && x>=0. && x<100000. && y>4800. && y<100000.
        && int(x*f)==o->m_outerSectionIndex && int(y*f)==o->m_middleSectionIndex;
}
inline int cell(double x,double f) {return int(std::max(x,0.)*f);}
struct Batch {
    CCArray* owner=nullptr;
    std::vector<CCObject*> members;
    std::vector<Tile> tiles;
    std::vector<uint32_t> masks,eager,ordered;
    std::unordered_set<CCArray*> dependencies;
    double bottom=0;
    bool active=false, checked=false;
    size_t animatedCount=0, remoteCount=0;
    static uint32_t bit(size_t i) {return 1u<<(i%32);}
    bool pending(size_t i)const{return (eager[i/32]&bit(i))==0;}
    double x(size_t i)const{return tiles[i/32].x[i%32];}
    double y(size_t i)const{return tiles[i/32].y[i%32];}
    void store(size_t i,GameObject* o)const{
        o->m_positionX=x(i); o->m_positionY=y(i);
        o->m_isObjectPosDirty=o->m_isUnmodifiedPosDirty=true;
    }
    void publish(){
        if(!active)return;
        for(size_t i=0;i<members.size();i++)if(pending(i))
            store(i,static_cast<GameObject*>(members[i]));
        active=false;
    }
    void beforeMove(CCArray* a){
        if(!active)return;
        if(a==owner) {
            if(!a->data || a->data->num!=members.size() || !a->data->arr ||
               memcmp(a->data->arr,members.data(),members.size()*sizeof(CCObject*)))publish();
        } else if(dependencies.contains(a))publish();
    }
    void prepare(GJBaseGameLayer& g, CCArray* a, CCObject** arr, size_t n,
                 const unsigned char* flags) {
        checked=true;
        if(!camera(g) || n>65536 || n<4096) {
            log::info("Lazy guard rejected batch, camera y={} top={} zoom={} angle={} width={} height={}",
                g.m_gameState.m_cameraPosition.y,g.m_topSectionIndex,g.m_gameState.m_cameraZoom,
                g.m_gameState.m_cameraAngle,g.m_cameraWidth,g.m_cameraHeight);
            return;
        }
        size_t blocks=(n+31)/32;
        ordered.resize(n);tiles.resize(blocks);masks.resize(blocks);eager.resize(blocks,UINT32_MAX);
        members.assign(arr,arr+n);
        for(auto* vec:{&g.m_optimizedGroups,&g.m_groups})
            for(size_t i=0;i<vec->size();i++)
                if(membership(int(i)) && (*vec)[i] && (*vec)[i]!=a)
                    dependencies.insert((*vec)[i]);
        bottom=100000.;
        std::unordered_set<GameObject*> unique;
        unique.reserve(n);
        for(size_t i=0;i<n;i++){
            auto o=static_cast<GameObject*>(arr[i]);
            if(!unique.insert(o).second)return;
            if(animated(o)){++animatedCount;continue;}
            if(!flags[i] || !remote(o,g.m_sectionXFactor))continue;
            bottom=std::min(bottom,o->m_positionY);
            tiles[i/32].x[i%32]=o->m_positionX;
            tiles[i/32].y[i%32]=o->m_positionY;
            eager[i/32]&=~bit(i);++remoteCount;
        }
        log::info("Lazy batch {}/{}, animated {}. First object visibility link {}, group count {}, bottom {}",
            remoteCount,n,animatedCount,static_cast<GameObject*>(arr[0])->m_linkVisibleIndex,
            static_cast<GameObject*>(arr[0])->m_groupCount,bottom);
        if(remoteCount<n/3)return;
        owner=a; active=true;
    }
    template<class Frame>
    size_t apply(GJBaseGameLayer& g,CCArray* list,CCObject** a,size_t n,
                 const unsigned char* flags,double dx,double dy,Frame& frame) {
        if(!checked)prepare(g,list,a,n,flags);
        if(!active || list!=owner)return 0;
        if(!std::isfinite(dx)||!std::isfinite(dy)||!camera(g)||bottom+dy<4400.){
            publish(); return 0;
        }
        bottom+=dy;
        const double f=g.m_sectionXFactor;
        lazy_advance(tiles.data(),masks.data(),tiles.size(),dx,dy,f);
        ++frame.cpu;
        g.m_movedCount+=int(n);
        size_t calls=0, count=0;
        // Iterate all immediate writes and section crossings in original order.
        // The scene is never accessed by a GPU thread or a worker thread.
        for(size_t k=0;k<tiles.size();k++){
            auto bits=masks[k]|eager[k];
            if(k+1==tiles.size() && (n%32))bits&=(1u<<(n%32))-1;
            while(bits){
                auto i=k*32+std::countr_zero(bits);
                bits&=bits-1;
                ordered[count++]=uint32_t(i);
            }
        }
        for(size_t j=0;j<count;++j){
                if(j+16<count) {
                    const auto pref=reinterpret_cast<char const*>(a[ordered[j+16]]);
                    _mm_prefetch(pref+0x3b8,_MM_HINT_T0);
                    _mm_prefetch(pref+0x351,_MM_HINT_T0);
                    _mm_prefetch(pref+0x278,_MM_HINT_T0);
                    _mm_prefetch(pref+0x2c8,_MM_HINT_T0);
                }
                const size_t i=ordered[j], k=i/32;
                auto o=static_cast<GameObject*>(a[i]);
                if(pending(i)){
                    store(i,o);
                    g.updateObjectSection(o); ++calls;
                    if(!(x(i)<100000. && y(i)<100000.)
                       || cell(x(i),f)!=o->m_outerSectionIndex || cell(y(i),f)!=o->m_middleSectionIndex)
                        eager[k]|=bit(i);
                } else {
                    if(dx!=0. && !o->m_tempOffsetXRelated)o->m_positionX+=dx;
                    if(dy!=0.)o->m_positionY+=dy;
                    o->m_isObjectPosDirty=o->m_isUnmodifiedPosDirty=true;
                    double px=o->m_positionX,py=o->m_positionY;
                    if(!flags[i] || (o->m_outerSectionIndex>=0 &&
                       (!(px>=0 && px<100000. && py>=0 && py<100000.)
                        || int(px*f)!=o->m_outerSectionIndex || int(py*f)!=o->m_middleSectionIndex))) {
                        g.updateObjectSection(o); ++calls;
                    }
                }
        }
        frame.animated+=animatedCount;frame.lazy+=n-count;
        return 1+calls;
    }
};
} // namespace deferred
