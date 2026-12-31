#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/ParticleGameObject.hpp>
#include <Geode/modify/SpecialAnimGameObject.hpp>
#include <Geode/modify/CheckpointGameObject.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/CCRenderTexture.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/binding/GameToolbox.hpp>
#include <cstdlib>
#include <immintrin.h>
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>
#include <bit>
#include <unordered_map>
#include <cstring>
#include <atomic>
#include <thread>
#include <memory>
using namespace geode::prelude;
#include "lazy.hpp"
#include <Geode/modify/ShaderLayer.hpp>
#include <Geode/modify/CCTextureAtlas.hpp>
#include <Geode/modify/CCSpriteBatchNode.hpp>
#include "visibility.hpp"
#include "video.hpp"
#include "beta.hpp"
#include "menu.hpp"
namespace {
using Clock = std::chrono::steady_clock;
using Ptr = unsigned char*;
extern "C" const void* motion_core();
extern "C" bool motion_plan(const void*, Ptr const*, size_t, Ptr);
extern "C" size_t motion_apply(void*, Ptr const*, size_t, const unsigned char*,
    double, double, float, float, int*, void (*)(void*, Ptr));
static_assert(sizeof(void*) == 8 && sizeof(GameObjectType) == 4);
#define FIELD(f, n) static_assert(offsetof(GameObject, f) == n, #f)
FIELD(m_outerSectionIndex, 0x278);
FIELD(m_middleSectionIndex, 0x27c);
FIELD(m_tempOffsetXRelated, 0x2c8);
FIELD(m_isObjectPosDirty, 0x351);
FIELD(m_isUnmodifiedPosDirty, 0x352);
FIELD(m_objectType, 0x3a0);
FIELD(m_positionX, 0x3b8);
FIELD(m_positionY, 0x3c0);
FIELD(m_objectID, 0x40c);
FIELD(m_isDecoration2, 0x512);
#undef FIELD
static_assert(offsetof(GJBaseGameLayer, m_sectionXFactor) == 0x37a0);
static_assert(offsetof(GJBaseGameLayer, m_movedCount) == 0x3824);

void updateSection(void* owner, Ptr p) {
    static_cast<GJBaseGameLayer*>(owner)->updateObjectSection(reinterpret_cast<GameObject*>(p));
}

#include "dispatch.hpp"
#include "schedule.hpp"
#include "reserve.hpp"

struct Frame {
    float percent = 0;
    double ms = 0, moveUs = 0;
    size_t objects = 0, fast = 0, sections = 0;
    size_t ticks=0, visits=0, grid=0, rotations=0;
    size_t lazy=0,animated=0,cpu=0,gridWarm=0,frontWarm=0,fullWarm=0;
    double gpu=-1;
    long long samples=-1;
    double drawUs=0;
    size_t copies=0,cuts=0;
    int64_t time=0;
    double gameUs=0, visUs=0, preUs=0, rotateUs=0;
};
struct Plan {
    // Retained only for identity comparison. Always use the live member array.
    std::vector<CCObject*> members;
    std::vector<unsigned char> flags;
    bool eligible=false, split=false;
    Tune tune;
    sched::Feedback control;
    bool prepare(const void* core, CCObject** objects, size_t n, bool parallel, sched::Distinct* distinct) {
        if (members.size()==n && !std::memcmp(members.data(),objects,n*sizeof(*objects)))
            return eligible;
        members.assign(objects,objects+n);
        flags.resize(n);
        eligible=motion_plan(core,reinterpret_cast<Ptr const*>(objects),n,flags.data());
        split=false; tune={};control={};
        if (parallel && eligible && n>=MinSplit) {
            if(distinct){split=distinct->check(objects,n);return eligible;}
            auto sorted=members;
            std::sort(sorted.begin(), sorted.end(), std::less<CCObject*>{});
            split=std::adjacent_find(sorted.begin(), sorted.end())==sorted.end();
        }
        return eligible;
    }
};
struct Session {
    Pool* pool=nullptr;
    bool tsii=false,ending=false,inspect=false;
    bool adaptive=false,draining=false,schedule=false;
    ReserveQueue reserve;
    sched::Pressure pressure;
    sched::Distinct distinct;
    sched::Feedback display;

    struct Pulse { int step;size_t n,workers,assisted,cross; double plan,parallel,wait,commit; };
    std::vector<Pulse> spikes;
    std::vector<Ptr> pending;
    std::vector<uint32_t> counts;
    PlayLayer* layer = nullptr;
    const void* core = nullptr;
    bool enabled = false, report = false, bench = false;
    Clock::time_point last{};
    Frame frame;
    std::vector<Frame> rows;
    std::unordered_map<CCArray*, Plan> plans;
    std::ofstream checks, images, moves;
    video::Render gfx;
    warm::Budget budget;
    warm::Stages stages;
    bool legacy=false,compare=false,old=false,flatAllowed=false;
    size_t phase=0;
    double measuredPre=0;
    struct Visibility {int step,n; unsigned plan,grid,body;double pre,total;};
    std::vector<Visibility> costs;
    bool visual=false;
    struct Query {GLuint id[3]{};size_t row=0;bool alive=false,count=false;};
    Query queue[32]{};
    Query* current=nullptr;
    size_t next=0;
    void resolve(Query& q,bool force){
        if(!q.alive||q.row>=rows.size())return;
        GLint done=0;
        if(!force){glGetQueryObjectiv(q.id[1],GL_QUERY_RESULT_AVAILABLE,&done);if(!done)return;}
        GLuint64 a=0,b=0,c=0;
        glGetQueryObjectui64v(q.id[0],GL_QUERY_RESULT,&a);
        glGetQueryObjectui64v(q.id[1],GL_QUERY_RESULT,&b);
        rows[q.row].gpu=double(b-a)/1000.;
        if(q.count){glGetQueryObjectui64v(q.id[2],GL_QUERY_RESULT,&c);rows[q.row].samples=c;}
        q.alive=false;
    }
    void startGpu(){
        if(!bench||verify||!queue[0].id[0]||rows.size()%4||last==Clock::time_point{})return;
        auto& q=queue[next++%32];
        resolve(q,false);
        if(q.alive)return;
        current=&q;q.row=rows.size();q.count=false;
        if(rows.size()%8==0){
            GLint active=0;glGetQueryiv(GL_SAMPLES_PASSED,GL_CURRENT_QUERY,&active);
            if(!active){glBeginQuery(GL_SAMPLES_PASSED,q.id[2]);q.count=true;}
        }
        glQueryCounter(q.id[0],GL_TIMESTAMP);
    }
    void endGpu(){
        if(!current)return;
        if(current->count)glEndQuery(GL_SAMPLES_PASSED);
        glQueryCounter(current->id[1],GL_TIMESTAMP);
        current->alive=true;current=nullptr;
    }
    bool prefetch=false, verify=false, lazy=false;
    deferred::Batch batch;

    size_t synced=0,rotated=0,particles=0,special=0,checkpoints=0;
    uint64_t animationHash=14695981039346656037ull;
    std::ofstream animations;
    void animation(EnhancedGameObject* o, int kind, float dt, int frameIndex) {
        auto mix=[&](uint64_t v){animationHash=(animationHash^v)*1099511628211ull;};
        mix(kind); mix(o->m_objectID); mix(std::bit_cast<uint32_t>(dt)); mix(frameIndex);
        mix(std::bit_cast<uint64_t>(o->m_positionX)); mix(std::bit_cast<uint64_t>(o->m_positionY));
        mix(std::bit_cast<uint32_t>(o->m_rotationAngle));
        mix(std::bit_cast<uint32_t>(o->m_frameTime));
        mix(std::bit_cast<uint32_t>(o->m_rotationXOffset));
        if(kind==1) ++synced;
        else if(kind==2) ++rotated;
        else if(kind==3) ++particles;
        else if(kind==4) ++special;
        else ++checkpoints;
    }
    std::ofstream visibleChecks;
    size_t render = 0;
    size_t peak = 0;
    void begin(PlayLayer* p, Pool& helpers) {
        pool=&helpers;
        layer=p;
        plans.clear();
        budget={};next=0;current=nullptr;visual=false;
        auto rev=p->m_level?deferred::identify(p->m_level->m_levelString):deferred::Revision::Other;
        bool locked=rev!=deferred::Revision::Other;
        stages={};phase=0;compare=false;legacy=rev==deferred::Revision::Nullscapes;
        costs.clear();
        // Classic uses its original defaults. Only the renderer choice is configurable.
        enabled=true;
        prefetch=true;
        bool alpha=false;
        bool reduce=false;
        peak=0; verify=false;
        synced=rotated=particles=special=checkpoints=0; animationHash=14695981039346656037ull;
        batch={};
        report = false;
        auto name = std::filesystem::path(getExecutable()).filename();
        bench = name == L"GDRouteUITest.exe";
        if (bench) {
            std::string mode;
            std::ifstream("motion-mode.txt") >> mode;
            verify = mode.starts_with("verify-");
            if (verify) {
                mode.erase(0, 7);
                render = 0;
                animations.open("animations.csv",std::ios::trunc);
                moves.open("moves.csv", std::ios::trunc);
                visibleChecks.open("visibility.csv",std::ios::trunc);
                images.open("frames.csv", std::ios::trunc);
            }
            inspect=mode=="native";
            enabled=mode!="native";
            prefetch=enabled && mode!="motion";
            legacy=mode=="port" || legacy;
            compare=mode=="compare";
            alpha=mode=="exact" || mode=="port" || compare;
            reduce=mode=="boost";
            visual=reduce;
            if(!verify)costs.reserve(26000);
            report=true;
            checks.open("motion-checks.csv",std::ios::trunc);
            if(!verify && GLEW_VERSION_3_3)for(auto& s:queue)glGenQueries(3,s.id);
        }
        tsii=rev==deferred::Revision::ThinkingSpaceII;
        ending=tsii;
        enabled=enabled && locked;
        prefetch=prefetch && locked;
        flatAllowed=rev==deferred::Revision::Andromeda;
        adaptive=enabled;
        lazy=enabled && rev==deferred::Revision::Nullscapes;
        schedule=enabled;
        if(adaptive)pool->prepare();
        reserve={};pressure={};display={};spikes.clear();
        if(schedule){
            distinct.reserve();
            pending.reserve(32768);counts.reserve(256);
            plans.reserve(128);
        }
        gfx.configure(alpha && locked && !reduce,reduce && locked,bench);
        core = motion_core();
        last = {};
        frame = {};
        rows.clear();
        if (report) rows.reserve(32000);
    }
    static void seedFrame(unsigned index) {
        // Control the known seeds. Engine subsystems can still vary at startup.
        // Only called on the isolated fixed-step verification desktop.
        unsigned seed = 271828183u + 2654435761u * index;
        std::srand(seed);
        GameToolbox::fast_srand(seed);
    }
    static std::wstring getExecutable() {
        wchar_t name[1024]{};
        auto length = GetModuleFileNameW(nullptr, name, 1024);
        return std::wstring(name, length);
    }
    void sample() {
        if (!report || !layer || layer->m_isPaused || !layer->m_player1 || !layer->isRunning()) {
            last = {};
            frame = {};
            return;
        }
        auto now = Clock::now();
        if (last != Clock::time_point{} && rows.size() < 240000) {
            frame.percent = layer->getCurrentPercent();
            frame.ms = std::chrono::duration<double,std::milli>(now-last).count();
            if(bench) frame.cpu=GetCurrentProcessorNumber();
            if(bench) frame.time=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            rows.push_back(frame);
        }
        last = now;
        frame = {};
    }
    void finish() {
        if (batch.active && verify) {
            // Independent raw world-coordinate check after the real final flush.
            batch.publish();
            size_t inspected=0, invalid=0;
            for(size_t i=0;i<batch.members.size();i++) if(batch.pending(i)) {
                auto* o=static_cast<GameObject*>(batch.members[i]);
                ++inspected;
                if(o->m_positionX!=batch.x(i) || o->m_positionY!=batch.y(i)
                    || deferred::cell(o->m_positionX,layer->m_sectionXFactor)!=o->m_outerSectionIndex
                    || deferred::cell(o->m_positionY,layer->m_sectionYFactor)!=o->m_middleSectionIndex)
                    ++invalid;
            }
            std::ofstream("published.csv")<<inspected<<','<<invalid<<'\n';
        }
        batch.publish();
        batch={};
        gfx.close();
        if(bench && !costs.empty()){
            std::ofstream out("display.csv");
            out<<"step,active,method,grid,body,pre_us,vis_us\n";
            for(auto const& x:costs)out<<x.step<<','<<x.n<<','<<x.plan<<','<<x.grid<<','<<x.body<<','<<x.pre<<','<<x.total<<'\n';
        }
        for(auto& s:queue)if(s.id[0]){resolve(s,true);glDeleteQueries(3,s.id);s={};}
        if(animations.is_open())animations.close();
        if (moves.is_open()) moves.close();
        if (visibleChecks.is_open()) visibleChecks.close();
        if (images.is_open()) images.close();
        if (checks.is_open()) checks.close();
        if (report && !rows.empty()) {
            std::vector<double> times;
            times.reserve(rows.size());
            double ms = 0, move = 0;
            size_t total = 0, fast = 0;
            if (bench) {
                std::ofstream out("motion.csv");
                out << "percent,ms,move_us,objects,fast,sections,ticks,visits,grid,rotations,game_us,vis_us,pre_us,rotate_us,lazy,animated,cpu,gridWarm,frontWarm,fullWarm,draw_us,gpu_us,samples,copies,cuts,epoch_ms\n";
                for (auto& r : rows)
                    out << r.percent << ',' << r.ms << ',' << r.moveUs << ',' << r.objects
                        << ',' << r.fast << ',' << r.sections << ',' << r.ticks
                        << ',' << r.visits << ',' << r.grid << ',' << r.rotations << ',' << r.gameUs
                        << ',' << r.visUs << ',' << r.preUs << ',' << r.rotateUs << ',' << r.lazy << ',' << r.animated << ',' << r.cpu << ',' << r.gridWarm << ',' << r.frontWarm << ',' << r.fullWarm
                        << ',' << r.drawUs << ',' << r.gpu << ',' << r.samples << ',' << r.copies << ',' << r.cuts << ',' << r.time << '\n';
            }
            for (auto& r : rows) {
                ms += r.ms; move += r.moveUs; total += r.objects; fast += r.fast;
                times.push_back(r.ms);
            }
            auto at = times.begin() + times.size()*99/100;
            std::nth_element(times.begin(), at, times.end());
            log::info("Rust Motion {} | {} frames, {:.1f} FPS, p99 {:.3f} ms, large moves {:.1f} us/frame, fast {}/{}",
                lazy ? "adaptive" : prefetch ? "warm" : enabled ? "Rust" : "native", times.size(), 1000.*times.size()/ms, *at,
                move/times.size(), fast, total);
        }
        if(bench && schedule){
            reserve.save();
            std::ofstream times("jobs.csv");
            times<<"step,n,helpers,assisted,cross,plan_us,compute_us,wait_us,commit_us\n";
            for(auto& p:spikes)times<<p.step<<','<<p.n<<','<<p.workers<<','<<p.assisted<<','<<p.cross<<','<<p.plan<<','<<p.parallel<<','<<p.wait<<','<<p.commit<<'\n';
            std::ofstream("display-jobs.txt")<<display.selected[0]<<','<<display.selected[1]<<','<<display.selected[2]<<','<<display.borrowed<<','<<display.waitUs<<'\n';
        }
        if(adaptive && pool && bench) {
            std::ofstream out("policies.csv");
            auto const& t=pool->topo;
            out<<"cores,l2,l3,chunk,n,workers,ahead,calls,helped,us,ewma,dev\n";
            for(auto const& pair:plans) {
                auto const& plan=pair.second;
                for(size_t i=0;i<7;++i) {
                    auto& r=plan.tune.record[i];
                    if(r.calls)out<<t.cores<<','<<t.l2<<','<<t.l3<<','<<t.chunk<<','<<plan.members.size()
                        <<','<<options[i].workers<<','<<options[i].ahead<<','<<r.calls<<','<<r.helped
                        <<','<<r.us<<','<<r.mean<<','<<r.dev<<'\n';
                }
            }
        }
        pool=nullptr;
        layer = nullptr;
        plans.clear();
        rows.clear();
    }
} run;

// Private, fixed-step verification only. Do not read graphics memory in timing runs.
void hashMotionFramebuffer() {
    GLint vp[4]{};
    glGetIntegerv(GL_VIEWPORT, vp);
    int w = vp[2], h = vp[3];
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return;
    static std::vector<unsigned> pixels;
    pixels.resize(size_t(w)*h);
    glReadPixels(vp[0],vp[1],w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    __m128i a = _mm_set1_epi32(17), b = _mm_set1_epi32(23);
    size_t i = 0;
    for (; i+4 <= pixels.size(); i+=4) {
        auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pixels.data()+i));
        a = _mm_add_epi32(_mm_xor_si128(a,v), _mm_slli_epi32(a,5));
        b = _mm_add_epi32(_mm_xor_si128(b,a), _mm_slli_epi32(b,13));
    }
    uint64_t words[4];
    _mm_storeu_si128(reinterpret_cast<__m128i*>(words),a);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(words+2),b);
    for (;i<pixels.size();++i) words[0] = words[0]*1099511628211ull ^ pixels[i];
    // Keep the startup RNG and particle timing free of large synchronous
    // capture writes. The checksums still cover every frame from frame zero.
    if(run.visual && run.render>=360 && (run.render%120==0 || (run.render>=400 && run.render<=760 && run.render%20==0))){
        std::ofstream out("view-"+std::to_string(run.render)+".rgb",std::ios::binary);
        out.write(reinterpret_cast<char*>(pixels.data()),pixels.size()*sizeof(unsigned));
    }
    run.images << run.render++ << ',' << run.layer->m_gameState.m_currentProgress << ',' << w << ',' << h;
    for (auto v:words) run.images << ',' << v;
    run.images << '\n';
}

double elapsedUs(Clock::time_point start) {
    return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}

// Read-only checksum of the entire active list immediately after the
// visibility pass, sampled only by the isolated fixed-step verifier.
void auditVisible(GJBaseGameLayer& g) {
    const int n=g.m_activeObjectsCount;
    if (run.batch.active && g.m_topSectionIndex>=int(run.batch.bottom*g.m_sectionYFactor)) {
        run.visibleChecks<<"unsafe remote grid overlap\n";
        return;
    }
    if (n<0 || size_t(n)>g.m_activeObjects.size()) {
        run.visibleChecks<<"invalid\n";
        return;
    }
    uint64_t hash=14695981039346656037ull;
    auto add=[&](uint64_t x){ hash=(hash^x)*1099511628211ull; };
    for (int i=0;i<n;++i) {
        auto obj=g.m_activeObjects[i];
        if (!obj) { add(UINT64_MAX); continue; }
        add(obj->m_objectID);
        add(std::bit_cast<uint64_t>(obj->m_positionX));
        add(std::bit_cast<uint64_t>(obj->m_positionY));
        add(std::bit_cast<uint32_t>(obj->m_rotationXOffset));
        add(std::bit_cast<uint32_t>(obj->m_rotationYOffset));
        add(std::bit_cast<uint32_t>(obj->m_scaleX));
        add(std::bit_cast<uint32_t>(obj->m_scaleY));
        add(std::bit_cast<uint32_t>(obj->m_opacityMod));
        add(std::bit_cast<uint32_t>(obj->m_opacityMod2));
        add(obj->m_isGroupDisabled);
        add(obj->m_isInvisible);
    }
    run.animations<<g.m_gameState.m_currentProgress<<','<<run.synced<<','<<run.rotated<<','<<run.particles<<','<<run.special<<','<<run.checkpoints<<','<<run.animationHash<<'\n';
    run.synced=run.rotated=run.particles=run.special=run.checkpoints=0; run.animationHash=14695981039346656037ull;
    run.visibleChecks<<g.m_gameState.m_currentProgress<<','<<n<<','<<hash<<'\n';
}

void audit(GameObject** list, size_t count, CCArray* owner) {
    uint64_t hash = 14695981039346656037ull;
    auto mix = [&](uint64_t v) { hash = (hash ^ v)*1099511628211ull; };
    size_t optimized = 0, decor = 0;
    for (size_t i=0; i<count; ++i) {
        auto obj = list[i];
        mix(obj->m_objectID);
        // Compare the logical transform for deferred objects. The visible
        // list, animation callbacks and framebuffer above are always physical.
        const auto& batch=run.batch;
        bool pending=batch.active && owner==batch.owner && batch.pending(i);
        mix(std::bit_cast<uint64_t>(pending?batch.x(i):obj->m_positionX));
        mix(std::bit_cast<uint64_t>(pending?batch.y(i):obj->m_positionY));
        mix(obj->m_outerSectionIndex);
        mix(obj->m_middleSectionIndex);
        mix(pending||obj->m_isObjectPosDirty);
        mix(pending||obj->m_isUnmodifiedPosDirty);
        if (run.verify) {
            mix(std::bit_cast<uint32_t>(obj->m_rotationXOffset));
            mix(std::bit_cast<uint32_t>(obj->m_rotationYOffset));
            mix(std::bit_cast<uint32_t>(obj->m_scaleX));
            mix(std::bit_cast<uint32_t>(obj->m_scaleY));
            mix(std::bit_cast<uint32_t>(obj->m_opacityMod));
            mix(std::bit_cast<uint32_t>(obj->m_opacityMod2));
            mix(obj->m_isGroupDisabled);
            mix(obj->m_isInvisible);
        }
        optimized += obj->m_isDecoration2;
        decor += int(obj->m_objectType) == 7;
    }
    run.checks << count << ',' << optimized << ',' << decor << ',' << hash << '\n';
}
}

// Native animation calls stay in the original order and retain the original clock.
class $modify(MotionAnimation, EnhancedGameObject) {
    void updateSyncedAnimation(float time,int frameIndex) {
        EnhancedGameObject::updateSyncedAnimation(time,frameIndex);
        if(run.layer && run.verify)run.animation(this,1,time,frameIndex);
    }
    void updateRotateAction(float dt) {
        EnhancedGameObject::updateRotateAction(dt);
        if(run.layer && run.verify)run.animation(this,2,dt,0);
    }
};

class $modify(TrackParticleGameObject, ParticleGameObject) {
    void updateSyncedAnimation(float time,int frameIndex) {
        ParticleGameObject::updateSyncedAnimation(time,frameIndex);
        if(run.layer && run.verify)run.animation(this,3,time,frameIndex);
    }
};

class $modify(TrackSpecialAnimGameObject, SpecialAnimGameObject) {
    void updateSyncedAnimation(float time,int frameIndex) {
        SpecialAnimGameObject::updateSyncedAnimation(time,frameIndex);
        if(run.layer && run.verify)run.animation(this,4,time,frameIndex);
    }
};

class $modify(TrackCheckpointGameObject, CheckpointGameObject) {
    void updateSyncedAnimation(float time,int frameIndex) {
        CheckpointGameObject::updateSyncedAnimation(time,frameIndex);
        if(run.layer && run.verify)run.animation(this,5,time,frameIndex);
    }
};

#include "paint_check.hpp"
#include "ending.hpp"
#include "activation.hpp"

class $modify(MotionLevel, PlayLayer) {
    struct Fields { Pool pool; };
    void updateVisibility(float dt) {
        if(rm::world.owner==this){
            PlayLayer::updateVisibility(dt);
            if(!rm::world.tried && m_gameState.m_currentProgress>0){
                rm::world.tried=true;
                rm::world.ready=rm::world.build();
            }
            return;
        }
        bool timed=run.bench && run.layer==static_cast<GJBaseGameLayer*>(this);

        bool tune=run.layer==this && run.prefetch && !(run.tsii && m_activeObjectsCount>=12000);
        auto start=timed||tune?Clock::now():Clock::time_point{};
        if(run.layer==this && run.batch.active && !deferred::camera(*this))run.batch.publish();
        run.old=run.legacy || (run.compare && ((run.phase&3u)==0 || (run.phase&3u)==3));
        if(tune){
            if(run.old)run.budget.choose(m_activeObjectsCount);
            else run.stages.start(m_activeObjectsCount);
        }
        run.measuredPre=0.;

        PlayLayer::updateVisibility(dt);

        if(run.layer==this)ahead.count=0;
        if(run.layer==this && run.ending)lastPass.finish(*this,run.verify);
        double us=timed||tune?elapsedUs(start):0;
        if(tune){
            if(run.old)run.budget.finish(m_activeObjectsCount,us);
            else run.stages.finish(us);
        }
        if(timed){
            run.frame.visUs+=us;
            if(!run.verify && run.costs.size()<120000){
                auto plan=tune?(run.old?1u:2u):0u;
                auto v=run.budget.policy;
                unsigned grid=plan==1?(v==1 || v==3):plan==2?run.stages.grid:0;
                unsigned body=plan==1?(v==2?1u:v==3?2u:0u):plan==2?run.stages.body:0;
                run.costs.push_back({int(m_gameState.m_currentProgress),m_activeObjectsCount,plan,grid,body,run.measuredPre,us});
                ++run.phase;
            }
        }
        if (timed && run.verify) auditVisible(*this);
    }
    static void onModify(auto& self) {
        // A private replay may consume levelComplete without forwarding it.
        (void) self.setHookPriority("PlayLayer::levelComplete", Priority::First);
    }
    bool init(GJGameLevel* level, bool skip) {
        if (std::filesystem::path(Session::getExecutable()).filename() == L"GDRouteUITest.exe") {
            std::string mode;
            std::ifstream("motion-mode.txt") >> mode;
            if (mode.starts_with("verify-")) Session::seedFrame(0);
        }
        if (!PlayLayer::init(level,skip)) return false;
        ahead.reset();lastPass.reset();
        if(run.layer)run.finish();
        rm::world.close();
        // Choose a single owner for the lifetime of this play layer.
        bool beta=Mod::get()->getSettingValue<bool>("beta");
        if(beta){
            rm::world.open(this);
            if(rm::world.owner!=this)log::warn("Beta inactive while Bismuth is loaded");
            else log::info("Beta selected");
            return true;
        }
        log::info("Classic selected");
        run.begin(this,m_fields->pool);
        if(run.layer==this && run.schedule && run.ending)lastPass.attach(run.pool,run.display,run.pressure);
        return true;
    }
    void resetLevel() {
        if(rm::world.owner==this){
            rm::world.close();
            PlayLayer::resetLevel();
            rm::world.open(this);
            return;
        }
        bool active = run.layer == this;
        if (active) { ahead.reset();lastPass.reset();run.finish(); }
        PlayLayer::resetLevel();
        if (active) run.begin(this,m_fields->pool);
        if(run.layer==this && run.schedule && run.ending)lastPass.attach(run.pool,run.display,run.pressure);
    }
    void levelComplete() {
        if (run.layer == this) { if(run.bench)std::ofstream("end-counters.txt")<<lastPass.frames<<","<<lastPass.hits;ahead.reset();lastPass.reset();run.finish(); }
        PlayLayer::levelComplete();
    }
    void onExit() {
        if(rm::world.owner==this)rm::world.close();
        if (run.layer == this) { ahead.reset();lastPass.reset();run.finish(); }
        PlayLayer::onExit();
    }
};

class $modify(MotionUpdate, GJBaseGameLayer) {
    void visit() {
        if(rm::world.owner==static_cast<GJBaseGameLayer*>(this)){
            if(!rm::world.ready||rm::world.visiting)return GJBaseGameLayer::visit();
            rm::world.begin();
            GJBaseGameLayer::visit();
            rm::world.end();
            return;
        }
        if(run.layer!=static_cast<GJBaseGameLayer*>(this))return GJBaseGameLayer::visit();
        auto& gfx=run.gfx;
        auto before=gfx.copies,tests=gfx.tests;
        gfx.performing=!run.layer->m_isPaused && !run.layer->m_isPracticeMode && run.layer->isRunning();
        run.startGpu();
        auto start=run.bench?Clock::now():Clock::time_point{};
        GJBaseGameLayer::visit();
        if(run.bench)run.frame.drawUs+=elapsedUs(start);
        run.endGpu();
        if(run.tsii && run.schedule && run.layer){run.reserve.tick(*run.layer);ahead.prime(*run.layer);}
        gfx.performing=false;
        run.frame.copies+=gfx.copies-before;
        run.frame.cuts+=gfx.tests-tests;
        // Sample the completed play-layer render without modifying the window
        // implementation during startup. Only the private verifier reads pixels.
        if (run.layer == static_cast<GJBaseGameLayer*>(this) && isRunning()) {
            if (run.verify) { paint.capture(run.layer,run.render);hashMotionFramebuffer(); }
            run.sample();
        }
    }
    void processRotationActions() {
        bool timed=run.bench && run.layer==static_cast<GJBaseGameLayer*>(this);
        auto start=timed?Clock::now():Clock::time_point{};
        GJBaseGameLayer::processRotationActions();
        if (timed) {
            ++run.frame.rotations;
            run.frame.rotateUs+=elapsedUs(start);
        }
    }
    void preUpdateVisibility(float dt) {
        if(rm::world.owner==static_cast<GJBaseGameLayer*>(this)){
            if(!rm::world.ready)return GJBaseGameLayer::preUpdateVisibility(dt);
            rm::world.grid.enter(*this,rm::world.members);
            GJBaseGameLayer::preUpdateVisibility(dt);
            rm::world.filter(*this);
            return;
        }
        bool active=run.layer==static_cast<GJBaseGameLayer*>(this);
        bool timed=run.bench && active;
        bool tune=active && run.prefetch && !(run.tsii && m_activeObjectsCount>=12000);
        unsigned mode=tune && run.old && run.budget.active?run.budget.policy:0;
        auto start=timed||tune?Clock::now():Clock::time_point{};
        auto grid=tune && !run.old?run.stages.sections(*this):((mode==1||mode==3)?warm::oldGrid(*this):0);
        GJBaseGameLayer::preUpdateVisibility(dt);
        // End section timing before starting display batching.
        const double pre=timed||tune?elapsedUs(start):0.;
        if(active && run.schedule && run.tsii)ahead.begin(*this);
        if(active && run.ending)lastPass.start(*this,!run.inspect,run.verify);
        if(!tune && !timed)return;
        run.measuredPre=pre;
        unsigned body=0;
        if(tune && !run.old){
            run.stages.startBody(m_activeObjectsCount,pre);
            body=run.tsii && m_activeObjectsCount>=12000 ? 0 : run.stages.body;
        }else if(tune)body=mode==2?1:mode==3?2:0;
        warm::prepare(*this,body);
        if(timed){
            run.frame.gridWarm+=grid>0 && !body;
            run.frame.frontWarm+=body==1;
            run.frame.fullWarm+=body>=2;
            ++run.frame.ticks;
            run.frame.visits+=std::max(0,m_activeObjectsCount);
            run.frame.grid+=grid;
            run.frame.preUs+=pre;
        }
    }
    void update(float dt) {
        bool timed=run.bench && run.layer==static_cast<GJBaseGameLayer*>(this);
        auto start=timed?Clock::now():Clock::time_point{};
        GJBaseGameLayer::update(dt);
        if (timed) run.frame.gameUs+=elapsedUs(start);
    }
    void moveObjects(CCArray* objects, double dx, double dy, bool lockY) {
        if(rm::world.owner==static_cast<GJBaseGameLayer*>(this)){
            if(rm::world.ready)objects=rm::world.motion.translate(objects);
            return GJBaseGameLayer::moveObjects(objects,dx,dy,lockY);
        }
        if (static_cast<GJBaseGameLayer*>(this) != run.layer || !objects || !objects->data || objects->data->num < 128
            || (!run.enabled && !run.report)) {
            if(run.batch.active && run.layer==static_cast<GJBaseGameLayer*>(this))
                run.batch.beforeMove(objects);
            GJBaseGameLayer::moveObjects(objects, dx, dy, lockY);
            return;
        }
        auto count = objects->data->num;
        auto list = objects->data->arr;
        auto before = run.report ? Clock::now() : Clock::time_point{};
        if(run.batch.active) run.batch.beforeMove(objects);
        // On the 2.2091 Windows build moveObjects never reads the fifth
        // parameter. The caller does not initialize its stack slot either.
        if (run.bench && count > run.peak) {
            run.peak = count;
            auto obj = static_cast<GameObject*>(list[0]);
            log::info("Batch {} first {} opt {} type {} fx {} fy {}", count,
                obj->m_objectID, obj->m_isDecoration2, int(obj->m_objectType), m_sectionXFactor, m_sectionYFactor);
        }
        size_t moved = 0;
        if (run.enabled && !run.draining && list && count <= 1000000 && (m_sectionYFactor!=0.f || run.flatAllowed)) {
            auto& plan = run.plans[objects];
            auto watch=run.bench && count>=8192;
            if (plan.prepare(run.core,list,count,run.adaptive,run.schedule?&run.distinct:nullptr)) {
                auto ptrs = reinterpret_cast<Ptr const*>(list);
                if(run.lazy && m_optimizedGroups.size()>deferred::group && m_optimizedGroups[deferred::group]==objects)
                    moved=run.batch.apply(*this,objects,list,count,plan.flags.data(),dx,dy,
                        run.frame);
                if(!moved) {
                    const bool tune=plan.split && run.pool && run.pool->count;
                    const bool dynamic=tune && run.schedule && count>=3072;
                    const bool surge=std::abs(dx)>24 || std::abs(dy)>24 ||
                        (!plan.control.selected[0] && !plan.control.selected[1] && !plan.control.selected[2]);
                    size_t id=0;
                    if(dynamic) {
                        auto cap=run.pressure.capacity(run.pool->count,run.pool->topo.cores,Clock::now());
                        auto workers=plan.control.choose(cap,count,surge);
                        id=workers==2?5:workers==1?2:0;
                    }else if(tune)id=plan.tune.choose(run.pool->count,count);
                    double wait=0,spent=0;
                    double planning=watch?elapsedUs(before):0;
                    auto policy=options[id];
                    auto start=tune?Clock::now():Clock::time_point{};
                    size_t helped=0;
                    if(policy.workers) {
                        const auto chunk=run.pool->topo.chunk;
                        run.pending.resize(count);
                        run.counts.resize((count+chunk-1)/chunk);
                        if(motion_begin(count,dx,dy,m_sectionXFactor,m_sectionYFactor,&m_movedCount)) {
                            Job job{ptrs,plan.flags.data(),count,dx,dy,m_sectionXFactor,m_sectionYFactor,
                                run.pending.data(),run.counts.data(),chunk,policy.ahead};
                            helped=run.pool->dispatch(job,policy.workers,dynamic?&wait:nullptr);
                            if(dynamic || watch)spent=elapsedUs(start);
                            moved=1;
                            run.draining=true;
                            for(size_t i=0;i<run.counts.size();++i) {
                                moved+=run.counts[i];
                                auto queued=run.pending.data()+i*chunk;
                                for(size_t j=0;j<run.counts[i];++j){
                                    if(dynamic && j+12<run.counts[i]){
                                        auto next=reinterpret_cast<char const*>(queued[j+12]);
                                        _mm_prefetch(next+0x278,_MM_HINT_T0);
                                        _mm_prefetch(next+0x3b8,_MM_HINT_T0);
                                    }
                                    updateSection(this,queued[j]);
                                }
                            }
                            run.draining=false;
                        }
                    } else {
                        moved=motion_apply(this,ptrs,count,plan.flags.data(),dx,dy,
                            m_sectionXFactor,m_sectionYFactor,&m_movedCount,updateSection);
                    }
                    if(tune){
                        auto total=elapsedUs(start);
                        if(dynamic)plan.control.record(policy.workers,count,spent?spent:total,helped,wait,surge);
                        plan.tune.observe(id,total,helped);
                        if(watch && run.spikes.size()<4000)run.spikes.push_back({int(m_gameState.m_currentProgress),count,
                            policy.workers,helped,moved?moved-1:0,planning,spent?spent:total,wait,spent?total-spent:0.});
                    }
                }
            }
        }
        if (moved) updateDisabledObjectsLastPos(objects);
        else GJBaseGameLayer::moveObjects(objects,dx,dy,lockY);
        if (run.report) {
            run.frame.moveUs += std::chrono::duration<double,std::micro>(Clock::now()-before).count();
            run.frame.objects += count;
            if (moved) {
                run.frame.fast += count;
                run.frame.sections += moved - 1;
            }
            if (run.verify)
                run.moves << m_gameState.m_currentProgress << ',' << count << ',' << dx << ',' << dy << '\n';
            if (run.bench && run.checks.is_open() && (run.verify || m_gameState.m_currentProgress % 97 == 0)) {
                audit(reinterpret_cast<GameObject**>(list), count, objects);
            }
        }
    }
};

class $modify(MotionShader,ShaderLayer) {
    void visit(){
        auto& gfx=run.gfx;
        if(!gfx.performing || !gfx.reduce || gfx.inShader || !run.layer || run.layer->m_shaderLayer!=this)return ShaderLayer::visit();
        gfx.expected=m_renderTexture;
        gfx.inShader=true;
        ShaderLayer::visit();
        if(gfx.active)gfx.resolve();
        gfx.inShader=false;gfx.expected=nullptr;
    }
};
class $modify(MotionTexture, CCRenderTexture) {
    void begin(){CCRenderTexture::begin();run.gfx.begin(this);}
    void end(){run.gfx.end(this);CCRenderTexture::end();}
};
class $modify(MotionSprites,CCSpriteBatchNode) {
    void visit(){
        if(rm::world.visiting && m_bVisible && rm::world.indices.contains(this)){
            kmGLPushMatrix();
            transform();
            rm::world.render(this);
            kmGLPopMatrix();
        }
        CCSpriteBatchNode::visit();
    }
    void draw(){
        auto& gfx=run.gfx;auto p=run.layer;

        if(!gfx.alpha || !gfx.performing || !p)return CCSpriteBatchNode::draw();
        int old=gfx.batch;
        gfx.batch=this==p->m_gameLayerB3 ? 1 :
            (this==p->m_gameBlendingLayerT2 || this==p->m_gameBlendingLayerT3 || this==p->m_gameBlendingLayerB3) ? 2 : 0;
        CCSpriteBatchNode::draw();
        gfx.batch=old;
    }
};
class $modify(MotionAtlas,CCTextureAtlas){
    void drawNumberOfQuads(unsigned n,unsigned start){
        if(!run.gfx.batch)return CCTextureAtlas::drawNumberOfQuads(n,start);
        run.gfx.sprites(this,n,start,[&]{CCTextureAtlas::drawNumberOfQuads(n,start);});
    }
};
class $modify(MotionClock, CCScheduler) {
    static void onModify(auto& self) {
        (void) self.setHookPriority("cocos2d::CCScheduler::update", Priority::First);
    }
    void update(float dt) {
        if (run.layer && run.verify && run.layer->isRunning()) {
            Session::seedFrame(static_cast<unsigned>(run.render+1));
            run.layer->m_randomSeed = 271828183u + 2654435761u * static_cast<unsigned>(run.render+1);
            dt = 1.f/60.f;
        }
        CCScheduler::update(dt);
    }
};
