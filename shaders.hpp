#pragma once
// Independent CPU/GPU contract. The visibility pass streams just the bounding
// box and two indices. Four corner attributes are read only for survivors.
namespace rm {
constexpr char layoutGL[]=R"glsl(#version 430 core
struct Descriptor { vec4 box; uvec4 key; };
layout(std430,binding=0) readonly buffer Descriptors { Descriptor scene[]; };
layout(std430,binding=1) readonly buffer PosesAndPaint { uvec4 state[]; };
layout(std430,binding=2) buffer Visible { uvec2 visible[]; };
uniform mat4 world;
vec2 place(vec2 p,vec4 t) {
    return mat2(t.z,t.w,-t.w,t.z)*p + t.xy;
}
)glsl";
constexpr char computeGL[]=R"glsl(
layout(local_size_x=256) in;
struct Command { uint count,instances,first,base,instance; };
layout(std430,binding=3) writeonly buffer Draws { Command cmd[]; };
shared uint bits[16];
shared uint offsets[16];
void main(){
    uint id=gl_GlobalInvocationID.x,lane=gl_LocalInvocationID.x,block=gl_WorkGroupID.x;
    if(lane<16u)bits[lane]=0u;
    barrier();
    uvec4 ref=scene[id].key;
    bool live=ref.x!=0xffffffffu;
    uint rgba=0u,kind=0u;
    if(live){
        rgba=state[ref.z][ref.x&3u];
        live=(rgba>>24u)!=0u;
        if(live){
            vec4 t=uintBitsToFloat(state[ref.y]),b=scene[id].box;
            vec4 clip=world*vec4(place(b.xy,t),0.,1.);
            vec2 ext=abs(world[0].xy*t.z+world[1].xy*t.w)*b.z
                    +abs(world[1].xy*t.z-world[0].xy*t.w)*b.w;
            live=all(lessThanEqual(abs(clip.xy),vec2(abs(clip.w)+.003)+ext));
            kind=(state[ref.w][(ref.x>>5u)&3u]>>(ref.x&31u))&1u;
        }
    }
    uint word=kind*8u+(lane>>5u),bit=1u<<(lane&31u);
    if(live)atomicOr(bits[word],bit);
    barrier();
    // Prefix within each blend stream. The order inside every block is stable.
    if(lane<16u){
        uint prefix=0u;
        for(uint j=lane&8u;j<lane;++j)prefix+=uint(bitCount(bits[j]));
        offsets[lane]=prefix;
        if((lane&7u)==7u){
            uint dst=block+gl_NumWorkGroups.x*(lane>>3u);
            uint n=prefix+uint(bitCount(bits[lane]));
            cmd[dst]=Command(n*6u,1u,0u,dst*1024u,0u);
        }
    }
    barrier();
    if(live){
        uint rank=offsets[word]+uint(bitCount(bits[word]&(bit-1u)));
        visible[(block+gl_NumWorkGroups.x*kind)*256u+rank]=uvec2(id,rgba);
    }
}
)glsl";
constexpr char vertexGL[]=R"glsl(
layout(std430,binding=4) readonly buffer Corners { vec4 points[]; };
out vec2 uv;
flat out vec4 tint;
void main(){
    uvec2 hit=visible[gl_VertexID>>2];
    vec4 v=points[4u*hit.x+uint(gl_VertexID&3)];
    gl_Position=world*vec4(place(v.xy,uintBitsToFloat(state[scene[hit.x].key.y])),0.,1.);
    uv=v.zw;
    tint=unpackUnorm4x8(hit.y);
}
)glsl";
constexpr char fragmentGL[]=R"glsl(#version 430 core
in vec2 uv;
flat in vec4 tint;
layout(binding=0) uniform sampler2D sheet;
layout(location=0) out vec4 pixel;
void main(){pixel=texture(sheet,uv)*tint;}
)glsl";
}
