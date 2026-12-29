// Core supplies a complete line mesh. Convert the current and previous
// camera-facing edges to Skyrim's HairTint inputs.
cbuffer TextureSize : register(b0) { float2 texelSize; }
cbuffer Placement : register(b4) { float4 axisX,axisY,axisZ,origin; }
cbuffer GameFog : register(b5) {
    float4 fogShape : packoffset(c1);
    float4 fogNear : packoffset(c2);
    float4 fogFar : packoffset(c3);
}
cbuffer GameFrame : register(b12) {
    row_major float4x4 nativeVP : packoffset(c8);
    row_major float4x4 nativePrevious : packoffset(c16);
    row_major float4x4 nativeViewInverse : packoffset(c28);
    float4 cameraOffset : packoffset(c40);
    float4 previousCameraOffset : packoffset(c41);
}
float3 worldVector(float3 v) {return axisX.xyz*v.x+axisY.xyz*v.y+axisZ.xyz*v.z;}
float3 localVector(float3 v) {return float3(dot(v,axisX.xyz),dot(v,axisY.xyz),dot(v,axisZ.xyz));}
float3 safeUnit(float3 v) {return v*rsqrt(max(1e-18,dot(v,v)));}
#include "SBHRender/strand_motion.hlsl"

struct Vertex {
    uint center, before, after;
    float width;
    float2 texel;
};
struct Block {
    uint first;
    float2 texel;
};
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<Block> blocks : register(t1);
StructuredBuffer<float3> positions : register(t2);
StructuredBuffer<float3> lastPositions : register(t3);

struct StrandPoint {
    float4 center : SV_Position;
    float3 side : TEXCOORD0;
    float3 along : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float3 oldCenter : TEXCOORD3;
    float3 oldSide : TEXCOORD4;
    float2 uv : TEXCOORD5;
};

StrandPoint StrandVS(uint id:SV_VertexID, uint instance:SV_InstanceID) {
    Vertex v=vertices[id];
    Block block=blocks[instance];
    uint center=block.first+v.center;
    bool first=v.before==v.center;
    uint adjacent=first?v.after:v.before;
    float tangentSign=first?-1.:1.;
    float3 p=positions[center];
    float3 T=safeUnit(p-positions[block.first+adjacent])*tangentSign;
    float3 eyeOffset=float3(nativeViewInverse[0].w,nativeViewInverse[1].w,nativeViewInverse[2].w);
    float3 eye=localVector((cameraOffset.xyz-origin.xyz)+eyeOffset)/origin.w;
    float3 V=safeUnit(eye-p);
    float3 side=safeUnit(cross(T,V));
    StrandPoint result;
    result.center=float4(p,1);
    result.side=v.width*side;
    // The shading tangent uses both neighbours at interior vertices.
    float3 tangent=T;
    if(!first && v.after!=v.center) {
        float3 symmetric=positions[block.first+v.after]-positions[block.first+v.before];
        if(dot(symmetric,symmetric)>1e-16)tangent=safeUnit(symmetric);
    }
    result.along=worldVector(tangent);
    result.normal=worldVector(safeUnit(V-tangent*dot(V,tangent)));
    result.oldCenter=p;
    result.oldSide=result.side;
    result.uv=(block.texel+v.texel)*texelSize;
    [branch] if(history.x>.5){
        float3 oldP=lastPositions[center];
        float3 oldT=safeUnit(oldP-lastPositions[block.first+adjacent])*tangentSign;
        result.oldCenter=oldP;
        result.oldSide=v.width*safeUnit(cross(oldT,oldStrandView(oldP)));
    }
    return result;
}

// Match the installed, non-VR, skinned hair input signature. The second
// column of the tangent frame is the strand axis consumed by Hair Specular.
struct HairVertex {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    float3 tbn0 : TEXCOORD1;
    float3 tbn1 : TEXCOORD2;
    float3 tbn2 : TEXCOORD3;
    float4 world : POSITION1;
    float4 oldWorld : POSITION2;
    float4 color : COLOR0;
    float4 fog : COLOR1;
    float3 model : TEXCOORD12;
};

HairVertex edgeVertex(StrandPoint a,float e) {
    HairVertex o;
    float3 p=a.center.xyz+e*a.side;
    o.world=float4((origin.xyz-cameraOffset.xyz)+worldVector(p)*origin.w,1);
    o.oldWorld=previousPoint(a.oldCenter+e*a.oldSide,o.world);
    o.clip=mul(nativeVP,o.world);
    o.uv=a.uv;
    float3 x=safeUnit(cross(a.along,a.normal));
    o.tbn0=float3(x.x,a.along.x,a.normal.x);
    o.tbn1=float3(x.y,a.along.y,a.normal.y);
    o.tbn2=float3(x.z,a.along.z,a.normal.z);
    // The preset already contains the colour. Black is neutral for both
    // the green-channel tint mask and the full-RGB hair tint test.
    o.color=float4(0,0,0,1);
    o.fog=0;
    if(history.y>.5 && fogShape.w>0){
        float xFog=saturate(length(o.clip.xyz)*fogShape.y-fogShape.x);
        float fog=min(fogShape.w,pow(max(xFog,1e-20),fogShape.z));
        o.fog=float4(lerp(fogNear.xyz,fogFar.xyz,fog),fog);
    }
    o.model=p*origin.w;
    return o;
}

[maxvertexcount(4)]
void StrandGS(line StrandPoint edge[2],inout TriangleStream<HairVertex> strip) {
    HairVertex a=edgeVertex(edge[0],1),b=edgeVertex(edge[0],-1);
    HairVertex c=edgeVertex(edge[1],1),d=edgeVertex(edge[1],-1);
    float2 x=b.clip.xy*a.clip.w-a.clip.xy*b.clip.w;
    float2 y=c.clip.xy*a.clip.w-a.clip.xy*c.clip.w;
    // Keep the visible side front-facing so CS does not invert the normal.
    if(x.x*y.y-x.y*y.x>0){
        strip.Append(b);strip.Append(a);strip.Append(d);strip.Append(c);
    }else{
        strip.Append(a);strip.Append(b);strip.Append(c);strip.Append(d);
    }
}
