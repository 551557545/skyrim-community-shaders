// SSGI needs an outgoing diffuse signal, a view normal and visibility.
// This raster never writes to the main scene. HairTint handles visible colour.
#include "Common/ColorManagement.hlsli"
#include "Common/GBuffer.hlsli"

Texture2D<float4> Pigment : register(t0);
Texture2D<float4> FibreNormal : register(t1);
SamplerState ClampSampler : register(s0);

struct SurfaceInput
{
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    float3 tbn0 : TEXCOORD1;
    float3 tbn1 : TEXCOORD2;
    float3 tbn2 : TEXCOORD3;
};

void main(SurfaceInput input, out float4 diffuse : SV_Target0, out float4 normalGloss : SV_Target2)
{
    // StrandGS provides the camera-facing cylindrical normal as TBN column 3.
    float3 n = float3(input.tbn0.z, input.tbn1.z, input.tbn2.z);
    if (dot(n, n) < 1e-12)
        discard;
    n = normalize(n);
    float3 albedo = Color::Albedo(ColorManagement::DiffuseToWorking(Pigment.SampleLevel(ClampSampler, input.uv, 0).rgb));
    float3 ambient = Color::Ambient(max(0.0, SharedData::GetAmbient(n)));
    float3 direct = Color::DirectionalLight(SharedData::DirLightColor.xyz);
    direct *= Color::BRDFScale * saturate(dot(n, SharedData::DirLightDirection.xyz));
    diffuse = float4(PreExposure::Encode((ambient + direct) * albedo), 1.0);
    float3 viewNormal = normalize(FrameBuffer::WorldToView(n, false));
    normalGloss = float4(GBuffer::EncodeNormal(viewNormal), FibreNormal.Load(int3(0, 0, 0)).a, 1.0);
}
