#pragma once
#include "headers.hpp"
#include "scene.hpp"
#include "motion.hpp"

namespace rm {
bool diagnostic(){
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr,path,MAX_PATH);
    return std::filesystem::path(path).filename()==L"GDRouteUITest.exe";
}
struct World {
    PlayLayer* owner=nullptr;
    Membership members;
    Grid grid;
    Motion motion;
    Pipeline gpu;
    std::unordered_map<CCSpriteBatchNode*,unsigned> indices;
    std::vector<Layer> layers;
    std::vector<Pose> poses;
    std::vector<Paint> paints;
    unsigned detailRoots=0,dormantGlow=0,painted=0,activePoses=0;
    uint64_t stateBatches=0,statePaints=0;
    double encodeUs=0;
    std::vector<Row> state;
    std::vector<std::vector<unsigned>> byPose;
    unsigned blendStart=0;
    bool tried=false,ready=false,visiting=false,bench=false,check=false;
    unsigned fallback=0,frames=0,roots=0,pieces=0,missed=0,sampled=0,hidden=0;
    double buildMs=0;
    unsigned invalidCommands=0;
    void close(){
        gpu.close();
        *this=World{};
    }
    void open(PlayLayer* p){
        close();
        if(Loader::get()->isModLoaded("iliashdz.bismuth"))return;
        owner=p;
        bench=diagnostic();check=bench && std::ifstream("audit.txt").good();
        if(p->m_objects && p->m_objects->count() && p->m_batchNodes && p->m_batchNodes->count()){
            tried=true;ready=build();
        }
    }
    bool build(){
        auto start=Clock::now();
        auto& g=*owner;
        if(!g.m_batchNodes||!g.m_objects||g.m_objects->count()<64||g.m_objects->count()>2000000)return false;
        auto n=g.m_objects->count();
        members.reserve(n);
        for(unsigned j=0;j<g.m_batchNodes->count();j++){
            auto node=typeinfo_cast<CCSpriteBatchNode*>(g.m_batchNodes->objectAtIndex(j));
            if(node&&node->getTexture()&&!indices.contains(node)){
                indices[node]=unsigned(layers.size());layers.push_back({node});
            }
        }
        struct Source {GameObject* o;unsigned layer,ch,first,count;};
        std::vector<int> additive(layers.size(),-1);
        std::vector<Source> sources;
        std::vector<Quad> data;
        std::map<GroupID,unsigned> tags;
        std::vector<Pose> unique;
        sources.reserve(n);data.reserve(n);
        for(unsigned i=0;i<n;++i){
            auto o=static_cast<GameObject*>(g.m_objects->objectAtIndex(i));
            if(!eligible(o)||o->m_opacityGroupCount<0||o->m_opacityGroupCount>10||
               (o->m_opacityGroupCount&&!o->m_opacityGroups))continue;
            if(o->m_colorSprite && o->m_colorSprite->m_pParent!=o &&
               (!o->m_detailColor || (independentColor(o)&&!o->m_detailActionSprite)))continue;
            int z=int(o->m_zLayer)?int(o->m_zLayer):int(o->m_defaultZLayer);
            auto mode=o->getParentMode();
            auto* node=static_cast<CCSpriteBatchNode*>(g.parentForZLayer(z,false,mode,0));
            auto* add=static_cast<CCSpriteBatchNode*>(g.parentForZLayer(z,true,mode,0));
            auto idx=indices.find(node),bl=indices.find(add);
            if(idx==indices.end()||bl==indices.end()||node==add||
               node->getTexture()!=o->m_pobTexture||add->getTexture()!=o->m_pobTexture)continue;
            if(additive[idx->second]!=-1 && additive[idx->second]!=int(bl->second))continue;
            additive[idx->second]=int(bl->second);
            unsigned first=unsigned(data.size());
            if(!geometry(o,data)){data.resize(first);continue;}
            auto [it,inserted]=tags.try_emplace(groupID(o),unsigned(unique.size()));
            if(inserted)unique.push_back({o,o->m_positionX,o->m_positionY,o->m_fRotationX,0});
            unsigned ch=it->second;
            ++unique[ch].count;
            sources.push_back({o,idx->second,ch,first,unsigned(data.size())-first});
        }
        std::vector<unsigned> remap(unique.size(),~0u);
        for(unsigned j=0;j<unique.size();++j)if(unique[j].count>=4){
            remap[j]=unsigned(poses.size());poses.push_back(unique[j]);
        }
        std::vector<Key> keys;
        std::unordered_map<CCObject*,unsigned> routes;
        routes.reserve(sources.size());
        std::map<PaintKey,unsigned> palette;
        auto color=[&](GameObject* o,unsigned ch,bool detail){
            auto [it,fresh]=palette.try_emplace(signature(o,ch,detail),unsigned(paints.size()));
            if(fresh)paints.push_back({o,ch,detail});
            return it->second;
        };
        for(auto& s:sources){
            auto ch=remap[s.ch];if(ch==~0u)continue;
            auto o=s.o;
            const unsigned main=color(o,ch,false);
            const unsigned detail=independentColor(o)?color(o,ch,true):main;
            if(o->m_colorSprite)++detailRoots;
            if(o->m_glowSprite)++dormantGlow;
            for(unsigned j=0;j<s.count;++j){
                auto& q=data[s.first+j];
                q.channel=j?detail:main;
                q.pose=ch;
                poses[ch].include(q);
            }
            keys.push_back({s.layer,o->m_zOrder?o->m_zOrder:o->m_defaultZOrder,o->m_unknown5,s.first,s.count});
            members.add(o);pieces+=s.count;routes.emplace(o,ch);
        }
        roots=unsigned(keys.size());
        if(roots<64)return false;
        std::vector<unsigned> ids(pieces+layers.size()*255);
        std::vector<Span> spans(layers.size());
        size_t len=rm_layout(keys.data(),keys.size(),ids.data(),ids.size(),spans.data(),spans.size());
        if(!len||len>ids.size())return false;
        byPose.resize(poses.size());
        for(unsigned i=0;i<paints.size();++i)byPose[paints[i].pose].push_back(i);
        // One 16-byte row per pose, then four packed RGBA per row, then 128 blend bits per row.
        blendStart=unsigned(poses.size()+(paints.size()+3)/4);
        for(auto& q:data)if(q.channel!=~0u){
            q.extra[0]=unsigned(poses.size())+(q.channel>>2);
            q.extra[1]=blendStart+(q.channel>>7);
        }
        std::vector<Quad> sorted(len);
        for(size_t i=0;i<len;++i)if(ids[i]!=~0u)sorted[i]=data.at(ids[i]);
        for(unsigned j=0;j<spans.size();++j)if(spans[j].count){
            auto other=additive[j];
            if(other<0||layers[j].span.count||layers[other].span.count)return false;
            layers[j].span=spans[j];
            layers[other].span={spans[j].start+unsigned(len/256),spans[j].count};
        }
        state.resize(blendStart+(paints.size()+127)/128);
        bool useRing=true;
        if(bench&&std::ifstream("compat.txt").good())useRing=false;
        bool ok=gpu.init(sorted,state.size(),useRing);
        if(ok)motion.build(g,poses,routes);
        buildMs=ms(start);
        log::info("Rust Motion GPU {}. {} objects, {} quads, {} upload rows, {} ms",ok,roots,pieces,state.size(),buildMs);
        if(bench){
            std::ofstream report("scene.log");
            report<<ok<<','<<roots<<','<<pieces<<','<<state.size()<<','<<buildMs<<','<<gpu.blocks<<','<<poses.size()<<','<<paints.size()<<','<<detailRoots<<','<<dormantGlow<<','<<gpu.persistent<<"\n";
            for(unsigned j=0;j<spans.size();++j)if(layers[j].span.count)
                report<<j<<','<<layers[j].span.start<<','<<layers[j].span.count<<','<<layers[j].node->getBlendFunc().src<<','<<layers[j].node->getBlendFunc().dst<<'\n';
            std::ofstream("renderer.csv")<<"step,pass,draws,filtered,leaked,native,missing,visible,hidden,bytes,readbacks,move_visited,move_skipped,ring,spill,busy,pose_live,paint_live,paint_reads,pose_reads,encode_us,invalid_cmd\n";
        }
        if(!ok)gpu.close();
        return ok;
    }
    void filter(GJBaseGameLayer& g){
        grid.leave();
        // Secondary route for jumps/teleports outside the previous camera window.
        int n=g.m_activeObjectsCount;
        if(n>0&&size_t(n)<=g.m_activeObjects.size()){
            int dst=0;
            for(int i=0;i<n;++i){
                auto p=g.m_activeObjects[i];
                if(!members.has(p))g.m_activeObjects[dst++]=p;
            }
            g.m_activeObjectsCount=dst;fallback+=n-dst;
        }
    }
    void begin(){
        visiting=true;
        for(auto& layer:layers)layer.drawn=false;
    }
    void encode(){
        const auto vp=currentTransform();
        auto start=bench?Clock::now():Clock::time_point{};
        painted=activePoses=0;
        std::fill(state.begin()+poses.size(),state.end(),Row{});
        for(size_t j=0;j<poses.size();++j){
            State t{};
            if(!poses[j].update(t,vp))continue;
            ++activePoses;
            state[j]=std::bit_cast<Row>(t);
            painted+=unsigned(byPose[j].size());
            for(auto id:byPose[j]){
                bool add=false;
                unsigned rgba=paints[id].sample(poses[j].opacity,add);
                state[poses.size()+(id>>2)].lane[id&3]=rgba;
                if(add)state[blendStart+(id>>7)].lane[(id>>5)&3]|=1u<<(id&31);
            }
        }
        if(bench){
            statePaints+=painted;
            stateBatches+=activePoses;
            encodeUs+=ms(start)*1000.;
        }
        gpu.begin(state,check,vp);
    }
    void render(CCSpriteBatchNode* batch){
        auto pos=indices.find(batch);
        if(pos==indices.end())return;
        auto& l=layers[pos->second];if(!l.span.count||l.drawn)return;
        if(!gpu.active)encode();
        gpu.submit(l.span,batch);l.drawn=true;
    }
    void end(){
        visiting=false;
        ++frames;
        auto step=owner->m_gameState.m_currentProgress;
        bool capture=bench&&(frames<=2 || !(frames%60) || (step>=32430 && step<=32465));
        for(auto& l:layers)if(l.span.count&&!l.drawn&&l.node->m_bVisible)++missed;
        if(capture&&check&&gpu.active){
            auto commands=gpu.audit();sampled=hidden=0;
            if(step>=32442){
                std::ofstream ink("detail-audit.csv",std::ios::app);
                for(unsigned j=0;j<paints.size();++j)if(paints[j].detail){
                    auto& paint=paints[j];
                    auto pixel=state[poses.size()+(j>>2)].lane[j&3];
                    bool add=(state[blendStart+(j>>7)].lane[(j>>5)&3]>>(j&31))&1u;
                    if(pixel)ink<<step<<','<<paint.obj->m_unknown5<<','<<paint.obj->m_activeDetailColorID<<','<<pixel<<','<<add<<'\n';
                }
            }
            for(auto& l:layers)for(unsigned i=0;i<l.span.count;++i){
                unsigned id=l.span.start+i;
                auto* cmd=&commands.at(id*5);
                if(cmd[0]%6||cmd[0]>1536||cmd[1]!=1||cmd[2]||cmd[3]!=1024*id||cmd[4])++invalidCommands;
                unsigned n=cmd[0]/6;
                if(l.drawn)sampled+=n;else hidden+=n;
            }
            std::ofstream details("matrices.csv",std::ios::app);
            details<<step;
            for(float f:gpu.projection.mat)details<<','<<f;
            details<<'\n';
        }
        gpu.end();
        if(capture)std::ofstream("renderer.csv",std::ios::app)<<step<<','<<gpu.passes<<','<<gpu.draws<<','
            <<grid.removed<<','<<fallback<<','<<owner->m_activeObjectsCount<<','<<missed<<','
            <<sampled<<','<<hidden<<','<<gpu.upload<<','<<gpu.readback<<','<<motion.visits<<','<<motion.saved<<','<<gpu.streamed<<','<<gpu.spills<<','<<gpu.misses<<','
            <<activePoses<<','<<painted<<','<<statePaints<<','<<stateBatches<<','<<encodeUs<<','<<invalidCommands<<'\n';
    }
};
inline World world;
}
