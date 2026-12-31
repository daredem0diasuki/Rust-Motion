#pragma once
#include <Geode/modify/GameObject.hpp>
namespace {
struct Ahead {
    Hook* hook=nullptr;
    bool enabled=false,armed=false;
    int count=0,index=0;
    unsigned calls=0,aligned=0;
    std::vector<GameObject*> list;
    static void warm(GameObject* o){
        if(!o)return;
        auto p=reinterpret_cast<char const*>(o);
        // Only hint cache lines within this live GameObject.
        static_assert(sizeof(GameObject)>=0x540);
        for(unsigned k=0;k<0x540;k+=64)_mm_prefetch(p+k,_MM_HINT_T0);
    }
    void reset(){
        count=index=0;calls=aligned=0;armed=false;
        if(enabled && hook){(void)hook->disable();enabled=false;}
    }
    void prime(PlayLayer& g){
        auto step=g.m_gameState.m_currentProgress;
        if(!armed && hook && step>=31600 && step<32442){
            armed=true;list.reserve(26000);
            enabled=hook->enable().isOk();
        }
        if(enabled && step>=32442){

            (void)hook->disable();enabled=false;count=0;
        }
    }
    void begin(GJBaseGameLayer& g){
        if(!enabled || g.m_gameState.m_currentProgress<32442)return;
        auto n=g.m_activeObjectsCount;
        if(n<12000 || n>26000 || size_t(n)>g.m_activeObjects.size())return;
        auto first=g.m_activeObjects.data();
        list.assign(first,first+n);count=n;index=0;
        for(int i=0;i<16;++i)warm(list[i]);
    }
    void touch(GameObject* current){
        if(index>=count)return;
        ++calls;
        if(current==list[index])++aligned;
        else if(index+1<count && current==list[index+1])++index;
        if(index+16<count)warm(list[index+16]);
        if(index+8<count){
            auto* o=list[index+8];
            if(o){
                if(o->m_baseColor)_mm_prefetch((char const*)o->m_baseColor,_MM_HINT_T0);
                if(o->m_detailColor)_mm_prefetch((char const*)o->m_detailColor,_MM_HINT_T0);
                if(o->m_glowSprite)_mm_prefetch((char const*)o->m_glowSprite+0x160,_MM_HINT_T0);
                if(o->m_colorSprite)_mm_prefetch((char const*)o->m_colorSprite+0x160,_MM_HINT_T0);
                if(o->m_pChildren)_mm_prefetch((char const*)o->m_pChildren,_MM_HINT_T0);
            }
        }
        ++index;
    }
} ahead;
}
class $modify(BurstStream,GameObject) {
    static void onModify(auto& self){
        if(auto hook=self.getHook("GameObject::activateObject").unwrapOr(nullptr)){
            ahead.hook=hook;hook->setAutoEnable(false);
        }
    }
    void activateObject(){
        ahead.touch(this);
        GameObject::activateObject();
    }
};
