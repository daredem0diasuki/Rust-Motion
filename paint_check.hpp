#pragma once
// No extra readback in the shipping path. For a fixed-step replay, hash every
// visible-list entry in order, including world-to-batch and per-vertex colors.
namespace {
struct PaintCheck {
    std::ofstream stream;
    void capture(PlayLayer* p, size_t frame) {
        if(!p || p->m_activeObjectsCount<12000 || size_t(p->m_activeObjectsCount)>p->m_activeObjects.size())return;
        if(!stream.is_open())stream.open("paint.csv");
        uint64_t hashes[3]{17,31,47};
        auto add=[&](int key,const auto& data) {
            auto ptr=reinterpret_cast<unsigned char const*>(&data);
            for(size_t i=0;i<sizeof(data);++i)
                hashes[key]=(hashes[key]^ptr[i])*1099511628211ull;
        };
        auto sprite=[&](CCSprite* o){
            add(0,o->m_obPosition.x); add(0,o->m_obPosition.y);
            add(0,o->m_fRotationX);add(0,o->m_fRotationY);
            add(0,o->m_fScaleX);add(0,o->m_fScaleY);
            add(0,o->m_bVisible);add(0,o->m_bDirty);add(0,o->m_bPositionDirty);
            add(0,o->m_bTransformDirty);add(0,o->m_bInverseDirty);
            add(1,o->m_sQuad.bl.colors);add(1,o->m_sQuad.br.colors);
            add(1,o->m_sQuad.tl.colors);add(1,o->m_sQuad.tr.colors);
            if(o->m_pobBatchNode){
                add(2,o->m_uAtlasIndex);add(2,o->m_sQuad);
            }
        };
        int n=0;
        for(int i=0;i<p->m_activeObjectsCount;++i){
            auto o=p->m_activeObjects[i]; if(!o)continue;
            add(0,o->m_objectID);add(0,o->m_isObjectPosDirty);add(0,o->m_isUnmodifiedPosDirty);
            add(0,o->m_unmodifiedPositionX);add(0,o->m_unmodifiedPositionY);
            sprite(o);++n;
            if(o->m_glowSprite){sprite(o->m_glowSprite);++n;}
            if(o->m_colorSprite){sprite(o->m_colorSprite);++n;}
        }
        stream<<frame<<','<<p->m_gameState.m_currentProgress<<','<<n;
        for(auto h:hashes)stream<<','<<h;
        stream<<std::endl;
    }
} paint;
}
