#pragma once
// Only the intermediate ShaderLayer is eligible for reduced fill. The game still
// draws every sprite, trigger, in-scene animation and post-process in order.
namespace video {
struct Surface {
    GLuint fb=0, texture=0, depth=0;
    int w=0,h=0;
    void destroy(){
        if(fb)glDeleteFramebuffers(1,&fb);
        if(texture)glDeleteTextures(1,&texture);
        if(depth)glDeleteRenderbuffers(1,&depth);
        *this={};
    }
    bool ensure(int width,int height, GLint target){
        if(fb && width==w && height==h)return true;
        destroy();
        GLint before=0, rb=0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&before);
        glGetIntegerv(GL_RENDERBUFFER_BINDING,&rb);
        glGenTextures(1,&texture);
        glBindTexture(GL_TEXTURE_2D,texture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        glGenFramebuffers(1,&fb);
        glBindFramebuffer(GL_FRAMEBUFFER,fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
        glGenRenderbuffers(1,&depth);
        glBindRenderbuffer(GL_RENDERBUFFER,depth);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,width,height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,depth);
        bool ok=texture && fb && depth && glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER,target);
        glBindRenderbuffer(GL_RENDERBUFFER,rb);
        glBindTexture(GL_TEXTURE_2D,before);
        if(!ok){destroy();return false;}
        w=width;h=height;
        return true;
    }
};
struct Render {
    bool performing=false, alpha=false, reduce=false, inShader=false, disabled=false, debug=false;
    int batch=0;
    CCRenderTexture* expected=nullptr;
    CCRenderTexture* active=nullptr;
    GLint original=0,vp[4]{};
    Surface surface;
    size_t copies=0, tests=0, quads=0, visits=0, unsafe=0, failures=0;
    bool compatible=false;
    CCGLProgram* filter=nullptr;
    // Use the stock sprite attribute layout and built-in matrix. Only discard
    // a zero source, for which both allowed blend equations return the destination.
    bool prepare(){
        if(filter)return true;
        if(!compatible)return false;
        const char* vertex=R"(
            attribute vec4 a_position;
            attribute vec4 a_color;
            attribute vec2 a_texCoord;
            varying vec4 spriteColor;
            varying vec2 spriteUV;
            void main(){
                gl_Position=CC_MVPMatrix*a_position;
                spriteColor=a_color;
                spriteUV=a_texCoord;
            }
        )";
        const char* fragment=R"(
            varying vec4 spriteColor;
            varying vec2 spriteUV;
            uniform sampler2D CC_Texture0;
            void main(){
                vec4 color=spriteColor*texture2D(CC_Texture0,spriteUV);
                if(all(equal(color,vec4(0.0))))discard;
                gl_FragColor=color;
            }
        )";
        auto candidate=new CCGLProgram();
        bool ok=candidate->initWithVertexShaderByteArray(vertex,fragment);
        if(ok){
            candidate->addAttribute(kCCAttributeNamePosition,kCCVertexAttrib_Position);
            candidate->addAttribute(kCCAttributeNameColor,kCCVertexAttrib_Color);
            candidate->addAttribute(kCCAttributeNameTexCoord,kCCVertexAttrib_TexCoords);
            ok=candidate->link();
        }
        if(!ok){
            candidate->release();compatible=false;++failures;return false;
        }
        candidate->updateUniforms();
        filter=candidate;
        return true;
    }
    void configure(bool test,bool scale,bool trace) {
        alpha=test;reduce=scale;debug=trace;
        if(!GLEW_VERSION_3_3)return;
        compatible=true;
    }
    void begin(CCRenderTexture* tex){
        if(!reduce || !performing || !inShader || active || tex!=expected || disabled || !GLEW_VERSION_3_3)return;
        ++visits;
        GLint read=0,samples=0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&original);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
        glGetIntegerv(GL_VIEWPORT,vp);glGetIntegerv(GL_SAMPLES,&samples);
        int w=vp[2],h=vp[3];
        if(debug && visits==1)std::ofstream("surface.txt")<<original<<','<<read<<','<<vp[0]<<','<<vp[1]<<','<<w<<','<<h<<','<<samples<<','<<int(glIsEnabled(GL_SCISSOR_TEST));
        if(!original || read!=original || vp[0] || vp[1] || w<1280 || h<720 || w>8192 || h>8192 ||
           samples>1 || glIsEnabled(GL_SCISSOR_TEST) || glIsEnabled(GL_STENCIL_TEST) || glIsEnabled(GL_DEPTH_TEST))return;
        if(!surface.ensure(w*2/3,h*2/3,original)){disabled=true;++failures;return;}
        active=tex;
        glBindFramebuffer(GL_FRAMEBUFFER,surface.fb);
        glViewport(0,0,surface.w,surface.h);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
    }
    void resolve(){
        if(!active)return;
        GLint end=0,rect[4]{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&end);
        glGetIntegerv(GL_VIEWPORT,rect);
        if(end!=int(surface.fb) || rect[0] || rect[1] || rect[2]!=surface.w || rect[3]!=surface.h){
            disabled=true;++failures;
            if(debug)std::ofstream("target-mismatch.txt")<<end<<','<<surface.fb<<','<<rect[2]<<','<<rect[3];
        }
        auto clip=glIsEnabled(GL_SCISSOR_TEST);
        if(clip)glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,original);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,surface.fb);
        glBlitFramebuffer(0,0,surface.w,surface.h,0,0,vp[2],vp[3],GL_COLOR_BUFFER_BIT,GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,original);
        glViewport(vp[0],vp[1],vp[2],vp[3]);
        if(clip)glEnable(GL_SCISSOR_TEST);
        active=nullptr;++copies;
    }
    void end(CCRenderTexture* tex){ if(active==tex)resolve(); }
    template<class Draw>
    void sprites(CCTextureAtlas* atlas, unsigned n, unsigned start,Draw draw){
        if(!performing || !compatible || !alpha || !batch || start || n<48 || !glIsEnabled(GL_BLEND) ||
           glIsEnabled(GL_DEPTH_TEST) || glIsEnabled(GL_STENCIL_TEST) || glIsEnabled(GL_COLOR_LOGIC_OP))return draw();
        GLint a=0,b=0,c=0,d=0,eq=0,eqA=0,pr=0;
        glGetIntegerv(GL_BLEND_SRC_RGB,&a);glGetIntegerv(GL_BLEND_DST_RGB,&b);
        glGetIntegerv(GL_BLEND_SRC_ALPHA,&c);glGetIntegerv(GL_BLEND_DST_ALPHA,&d);
        glGetIntegerv(GL_BLEND_EQUATION_RGB,&eq);glGetIntegerv(GL_BLEND_EQUATION_ALPHA,&eqA);
        if(a!=c||b!=d||eq!=GL_FUNC_ADD||eqA!=GL_FUNC_ADD)return draw();
        if(batch==1 ? (a!=GL_ONE || b!=GL_ONE_MINUS_SRC_ALPHA) : (a!=GL_SRC_ALPHA || b!=GL_ONE))return draw();
        glGetIntegerv(GL_CURRENT_PROGRAM,&pr);
        auto stock=CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor);
        if(!stock || stock->getProgram()!=pr)return draw();
        if(!prepare()){stock->use();return draw();}
        filter->use();
        filter->setUniformsForBuiltins();
        draw();
        stock->use();
        ++tests;quads+=n;
    }
    void close(){
        resolve();
        if(debug)std::ofstream("graphics.txt")<<compatible<<','<<visits<<','<<copies<<','<<failures<<','<<tests<<','<<quads<<','<<unsafe<<'\n';
        if(filter)filter->release();
        surface.destroy();
        *this={};
    }
};
}

