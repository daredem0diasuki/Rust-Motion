#pragma once
// Lists are never edited in place. For full translation groups, only one
// position per shared state is consumed by the GPU. Keep every native member,
// all partial poses and the representative of every complete pose.
namespace rm {
struct Motion {
    struct Plan {
        std::vector<CCObject*> source;
        Ref<CCArray> compact;
        bool valid(CCArray* a)const{
            return source.size()==a->data->num && !memcmp(source.data(),a->data->arr,sizeof(CCObject*)*source.size());
        }
    };
    std::unordered_map<CCArray*,Plan> plans;
    uint64_t saved=0,visits=0;
    void build(PlayLayer& g,std::vector<Pose> const& poses,
               std::unordered_map<CCObject*,unsigned>const& owner){
        std::vector<unsigned> count(poses.size());
        std::vector<bool> anchor(poses.size());
        std::vector<unsigned> map;
        std::unordered_set<CCObject*> seen;
        for(auto a:g.m_optimizedGroups){
            if(!a||!a->data||!a->data->arr||a->data->num<128||plans.contains(a))continue;
            auto list=a->data->arr;const unsigned n=a->data->num;
            std::fill(count.begin(),count.end(),0);
            std::fill(anchor.begin(),anchor.end(),false);
            map.assign(n,~0u);seen.clear();
            bool valid=true;
            for(unsigned j=0;j<n;++j){
                auto it=owner.find(list[j]);
                if(it==owner.end())continue;
                if(!seen.insert(list[j]).second){valid=false;break;}
                auto id=map[j]=it->second;
                ++count[id];if(list[j]==poses[id].obj)anchor[id]=true;
            }
            if(!valid)continue;
            auto keep=[&](unsigned j){
                auto id=map[j];
                return id==~0u||!anchor[id]||count[id]!=poses[id].count||poses[id].obj==list[j];
            };
            unsigned left=0;
            for(unsigned j=0;j<n;++j)left+=keep(j);
            if(!left||left>n*3/4)continue;
            auto& p=plans[a];
            p.source.assign(list,list+n);
            p.compact=CCArray::createWithCapacity(left);
            for(unsigned j=0;j<n;++j)if(keep(j))p.compact->addObject(list[j]);
        }
    }
    CCArray* translate(CCArray* a){
        if(!a||!a->data||!a->data->arr||a->data->num<128)return a;
        auto it=plans.find(a);
        if(it==plans.end()||!it->second.valid(a))return a;
        auto dst=it->second.compact.data();
        saved+=a->data->num-dst->data->num;
        visits+=a->data->num;
        return dst;
    }
};
}
