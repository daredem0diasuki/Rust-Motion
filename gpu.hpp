#pragma once
#include "shaders.hpp"
namespace rm {
struct Key { unsigned layer; int z,order; unsigned first,count; };
struct Span { unsigned start,count; };
struct Point { float x,y,u,v; };
struct Quad {
    Point p[4];
    float x,y,ex,ey;
    unsigned channel=~0u,pose=~0u,extra[2]{};
};
struct State { float x,y,z,w; };
struct Row { unsigned lane[4]; };
static_assert(sizeof(Row)==16);
struct Descriptor { float x,y,ex,ey; unsigned channel,pose,pad[2]; };
static_assert(sizeof(Descriptor)==32 && offsetof(Quad,x)==64);
static_assert(sizeof(Key)==20 && sizeof(Span)==8 && sizeof(Quad)==96 && sizeof(State)==16);
extern "C" size_t rm_layout(Key*,size_t,unsigned*,size_t,Span*,size_t);

constexpr GLenum ssbo=0x90D2, binding=0x90D3, offset=0x90D4, extent=0x90D5;
constexpr GLenum indirect=0x8F3F,indirectBinding=0x8F43;
struct Bindings {
    GLint global=0,ids[5]{},previous=0;
    GLint64 start[5]{},size[5]{};
    void save(){
        glGetIntegerv(binding,&global);
        glGetIntegerv(indirectBinding,&previous);
        for(GLuint i=0;i<5;i++){
            glGetIntegeri_v(binding,i,&ids[i]);
            if(ids[i]){
                glGetInteger64i_v(offset,i,&start[i]);
                glGetInteger64i_v(extent,i,&size[i]);
            }
        }
    }
    void restore(){
        for(GLuint i=0;i<5;i++){
            if(ids[i]&&size[i])glBindBufferRange(ssbo,i,ids[i],start[i],size[i]);
            else glBindBufferBase(ssbo,i,ids[i]);
        }
        glBindBuffer(ssbo,global);
        glBindBuffer(indirect,previous);
    }
};
inline kmMat4 currentTransform(){
    kmMat4 p,m,out;
    kmGLGetMatrix(KM_GL_PROJECTION,&p);
    kmGLGetMatrix(KM_GL_MODELVIEW,&m);
    kmMat4Multiply(&out,&p,&m);
    return out;
}
struct Pipeline {
    using Compute=void(APIENTRY*)(GLuint,GLuint,GLuint);
    using Barrier=void(APIENTRY*)(GLbitfield);
    using Submit=void(APIENTRY*)(GLenum,GLenum,const void*,GLsizei,GLsizei);
    Compute dispatch=nullptr;
    Barrier barrier=nullptr;
    Submit multi=nullptr;
    using Allocate=void(APIENTRY*)(GLenum,GLsizeiptr,const void*,GLbitfield);
    struct Flight {
        GLuint buffers[3]{};
        void* ptr=nullptr;
        GLsync fence=nullptr;
        bool lost=false;
    };
    Flight ring[3]{},spill{},*usingSlot=nullptr;
    unsigned cursor=0,streamed=0,spills=0,misses=0;
    bool persistent=false;
    GLuint geometry=0,vertices=0,index=0,compute=0,draw=0,vao=0;
    GLint cproj=-1,vproj=-1;
    unsigned blocks=0,draws=0,passes=0,readback=0;
    uint64_t upload=0;
    Bindings saved;
    bool active=false;
    kmMat4 projection{};
    static GLuint shader(GLenum type,const char* head,const char* code){
        GLuint sh=glCreateShader(type);
        if(!sh)return 0;
        const char* lines[]={head,code};
        glShaderSource(sh,2,lines,nullptr);
        glCompileShader(sh);
        GLint ok=0;glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);
        if(!ok){
            char errors[1024]{};
            glGetShaderInfoLog(sh,sizeof(errors),nullptr,errors);
            log::error("Rust Motion shader {}",errors);
            glDeleteShader(sh);return 0;
        }
        return sh;
    }
    static GLuint link(GLuint a,GLuint b=0){
        GLuint p=glCreateProgram();
        if(p){
            glAttachShader(p,a);if(b)glAttachShader(p,b);
            glLinkProgram(p);
            GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
            if(!ok){
                char errors[1024]{};
                glGetProgramInfoLog(p,sizeof(errors),nullptr,errors);
                log::error("Rust Motion program {}",errors);
                glDeleteProgram(p);p=0;
            }
        }
        glDeleteShader(a);if(b)glDeleteShader(b);
        return p;
    }
    void release(Flight& s){
        if(s.fence)glDeleteSync(s.fence);
        if(s.buffers[0])glDeleteBuffers(3,s.buffers);
        s={};
    }
    void close(){
        if(vao)glDeleteVertexArrays(1,&vao);
        if(compute)glDeleteProgram(compute);
        if(draw)glDeleteProgram(draw);
        if(geometry)glDeleteBuffers(1,&geometry);
        if(vertices)glDeleteBuffers(1,&vertices);
        if(index)glDeleteBuffers(1,&index);
        for(auto& s:ring)release(s);
        release(spill);
        *this={};
    }
    bool init(std::vector<Quad> const& scene,size_t states,bool allowMapped){
        if(scene.empty() || scene.size()%256 || scene.size()>256*65535 || !states)return false;
        GLint major=0,minor=0;
        glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
        if(major<4||(major==4&&minor<3))return false;
        dispatch=reinterpret_cast<Compute>(wglGetProcAddress("glDispatchCompute"));
        barrier=reinterpret_cast<Barrier>(wglGetProcAddress("glMemoryBarrier"));
        multi=reinterpret_cast<Submit>(wglGetProcAddress("glMultiDrawElementsIndirect"));
        if(!dispatch||!barrier||!multi||!glBindBufferBase||!glGenVertexArrays)return false;
        GLint maxBlock=0;glGetIntegerv(0x90DE,&maxBlock);
        if(maxBlock<1 || size_t(maxBlock)<std::max(scene.size()*sizeof(Quad),states*sizeof(Row)))return false;
        GLint maxBindings=0,maxVertex=0;
        glGetIntegerv(0x90DD,&maxBindings);
        glGetIntegerv(0x90D6,&maxVertex);
        if(maxBindings<5||maxVertex<4)return false;
        auto cs=shader(0x91B9,layoutGL,computeGL);
        if(!cs||!(compute=link(cs)))return false;
        auto vs=shader(GL_VERTEX_SHADER,layoutGL,vertexGL);
        if(!vs)return false;
        auto fs=shader(GL_FRAGMENT_SHADER,"",fragmentGL);
        if(!fs){glDeleteShader(vs);return false;}
        draw=link(vs,fs);if(!draw)return false;
        cproj=glGetUniformLocation(compute,"world");
        vproj=glGetUniformLocation(draw,"world");
        glGenVertexArrays(1,&vao);
        glGenBuffers(1,&geometry);glGenBuffers(1,&vertices);glGenBuffers(1,&index);
        if(!vao||!geometry||!vertices||!index||cproj<0||vproj<0)return false;
        blocks=unsigned(scene.size()/256);
        std::vector<Descriptor> desc(scene.size());
        std::vector<std::array<Point,4>> corners(scene.size());
        for(size_t i=0;i<scene.size();++i){
            auto& q=scene[i];desc[i]={q.x,q.y,q.ex,q.ey,q.channel,q.pose,{q.extra[0],q.extra[1]}};
            memcpy(corners[i].data(),q.p,sizeof(q.p));
        }
        std::array<GLushort,256*6> idx;
        constexpr unsigned pattern[]={0,1,2,2,1,3};
        for(unsigned i=0;i<idx.size();++i)idx[i]=GLushort((i/6)*4+pattern[i%6]);
        GLint old=0,oldVao=0;
        glGetIntegerv(binding,&old);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&oldVao);
        glBindVertexArray(vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,index);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(idx),idx.data(),GL_STATIC_DRAW);
        GLint n=0;glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER,GL_BUFFER_SIZE,&n);
        glBindVertexArray(oldVao);
        if(n!=sizeof(idx))return false;
        auto create=[](GLuint id,size_t bytes,const void* data,GLenum kind){
            if(!id)return false;
            glBindBuffer(ssbo,id);glBufferData(ssbo,bytes,data,kind);
            GLint size=0;glGetBufferParameteriv(ssbo,GL_BUFFER_SIZE,&size);
            return size_t(size)==bytes;
        };
        bool ok=create(geometry,desc.size()*sizeof(Descriptor),desc.data(),GL_STATIC_DRAW)
             && create(vertices,corners.size()*sizeof(corners[0]),corners.data(),GL_STATIC_DRAW);
        auto allocate=reinterpret_cast<Allocate>(wglGetProcAddress("glBufferStorage"));
        auto initSlot=[&](Flight& f,bool map){
            glGenBuffers(3,f.buffers);
            if(!f.buffers[0])return false;
            if(map){
                constexpr GLbitfield flags=GL_MAP_WRITE_BIT|0x40u|0x80u;
                glBindBuffer(ssbo,f.buffers[0]);
                allocate(ssbo,states*sizeof(Row),nullptr,flags);
                f.ptr=glMapBufferRange(ssbo,0,states*sizeof(Row),flags);
                if(!f.ptr)return false;
            }else if(!create(f.buffers[0],states*sizeof(Row),nullptr,GL_STREAM_DRAW))return false;
            return create(f.buffers[1],scene.size()*16,nullptr,GL_DYNAMIC_COPY)
                && create(f.buffers[2],blocks*40,nullptr,GL_DYNAMIC_COPY);
        };
        ok=ok && initSlot(spill,false);
        if(ok&&allowMapped&&(major>4||minor>=4)&&allocate&&glMapBufferRange&&glFenceSync&&glDeleteSync&&glClientWaitSync){
            persistent=true;
            for(auto& f:ring)if(!initSlot(f,true)){
                persistent=false;
                for(auto& q:ring)release(q);
                break;
            }
        }
        glBindBuffer(ssbo,old);
        return ok;
    }
    // Poll only. A backed-up GPU must not stall the game thread or reuse
    // buffers still being read. The 4.3 path gets fresh backing stores.
    Flight& acquire(){
        if(persistent){
            for(unsigned k=0;k<3;++k){
                auto& f=ring[cursor];
                cursor=(cursor+1)%3;
                if(f.lost)continue;
                if(f.fence){
                    auto status=glClientWaitSync(f.fence,0,0);
                    if(status!=GL_ALREADY_SIGNALED&&status!=GL_CONDITION_SATISFIED){
                        ++misses;continue;
                    }
                    glDeleteSync(f.fence);f.fence=nullptr;
                }
                ++streamed;return f;
            }
        }
        ++spills;
        return spill;
    }
    void begin(std::vector<Row>const& state,bool audit,kmMat4 const& vp){
        saved.save();
        auto& f=acquire();
        usingSlot=&f;
        size_t bytes=state.size()*sizeof(Row);
        if(f.ptr)memcpy(f.ptr,state.data(),bytes);
        else{
            glBindBuffer(ssbo,f.buffers[0]);
            glBufferData(ssbo,bytes,state.data(),GL_STREAM_DRAW);
            glBindBuffer(ssbo,f.buffers[1]);
            glBufferData(ssbo,blocks*256u*16u,nullptr,GL_DYNAMIC_COPY);
            glBindBuffer(ssbo,f.buffers[2]);
            glBufferData(ssbo,blocks*40u,nullptr,GL_DYNAMIC_COPY);
        }
        upload+=bytes;
        glBindBufferBase(ssbo,0,geometry);
        for(unsigned i=0;i<3;++i)glBindBufferBase(ssbo,i+1,f.buffers[i]);
        glBindBufferBase(ssbo,4,vertices);
        glBindBuffer(indirect,f.buffers[2]);
        projection=vp;
        GLint program=0;glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glUseProgram(compute);
        glUniformMatrix4fv(cproj,1,GL_FALSE,projection.mat);
        dispatch(blocks,1,1);
        barrier(0x2000u | 0x0040u | (audit?0x0200u:0u));
        glUseProgram(program);
        active=true;
        ++passes;
    }
    // Keep the enclosing Cocos GL context intact, including its cached state.
    void submit(Span span,CCSpriteBatchNode* node){
        if(!active || !span.count || !node->getTexture())return;
        auto blend=node->getBlendFunc();
        GLint program=0,array=0,texture=0,unit=0,src=0,dst=0,asrc=0,adst=0;
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&unit);
        if(unit!=GL_TEXTURE0)glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
        glGetIntegerv(GL_BLEND_SRC_RGB,&src);glGetIntegerv(GL_BLEND_DST_RGB,&dst);
        glGetIntegerv(GL_BLEND_SRC_ALPHA,&asrc);glGetIntegerv(GL_BLEND_DST_ALPHA,&adst);
        bool blending=glIsEnabled(GL_BLEND)!=0;
        if(!blending)glEnable(GL_BLEND);
        glBlendFunc(blend.src,blend.dst);
        glBindTexture(GL_TEXTURE_2D,node->getTexture()->getName());
        glBindVertexArray(vao);
        glUseProgram(draw);
        glUniformMatrix4fv(vproj,1,GL_FALSE,projection.mat);
        multi(GL_TRIANGLES,GL_UNSIGNED_SHORT,reinterpret_cast<void const*>(uintptr_t(span.start)*20),span.count,0);
        glBindVertexArray(array);glUseProgram(program);
        glBindTexture(GL_TEXTURE_2D,texture);
        if(unit!=GL_TEXTURE0)glActiveTexture(unit);
        glBlendFuncSeparate(src,dst,asrc,adst);
        if(!blending)glDisable(GL_BLEND);
        ++draws;
    }
    // Only the separate audit executable reads back indirect commands.
    std::vector<unsigned> audit(){
        std::vector<unsigned> data(blocks*10);
        glBindBuffer(ssbo,usingSlot->buffers[2]);
        glGetBufferSubData(ssbo,0,data.size()*sizeof(unsigned),data.data());
        ++readback;
        return data;
    }
    void end(){
        if(active){
            if(usingSlot!=&spill){
                usingSlot->fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                if(!usingSlot->fence)usingSlot->lost=true;
            }
            saved.restore();
        }
        usingSlot=nullptr;
        active=false;
    }
};
}
