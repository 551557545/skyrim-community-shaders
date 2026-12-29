// Native RaceMenu face glitter: packed blue and alpha-driven yellow masks.
#ifndef MS_EYE_GLITTER_INCLUDED
#define MS_EYE_GLITTER_INCLUDED
#if defined(PSHADER) && defined(FACEGEN_RGB_TINT) && !defined(TRUE_PBR) && !defined(LANDSCAPE) && !defined(LODLANDNOISE) && !defined(TREE_ANIM)
# define MS_EYE_GLITTER

struct MSEyeProfile
{
    uint enabled;
    float brightness, sharpness, scatter;
    float4 shape, color;
};

MSEyeProfile MSEyeGetProfile()
{
    MSEyeProfile result;
    // The original enable checkbox remains the master switch. Resolve once,
    // after a valid blue/yellow tag, outside the light loop.
    bool localPaint = Permutation::PaintMode == 1;
    result.enabled = Permutation::PaintMode == 2 ? 0u : SharedData::EyeGlitterEnabled;
    result.brightness = localPaint ? Permutation::PaintBrightness : SharedData::EyeGlitterBrightness;
    result.sharpness = localPaint ? Permutation::PaintSharpness : SharedData::EyeGlitterSharpness;
    result.scatter = localPaint ? Permutation::PaintScatter : SharedData::EyeGlitterScatter;
    result.shape = localPaint ? Permutation::PaintShape : SharedData::EyeGlitterShape;
    result.color = localPaint ? Permutation::PaintColor : SharedData::EyeGlitterColor;
    return result;
}

// Three marker blocks. The first two are magenta and cyan.
// Packed blue requires transparent markers. Yellow uses just the mask.
uint MSEyeMode()
{
    uint w,h;
    TexColorSampler.GetDimensions(w,h);
    uint mode=0;
    [branch] if (w==4096 && h==4096) {
        float4 a = TexColorSampler.Load(int3(0,0,0));
        // Skip the other reads for ordinary faces and unmarked paints.
        [branch] if (all(abs(a.rgb - float3(1,0,1)) < 0.03)) {
            float4 b = TexColorSampler.Load(int3(4,0,0));
            float4 c = TexColorSampler.Load(int3(8,0,0));
            if (all(abs(b.rgb - float3(0,1,1)) < 0.03)) {
                // Yellow is an alpha-only mask with procedural facets. Even the marker
                // texels may have coverage, so a solid mask can cover the whole image.
                if (all(abs(c.rgb - float3(1,1,0)) < 0.03)) mode=4;
                if (max(a.a,max(b.a,c.a)) < 0.03) {
                    if (all(abs(c.rgb - float3(0,0,1)) < 0.03)) mode=3;
                }
            }
        }
    }
    return mode;
}

// A stable slope per 2x2 texel cell. No screen coordinates, timer, or mirror
// colour enter this calculation. Only the overlay's own alpha chooses coverage.
float2 MSEyeFacetSlope(uint2 pixel)
{
    uint2 cell = pixel >> 1;
    uint seed = (cell.x * 1597334677u) ^ (cell.y * 3812015801u) ^ 0x91e10da5u;
    seed = (seed ^ (seed >> 16)) * 2246822519u;
    seed ^= seed >> 13;
    float2 v = (float2(seed & 65535u, seed >> 16) + 0.5) * (2.0 / 65536.0) - 1.0;
    return v * 0.38;
}

float3 MSEyeFlakeNormal(float2 uv, float3 N, float3x3 tbnTr, bool maskOnly, MSEyeProfile paint)
{
    uint2 pixel = min(uint2(saturate(uv) * 4096.0), uint2(4095,4095));
    float2 slope = MSEyeFacetSlope(pixel);
    [branch] if (!maskOnly) {
        // Packed 1.1 maps store an XY normal half a page away. If that location
        // is painted, blank, or a format marker it cannot supply a normal.
        uint2 paired = uint2(pixel.x, pixel.y ^ 2048u);
        float4 data = TexColorSampler.Load(int3(paired,0));
        bool marker = paired.y < 4u && paired.x < 12u;
        if (data.a == 0.0 && any(data.rg > 0.0) && !marker)
            slope = data.rg * 2.0 - 1.0;
    }
    slope = clamp(slope * paint.scatter, -0.85, 0.85);
    return normalize(N + tbnTr[0]*slope.x + tbnTr[1]*slope.y);
}
float3 MSEyeDirect(DirectContext ctx,float3 flakeN, MSEyeProfile paint)
{
    float nh=saturate(dot(flakeN,ctx.halfVector));
    float cosine=saturate(dot(ctx.worldNormal,ctx.lightDir));
    // Width broadens the shoulder and the peak together. Sharpness changes only the peak.
    float w=max(paint.shape.x,0.15);
    float spike=42.0*pow(nh,paint.sharpness/w)+3.0*pow(nh,32.0/w);
    return ctx.lightColor*(saturate(ctx.detailedShadow)*cosine*spike);
}
// Stable in the paint UV domain so the mask does not slide when the head moves.
float3 MSEyeFinish(float3 light, float2 uv, float3 albedo, MSEyeProfile paint)
{
    float4 shape=paint.shape;
    float sparkle=1.0;
    [branch] if (shape.y<1.0 || shape.z>0.0) {
        uint2 cell=uint2(uv*2048.0);
        uint bits=cell.x*1597334677u ^ cell.y*3812015801u;
        bits=(bits^(bits>>16))*2246822519u;
        bits^=bits>>13;
        float covered = ((bits & 65535u)*(1.0/65536.0) < shape.y) ? 1.0 : 0.0;
        float phase=(bits>>16)*(6.2831853/65536.0);
        float rate=0.65+float((bits>>8)&255u)*(0.7/255.0);
        float wave=0.5+0.5*sin(phase+SharedData::Timer*(6.2831853*shape.w)*rate);
        sparkle=covered*lerp(1.0,0.12+2.0*wave*wave*wave,shape.z);
    }
    float3 tint=lerp(lerp(0.35.xxx,1.0.xxx,saturate(albedo)), paint.color.rgb, paint.color.a);
    return min(light,12.0.xxx)*tint*(paint.brightness*sparkle);
}
#endif
#endif
