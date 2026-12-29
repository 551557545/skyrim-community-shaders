// The geometry pass owns depth and motion. HairTint can use its second
// output for an auxiliary mask, so it is not a reliable source of velocity.
cbuffer StrandHistory : register(b10) {
    float4 history : packoffset(c4);
}
cbuffer Camera : register(b12) {
    row_major float4x4 currentVP : packoffset(c12);
    row_major float4x4 previousVP : packoffset(c16);
}

// Match StrandGS's signature and evaluate the visible sample on thin edges.
struct VelocityInput {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    float3 tbn0 : TEXCOORD1;
    float3 tbn1 : TEXCOORD2;
    float3 tbn2 : TEXCOORD3;
    sample float4 world : POSITION1;
    sample float4 oldWorld : POSITION2;
};

// Test the exponent bits before division. An infinite W can yield a
// finite-looking zero coordinate, so testing the quotient alone is too late.
bool projectable(float4 clip) {
    return clip.w > 1e-5 && all((asuint(clip) & 0x7f800000u) != 0x7f800000u);
}

float2 VelocityPS(VelocityInput input) : SV_Target0 {
    if (history.x != 1.0) return 0;
    // POSITION1/2 already include their respective camera-origin shifts.
    // Both matrices are unjittered. Motion is previous UV minus current UV,
    // independent of the active viewport's pixel dimensions.
    float4 a = mul(currentVP, input.world);
    float4 b = mul(previousVP, input.oldWorld);
    if (!projectable(a) || !projectable(b)) return 0;
    float2 velocity = (a.xy / a.w - b.xy / b.w) * float2(-0.5, 0.5);
    // R16G16_FLOAT cannot represent larger finite values.
    return all(isfinite(velocity)) && all(abs(velocity) <= 65504.0) ? velocity : 0;
}
