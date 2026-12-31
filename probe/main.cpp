#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CCEGLView.hpp>
#include <Geode/modify/GameLevelManager.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <fstream>
#include <chrono>
using namespace geode::prelude;
namespace {
using Clock=std::chrono::steady_clock;
std::ofstream samples;
int phase=0,frame=0;
Clock::time_point begin;
bool active=false,finished=false,testingList=false;
unsigned listSize=0;
struct Timing {GLuint stamp[2];int id;};
Timing queries[32]{};
Timing* current=nullptr;
std::ofstream gpu;
bool ready(CCScene* scene){
    if(!scene)return false;
    switch(phase){
    case 0:return scene->getChildByType<MenuLayer>()!=nullptr;
    case 1:return scene->getChildByType<LevelSearchLayer>()!=nullptr;
    case 2:return scene->getChildByType<LevelBrowserLayer>()!=nullptr;
    default:return GameManager::get()->m_playLayer!=nullptr;
    }
}
void advance(CCDirector* d){
    active=false;
    CCScene* next=nullptr;
    switch(++phase){
    case 1:next=LevelSearchLayer::scene(0);break;
    case 2:testingList=true;next=LevelBrowserLayer::scene(GJSearchObject::create(SearchType::SavedLevels));break;
    case 3:testingList=false;next=PlayLayer::scene(GameLevelManager::sharedState()->getMainLevel(1,false),false);break;
    default:
        finished=true;
        samples.flush();gpu.flush();
        std::ofstream("done.txt")<<listSize;
        return;
    }
    d->replaceScene(next);
}
}
// Local in-memory fixture only. No profile or saved levels are written.
class $modify(MenuFixture,GameLevelManager){
    CCArray* getSavedLevels(bool favorite,int folder){
        if(!testingList)return GameLevelManager::getSavedLevels(favorite,folder);
        auto arr=CCArray::create();
        for(int id=1;id<=10;++id){
            if(auto level=getMainLevel(id,true))arr->addObject(level);
        }
        listSize=arr->count();
        return arr;
    }
};
class $modify(MenuClock,CCDirector){
    void drawScene(){
        if(finished || !ready(getRunningScene()) || getNextScene())return CCDirector::drawScene();
        if(!samples.is_open()){
            samples.open("menu.csv");
            samples<<"phase,id,seconds,epoch,interval\n";
            gpu.open("gpu.csv");
            for(auto& q:queries)glGenQueries(2,q.stamp);
            auto rust=Loader::get()->getLoadedMod("local.rust-motion");
            std::ofstream("device.txt")<<glGetString(GL_RENDERER)<<'\n'
                <<(rust?rust->getVersion().toVString():"missing")<<'\n';
        }
        if(!active){begin=Clock::now();active=true;}
        double t=std::chrono::duration<double>(Clock::now()-begin).count();
        if(t>(phase==3?1.8:11.5)){
            advance(this);
            return CCDirector::drawScene();
        }
        if(phase<3 && t>=10.20 && t<10.45) getMouseDispatcher()->dispatchScrollMSG(0,0);
        auto& q=queries[frame%32];
        if(q.id){
            GLint ok=0;glGetQueryObjectiv(q.stamp[1],GL_QUERY_RESULT_AVAILABLE,&ok);
            if(ok){
                GLuint64 a,b;glGetQueryObjectui64v(q.stamp[0],GL_QUERY_RESULT,&a);
                glGetQueryObjectui64v(q.stamp[1],GL_QUERY_RESULT,&b);
                if(b>=a)gpu<<q.id<<','<<double(b-a)*1.e-6<<'\n';
            }
        }
        q.id=++frame;
        current=&q;
        samples<<phase<<','<<frame<<','<<t<<','<<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()<<','<<getAnimationInterval()<<'\n';
        if(frame%48==0)samples.flush();
        glQueryCounter(q.stamp[0],GL_TIMESTAMP);
        CCDirector::drawScene();
        if(current){current->id=0;current=nullptr;}
    }
};
class $modify(MenuSwap,CCEGLView){
    void swapBuffers(){
        if(current){
            glQueryCounter(current->stamp[1],GL_TIMESTAMP);
            if(frame==1){
                GLint vp[4]{};glGetIntegerv(GL_VIEWPORT,vp);
                std::ofstream("device.txt",std::ios::app)<<vp[2]<<'x'<<vp[3]<<'\n';
            }
            current=nullptr;
        }
        CCEGLView::swapBuffers();
    }
};
