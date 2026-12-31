#pragma once
#include "gpu.hpp"
#include <Geode/binding/GameToolbox.hpp>
namespace rm {
using Clock=std::chrono::steady_clock;
inline double ms(Clock::time_point t){
    return std::chrono::duration<double,std::milli>(Clock::now()-t).count();
}
// Pointer lookup without a GameObject cache miss for each cell member.
struct Membership {
    std::vector<GameObject*> table;
    size_t mask=0;
    void reserve(size_t n){
        table.assign(std::bit_ceil(2*n+1),nullptr);mask=table.size()-1;
    }
    size_t slot(GameObject* o) const{
        auto h=((uintptr_t(o)>>4)*0x9e3779b97f4a7c15ull)>>32;
        size_t i=h&mask;
        while(table[i]&&table[i]!=o)i=(i+1)&mask;
        return i;
    }
    bool has(GameObject* o) const{return o && table[slot(o)]==o;}
    void add(GameObject* o){table[slot(o)]=o;}
};
using Cell=std::vector<GameObject*>;
struct Filter {
    Cell source,others;
    void refresh(Cell* cell,int n,Membership const& gpu){
        if(source.size()==size_t(n)&&!memcmp(source.data(),cell->data(),n*sizeof(GameObject*)))return;
        source.assign(cell->begin(),cell->begin()+n);
        others.clear();
        for(auto* o:source)if(!gpu.has(o))others.push_back(o);
    }
};
// Use private pointer arrays only for the synchronous visibility scan.
// The gameplay spatial index and its object indices are never rebuilt.
struct Grid {
    struct Entry {Cell** addr; Cell* cell; int* size; int length;};
    std::unordered_map<Cell*,Filter> cache;
    std::vector<Entry> restore;
    unsigned removed=0;
    void enter(GJBaseGameLayer& g,Membership const& gpu){
        removed=0;
        int x0=std::max(0,g.m_leftSectionIndex-2),x1=g.m_rightSectionIndex+2;
        int y0=std::max(0,g.m_bottomSectionIndex-2),y1=g.m_topSectionIndex+2;
        int width=int(std::min(g.m_sections.size(),g.m_sectionSizes.size()));
        for(int x=x0;x<=x1 && x<width;++x){
            auto col=g.m_sections[x];auto sizes=g.m_sectionSizes[x];
            if(!col||!sizes)continue;
            int height=int(std::min(col->size(),sizes->size()));
            for(int y=y0;y<=y1&&y<height;++y){
                auto& cell=(*col)[y];auto& n=(*sizes)[y];
                if(!cell||n<=0||size_t(n)>cell->size())continue;
                auto& f=cache[cell];f.refresh(cell,n,gpu);
                if(f.others.size()==size_t(n))continue;
                restore.push_back({&cell,cell,&n,n});
                removed+=unsigned(n)-unsigned(f.others.size());
                n=int(f.others.size());cell=&f.others;
            }
        }
    }
    void leave(){
        for(auto& e:restore){*e.addr=e.cell;*e.size=e.length;}
        restore.clear();
    }
};
inline CCAffineTransform localTransform(CCSprite* o){
    auto old=o->m_sTransform;
    bool td=o->m_bTransformDirty,pd=o->m_bPositionDirty,inv=o->m_bInverseDirty;
    auto m=o->nodeToParentTransform();
    o->m_sTransform=old;o->m_bTransformDirty=td;o->m_bPositionDirty=pd;o->m_bInverseDirty=inv;
    return m;
}
inline Quad bake(CCSprite* s,CCAffineTransform m){
    Quad q{};
    float l=s->m_obOffsetPosition.x,b=s->m_obOffsetPosition.y;
    float r=l+s->m_obRect.size.width,t=b+s->m_obRect.size.height;
    auto vertex=[&](int i,float x,float y,auto const& v){
        q.p[i]={m.a*x+m.c*y+m.tx,m.b*x+m.d*y+m.ty,v.texCoords.u,v.texCoords.v};
    };
    auto& uv=s->m_sQuad;
    vertex(0,l,t,uv.tl);vertex(1,l,b,uv.bl);vertex(2,r,t,uv.tr);vertex(3,r,b,uv.br);
    q.x=(q.p[0].x+q.p[3].x)*.5f;q.y=(q.p[0].y+q.p[3].y)*.5f;
    q.ex=(std::abs(m.a)*(r-l)+std::abs(m.c)*(t-b))*.5f;
    q.ey=(std::abs(m.b)*(r-l)+std::abs(m.d)*(t-b))*.5f;
    return q;
}
inline bool eligible(GameObject* o){
    return o && o->m_isDecoration2 && int(o->m_objectType)==7 && int(o->m_classType)==0 &&
       !o->m_isTrigger && !o->m_isUIObject && !o->m_addToNodeContainer &&
       (!o->m_glowSprite || (o->m_hasNoGlow && !o->m_glowSprite->m_bVisible)) &&
       !o->m_particle && !o->m_hasParticles && !o->m_hasAnimatedChild &&
       !o->m_usesAudioScale && !o->getHasSyncedAnimation() && !o->getHasRotateAction() &&
       o->m_isDontFade && o->m_isDontEnter && !o->m_hasGroupParent && !o->m_hasAreaParent &&
       !o->m_isInvisible && !o->m_isDisabled && !o->m_pParent && !o->m_isActivated &&
       !o->m_bRunning && !o->m_pobBatchNode && o->m_baseColor && o->m_mainActionSprite &&
       !o->getUseVertexMod() && !o->m_bAdditionalTransformDirty && !o->m_bIgnoreAnchorPointForPosition &&
       !o->m_fVertexZ && o->m_pobTexture && o->m_groupCount>=0 && o->m_groupCount<=10 &&
       (!o->m_groupCount||o->m_groups);
}
inline bool geometry(GameObject* o,std::vector<Quad>& data){
    auto parent=localTransform(o);
    parent.tx+=float(o->m_positionX)-o->m_obPosition.x;
    parent.ty+=float(o->m_positionY)-o->m_obPosition.y;
    auto list=o->m_pChildren;
    if(o->m_colorSprite){
        auto part=o->m_colorSprite;
        if(part->m_bHasChildren||part->getDontDraw()||part->getUseVertexMod()||
           part->m_pobTexture!=o->m_pobTexture||part->m_bAdditionalTransformDirty||
           o->m_isColorSpriteBlack||o->getDontDraw()||part->m_bRunning||
           part->m_pobBatchNode||part->m_fVertexZ||typeid(*part)!=typeid(CCSprite)||
           (part->m_pActionManager&&part->m_pActionManager->numberOfRunningActionsInTarget(part)))return false;
        CCAffineTransform detail;
        if(part->m_pParent==o){
            if(!list||list->count()!=1||list->objectAtIndex(0)!=part||part->m_nZOrder<=0||!part->m_bVisible)return false;
            detail=CCAffineTransformConcat(localTransform(part),parent);
        }else{
            // Prior to activation the secondary sprite has a world transform.
            // Never concatenate that transform with the primary a second time.
            if(part->m_pParent||(list&&list->count())||o->m_activeDetailColorID<=0||
               !o->m_detailColor||o->m_colorSpriteLocked||part->m_bIgnoreAnchorPointForPosition||
               std::abs(part->m_obPosition.x-o->m_obPosition.x)>.01f||
               std::abs(part->m_obPosition.y-o->m_obPosition.y)>.01f)return false;
            detail=localTransform(part);
            detail.tx+=float(o->m_positionX)-o->m_obPosition.x;
            detail.ty+=float(o->m_positionY)-o->m_obPosition.y;
        }
        data.push_back(bake(o,parent));
        data.push_back(bake(part,detail));
        return true;
    }
    if(!o->getDontDraw() && (!list||!list->count())){
        data.push_back(bake(o,parent));return true;
    }
    if(!o->getDontDraw()||!list||!list->count()||list->count()>16||!o->m_customSpriteColor)return false;
    for(unsigned j=0;j<list->count();++j){
        auto child=typeinfo_cast<CCSprite*>(list->objectAtIndex(j));
        if(!child || typeid(*child)!=typeid(CCSprite) || !child->m_bVisible ||
           child->m_bHasChildren || child->m_pParent!=o || child->m_bRunning ||
           child->m_pobTexture!=o->m_pobTexture || child->m_nZOrder!=-1 ||
           child->getDontDraw()||child->getUseVertexMod()||child->m_bAdditionalTransformDirty||
           child->m_fVertexZ || (child->m_pActionManager && child->m_pActionManager->numberOfRunningActionsInTarget(child)))return false;
        data.push_back(bake(child,CCAffineTransformConcat(localTransform(child),parent)));
    }
    return true;
}
using GroupID=std::array<short,22>;
inline GroupID groupID(GameObject* o){
    GroupID k{};
    k[0]=o->m_groupCount;
    for(int i=0;i<k[0];++i)k[1+i]=(*o->m_groups)[i];
    std::sort(k.begin()+1,k.begin()+1+k[0]);
    k[11]=o->m_opacityGroupCount;
    for(int i=0;i<k[11];++i)k[12+i]=(*o->m_opacityGroups)[i];
    return k;
}
struct Pose {
    GameObject* obj;
    double x,y;
    float rotation;
    unsigned count=0;
    float x0=1.e30f,y0=1.e30f,x1=-1.e30f,y1=-1.e30f;
    float opacity=0;
    void include(Quad const& q){
        x0=std::min(x0,q.x-q.ex);y0=std::min(y0,q.y-q.ey);
        x1=std::max(x1,q.x+q.ex);y1=std::max(y1,q.y+q.ey);
    }
    // Conservative coarse test only. The GPU still checks every surviving quad.
    bool update(State& result,kmMat4 const& vp){
        opacity=0;
        if(obj->m_isGroupDisabled)return false;
        double c=1,s=0;
        if(rotation!=obj->m_fRotationX){
            double angle=(rotation-obj->m_fRotationX)*.017453292519943295;
            c=std::cos(angle);s=std::sin(angle);
        }
        result={float(obj->m_positionX-c*x+s*y),float(obj->m_positionY-s*x-c*y),float(c),float(s)};
        auto p=vp.mat;
        if(p[3]==0&&p[7]==0){
            float u=.5f*(x0+x1),v=.5f*(y0+y1);
            float a=result.z*u-result.w*v+result.x,b=result.w*u+result.z*v+result.y;
            float hw=.5f*(x1-x0)+1.f,hh=.5f*(y1-y0)+1.f;
            for(int j=0;j<2;++j){
                float center=p[j]*a+p[4+j]*b+p[12+j];
                float extent=std::abs(p[j]*result.z+p[4+j]*result.w)*hw+
                             std::abs(p[4+j]*result.z-p[j]*result.w)*hh;
                if(std::abs(center)>std::abs(p[15])+extent+.01f)return false;
            }
        }
        opacity=obj->groupOpacityMod();
        return opacity>0;
    }
};
using PaintKey=std::array<unsigned,11>;
inline PaintKey signature(GameObject* o,unsigned pose,bool detail){
    bool use=detail?o->m_detailUsesHSV:o->m_baseUsesHSV;
    PaintKey k{pose,unsigned(detail),unsigned(detail?o->m_activeDetailColorID:o->m_activeMainColorID),
        unsigned(detail?o->m_detailColorKeyIndex:o->m_mainColorKeyIndex),unsigned(use),
        std::bit_cast<unsigned>(o->m_opacityMod),std::bit_cast<unsigned>(o->m_opacityMod2)};
    if(use){
        auto h=(detail?o->m_detailColor:o->m_baseColor)->m_hsv;
        k[7]=std::bit_cast<unsigned>(h.h);k[8]=std::bit_cast<unsigned>(h.s);k[9]=std::bit_cast<unsigned>(h.v);
        k[10]=unsigned(h.absoluteSaturation)+2*unsigned(h.absoluteBrightness);
    }
    return k;
}
inline bool independentColor(GameObject* o){
    if(!o->m_colorSprite||o->m_colorSprite->m_pParent==o)return false;
    if(o->m_activeMainColorID!=o->m_activeDetailColorID||o->m_baseUsesHSV!=o->m_detailUsesHSV)return true;
    auto a=o->m_baseColor,b=o->m_detailColor;
    if(a->m_usesCustomBlend!=b->m_usesCustomBlend)return true;
    if(!o->m_baseUsesHSV)return false;
    auto u=a->m_hsv,v=b->m_hsv;
    return u.h!=v.h||u.s!=v.s||u.v!=v.v||u.absoluteBrightness!=v.absoluteBrightness||
           u.absoluteSaturation!=v.absoluteSaturation;
}
struct Paint {
    GameObject* obj;
    unsigned pose;
    bool detail;
    unsigned sample(float opacity,bool& additive) const{
        if(opacity<=0.f)return {};
        auto o=obj;
        auto a=detail?o->m_detailActionSprite:o->m_mainActionSprite;
        auto base=detail?o->m_detailColor:o->m_baseColor;
        if(!a||!base||o->m_isDisabled||o->m_isInvisible||o->m_isGroupDisabled)return {};
        // Both sublayers share the root's opacity modifier. The second field
        // may be zero even while the detail channel is fully visible.
        float mod=o->m_opacityMod;
        float channel=std::clamp(1.02f*std::floor(a->m_opacity),0.f,255.f);
        float alpha=std::floor(std::clamp(channel*opacity*mod,0.f,255.f))/255.f;
        if(!alpha)return {};
        auto color=o->getActiveColorForMode(detail?o->m_activeDetailColorID:o->m_activeMainColorID,!detail);
        if(detail?o->m_detailUsesHSV:o->m_baseUsesHSV)color=GameToolbox::transformColor(color,base->m_hsv);
        if(o->m_colorGroupCount)color=o->groupColor(color,!detail);
        auto premul=[alpha](unsigned v){return unsigned(v*alpha+.00001f);};
        additive=o->shouldBlendColor(base,!detail);
        return premul(color.r)|(premul(color.g)<<8)|(premul(color.b)<<16)|(premul(255)<<24);
    }
};
struct Layer {
    CCSpriteBatchNode* node=nullptr;
    Span span{};
    bool drawn=false;
};
}
