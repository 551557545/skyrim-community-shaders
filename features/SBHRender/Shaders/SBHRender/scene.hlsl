// Hardware sample depth stays in the game's actual projection convention.
cbuffer Composite : register(b0) { float4 settings; }
bool closer(float z,float other) {return settings.x>0 ? z>other : z<other;}
float farDepth() {return settings.x>0 ? 0.0 : 1.0;}
#if defined(DEPTH)
Texture2D<float> gameZ : register(t0);
void SeedPS(float4 p : SV_Position, out float4 rgb : SV_Target, out float z : SV_Depth) {
    rgb=0;
    z=gameZ.Load(int3(int2(p.xy),0));
}
#else
#if SAMPLES>1
Texture2DMS<float4,SAMPLES> strands : register(t0);
Texture2DMS<float2,SAMPLES> velocity : register(t1);
Texture2DMS<float,SAMPLES> strandZ : register(t2);
Texture2DMS<float4,SAMPLES> attachment : register(t3);
#define READ(t,p,i) t.Load(p,i)
#else
Texture2D<float4> strands : register(t0);
Texture2D<float2> velocity : register(t1);
Texture2D<float> strandZ : register(t2);
Texture2D<float4> attachment : register(t3);
#define READ(t,p,i) t.Load(int3(p,0))
#endif
Texture2D<uint> resolvedSample : register(t4);
// The scene stores one visible surface per pixel. Use the same coverage
// test for both passes and keep the nearest actual strand for all outputs.
// A screen-space pattern would switch between different depths and motion
// vectors as the camera pans, even in a completely covered pixel.
uint cameraSample(int2 at,out float depth) {
    depth=farDepth();
    uint index=0,covered=0;
    bool primary=false;
    [unroll] for(uint i=0;i<SAMPLES;++i) {
        float z=READ(strandZ,at,i);
        if(i==0)primary=z!=farDepth();
        covered+=z!=farDepth();
        if(closer(z,depth)){
            depth=z;
            index=i;
        }
    }
    // Keep a single geometric sample on sparse edges, so a subpixel
    // strand need not hit half the taps just to remain visible. A majority
    // stays opaque even when this particular sample falls in a gap.
    if(!primary && covered*2u<=SAMPLES)discard;
    return index;
}
float PrepassPS(float4 p : SV_Position) : SV_Depth {
    float depth;
    cameraSample(int2(p.xy),depth);
    if(depth==farDepth())discard;
    return depth;
}
// A forward pixel can blend with a shaded background. A deferred pixel has
// ONE depth, velocity and set of material records. Do not mix the unlit
// albedo of a different object into the foreground material.
struct Surface {
    float4 colour;
    float depth;
    uint index;
};
float4 premultiply(float4 tap) {
    // A fully opaque interpolated alpha can land one FP16 step below
    // one in the strand target. HDR backgrounds amplify that error.
    const float lastHalfBeforeOne = 1.0 - 1.0 / 2048.0;
    float opacity = tap.a >= lastHalfBeforeOne ? 1.0 : tap.a;
    return float4(tap.rgb,1)*opacity;
}
Surface resolveSurface(int2 at) {
    Surface r;
    r.colour=0;r.depth=farDepth();r.index=SAMPLES;
#if SAMPLES>1
    [branch] if(settings.y>0){
        r.index=cameraSample(at,r.depth);
        float4 tap=READ(strands,at,r.index);
        if(r.depth==farDepth() || !all(isfinite(tap)) || tap.a<=0)discard;
        r.colour=premultiply(tap);
    } else
#endif
    {
        [unroll] for(uint i=0;i<SAMPLES;++i){
            float4 tap=READ(strands,at,i);
            float z=READ(strandZ,at,i);
            if(tap.a>0 && all(isfinite(tap)) && z>=0 && z<=1 && z!=farDepth()) {
                r.colour+=premultiply(tap);
                if(r.index==SAMPLES || closer(z,r.depth)){r.depth=z;r.index=i;}
            }
        }
        r.colour/=SAMPLES;
    }
    if(r.index==SAMPLES)discard;
    return r;
}
float4 ColourPS(float4 p : SV_Position,out uint hit : SV_Target2,out float z : SV_Depth) : SV_Target0 {
    Surface r=resolveSurface(int2(p.xy));
    hit=r.index+1;z=r.depth;
    return r.colour;
}
void CompositePS(float4 p : SV_Position,out float4 c : SV_Target0,
                 out float2 motion : SV_Target1,out uint hit : SV_Target2,out float z : SV_Depth) {
    int2 at=int2(p.xy);
    Surface r=resolveSurface(at);
    c=r.colour;z=r.depth;hit=r.index+1;
    motion=READ(velocity,at,r.index);
}
float4 AttachmentPS(float4 p : SV_Position) : SV_Target0 {
    int2 at=int2(p.xy);
    uint hit=resolvedSample.Load(int3(at,0));
    if(!hit)discard;
    float4 value=READ(attachment,at,hit-1);
    // An undeclared output leaves its private target at positive infinity.
    // This includes all samples of a bound but unused normal target.
    if(any((asuint(value)&0x7f800000u)==0x7f800000u))discard;
    return value;
}
#endif
