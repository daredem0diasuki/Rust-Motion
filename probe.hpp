#include <Geode/modify/GameObject.hpp>
namespace {
struct BurstProbe {
    bool active=false;
    unsigned activations=0,adds=0,first=0,last=0;
    double activate=0,add=0,sort=0,draw=0;
    Clock::time_point begin;
    std::ofstream out;
    void inspect(PlayLayer* p,int stage){
        if(!p || !p->m_batchNodes)return;
        out<<"stage "<<stage<<" n "<<p->m_activeObjectsCount<<"/"<<p->m_activeObjects.capacity()<<" count "<<p->m_batchNodes->count()<<"\n";
        for(unsigned i=0;i<p->m_batchNodes->count();++i){
            auto b=typeinfo_cast<CCSpriteBatchNode*>(p->m_batchNodes->objectAtIndex(i));
            if(!b)continue;
            auto a=b->getTextureAtlas();
            auto n=b->getChildrenCount();
            auto dc=b->getDescendants();
            if(!a || (!n && a->getCapacity()<128))continue;
            out<<i<<' '<<n<<' '<<(b->m_pChildren ? b->m_pChildren->data->max : 0)<<' '<<(dc ? dc->count():0)<<' '<<(dc ? dc->data->max:0)<<' '<<a->getTotalQuads()<<' '<<a->getCapacity()<<'\n';
        }
        out.flush();
    }
    void start(PlayLayer* p){
        if(active || !run.bench || !p || p->m_gameState.m_currentProgress<32442 || p->m_gameState.m_currentProgress>32446)return;
        out.open("probe.txt");
        inspect(p,0);begin=Clock::now();active=true;
    }
    void post(PlayLayer* p){
        if(!active)return;
        out<<"vis "<<elapsedUs(begin)<<" activation "<<activations<<' '<<activate<<" adds "<<adds<<' '<<add<<std::endl;
        inspect(p,1);
    }
    void end(){
        if(!active)return;
        out<<"draw "<<draw<<" sort "<<sort<<std::endl;
        active=false;out.close();
    }
} probe;
}
class $modify(ProbeObject, GameObject){
    void activateObject(){
        if(!probe.active)return GameObject::activateObject();
        auto t=Clock::now();
        GameObject::activateObject();
        probe.activate+=elapsedUs(t);
        if(!(probe.activations++%1024))probe.out<<"act "<<probe.activations<<" time "<<elapsedUs(probe.begin)<<" id "<<m_objectID<<'\n';
    }
};
class $modify(ProbeBatch,CCSpriteBatchNode){
    void addChild(CCNode* child,int z,int tag){
        if(!probe.active)return CCSpriteBatchNode::addChild(child,z,tag);
        auto t=Clock::now();CCSpriteBatchNode::addChild(child,z,tag);
        probe.add+=elapsedUs(t);++probe.adds;
    }
    void sortAllChildren(){
        if(!probe.active)return CCSpriteBatchNode::sortAllChildren();
        auto t=Clock::now();CCSpriteBatchNode::sortAllChildren();
        double us=elapsedUs(t);probe.sort+=us;
        if(us>20)probe.out<<"sort "<<getChildrenCount()<<' '<<us<<'\n';
    }
};
