#pragma once
// Cached demand for the reviewed TSII revision, measured at the original
// activation pass. These are only capacity hints. The live list and all
// activation decisions are GD's. Never clear, shrink or insert any quads.
struct ReserveQueue {
    struct Target {unsigned layer,quads;};
    static constexpr Target targets[]={
        {23,9600},{9,3968},{1,2688},{2,2688},{25,3072},
        {4,2112},{8,2112},{24,1728},{5,1408},{12,520},{15,272}
    };
    struct Row{int stamp;unsigned layer,used,from,to;double us;};
    std::array<Row,std::size(targets)+1> rows{};
    unsigned next=0,records=0;
    int earliest=31404;
    void tick(PlayLayer& g){
        int stamp=g.m_gameState.m_currentProgress;
        if(next>std::size(targets) || stamp<earliest || stamp>=32380 ||
           g.m_isPaused || g.m_activeObjectsCount>2200 || !g.m_batchNodes ||
           g.m_batchNodes->count()!=112 || !g.isRunning())return;
        auto t=Clock::now();
        auto record=[&](unsigned layer,unsigned used,unsigned old,unsigned actual){
            double us=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
            rows[records++]={stamp,layer,used,old,actual,us};
            earliest=stamp+(us>280?64:us>100?40:18);
        };
        if(next++==0){
            auto cap=unsigned(g.m_activeObjects.capacity());
            if(cap<23040)g.m_activeObjects.reserve(23040);
            record(999,g.m_activeObjectsCount,cap,unsigned(g.m_activeObjects.capacity()));
            return;
        }
        auto target=targets[next-2];
        auto node=typeinfo_cast<CCSpriteBatchNode*>(g.m_batchNodes->objectAtIndex(target.layer));
        if(!node)return;
        auto atlas=node->getTextureAtlas();
        if(!atlas)return;
        unsigned old=atlas->getCapacity(),used=atlas->getTotalQuads();
        if(old && used<=old && old<target.quads)atlas->resizeCapacity(target.quads);
        record(target.layer,used,old,atlas->getCapacity());
    }
    void save(){
        std::ofstream f("reserve.csv");
        f<<"step,batch,used,before,after,us\n";
        for(unsigned i=0;i<records;i++){
            auto& r=rows[i];f<<r.stamp<<','<<r.layer<<','<<r.used<<','<<r.from<<','<<r.to<<','<<r.us<<'\n';
        }
    }
};
