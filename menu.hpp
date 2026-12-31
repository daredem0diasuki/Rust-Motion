#pragma once
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <Geode/modify/CCMouseDispatcher.hpp>
#include <Geode/modify/CCTouchDispatcher.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/CreatorLayer.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/LevelListLayer.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/binding/LeaderboardsLayer.hpp>
#include <Geode/binding/EditLevelLayer.hpp>
#include <Geode/binding/GauntletSelectLayer.hpp>
#include <Geode/binding/GauntletLayer.hpp>
#include <Geode/binding/WorldSelectLayer.hpp>
#include <Geode/binding/LevelAreaLayer.hpp>

namespace rm::menus {
using Mono = std::chrono::steady_clock;
using namespace std::chrono_literals;

// No cap on loading, gameplay (including pause), editing, transitions or
// unrecognised mod scenes. Classify the current top-level scene only.
inline int idleRate(CCScene* s) {
    if (s->getChildByType<MenuLayer>() || s->getChildByType<LevelSelectLayer>()
        || s->getChildByType<GJGarageLayer>() || s->getChildByType<GauntletLayer>()
        || s->getChildByType<GauntletSelectLayer>() || s->getChildByType<WorldSelectLayer>()
        || s->getChildByType<LevelAreaLayer>()) return 60;
    if (s->getChildByType<CreatorLayer>() || s->getChildByType<LevelSearchLayer>()
        || s->getChildByType<LevelBrowserLayer>() || s->getChildByType<LevelInfoLayer>()
        || s->getChildByType<LevelListLayer>() || s->getChildByType<LeaderboardsLayer>()
        || s->getChildByType<EditLevelLayer>()) return 30;
    return 0;
}
struct Pacer {
    HANDLE timer=nullptr;
    bool tried=false;
    CCScene* last=nullptr; // identity only, never dereferenced
    Mono::time_point busyUntil{};
    CCPoint cursor{};
    ~Pacer(){if(timer)CloseHandle(timer);}
    void activity() {
        if(last)busyUntil=Mono::now()+1500ms;
    }
    void wait(Mono::time_point start, int fps) {
        using namespace std::chrono;
        if(!tried){
            tried=true;
            constexpr DWORD rights=TIMER_MODIFY_STATE|SYNCHRONIZE;
            timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,rights);
            if(!timer)timer=CreateWaitableTimerExW(nullptr,nullptr,0,rights);
        }
        auto left=start+nanoseconds(1000000000/fps)-Mono::now();
        if(left<100us)return;
        LARGE_INTEGER delay{};
        delay.QuadPart=-(duration_cast<nanoseconds>(left).count()/100);
        bool armed=timer&&SetWaitableTimer(timer,&delay,0,nullptr,nullptr,FALSE);
        DWORD count=armed?1:0;
        // Wake on input, without consuming any message required by GLFW.
        DWORD timeout=DWORD(ceil<milliseconds>(left).count())+(armed?2:0);
        auto result=MsgWaitForMultipleObjectsEx(count,armed?&timer:nullptr,
            timeout,QS_KEY|QS_MOUSE,MWMO_INPUTAVAILABLE);
        if(result==WAIT_OBJECT_0+count)activity();
    }
    void finish(CCDirector* director,CCScene* s,Mono::time_point start,int idle) {
        if(!idle || s!=director->getRunningScene() || director->getNextScene()
           || director->isPaused() || !director->getOpenGLView()){
            last=nullptr;return;
        }
        auto gm=GameManager::get();
        if(gm->m_playLayer||gm->m_levelEditorLayer){last=nullptr;return;}
        auto pos=director->getOpenGLView()->getMousePosition();
        if(s!=last || pos.x!=cursor.x || pos.y!=cursor.y){
            last=s;cursor=pos;activity();
        }
        // The original game owns interactive pacing and all graphics settings.
        if(start<busyUntil)return;
        if(start-busyUntil>=2500ms)idle=30;
        wait(start,idle);
    }
};
inline Pacer pacer;
}
class $modify(MotionMenuDirector,CCDirector){
    void drawScene(){
        using namespace rm::menus;
        auto scene=getRunningScene();
        if(!scene||getNextScene()||isPaused()||scene->getChildByType<GJBaseGameLayer>()){
            pacer.last=nullptr;
            return CCDirector::drawScene();
        }
        auto rate=idleRate(scene);
        if(!rate){pacer.last=nullptr;return CCDirector::drawScene();}
        auto start=Mono::now();
        CCDirector::drawScene();
        pacer.finish(this,scene,start,rate);
    }
};
class $modify(MotionMenuKeys,CCKeyboardDispatcher){
    bool dispatchKeyboardMSG(enumKeyCodes key,bool down,bool repeat,double stamp){
        rm::menus::pacer.activity();
        return CCKeyboardDispatcher::dispatchKeyboardMSG(key,down,repeat,stamp);
    }
};
class $modify(MotionMenuScroll,CCMouseDispatcher){
    bool dispatchScrollMSG(float y,float x){
        rm::menus::pacer.activity();
        return CCMouseDispatcher::dispatchScrollMSG(y,x);
    }
};
class $modify(MotionMenuClicks,CCTouchDispatcher){
    void touchesBegan(CCSet* touches,CCEvent* event){
        rm::menus::pacer.activity();
        CCTouchDispatcher::touchesBegan(touches,event);
    }
};
