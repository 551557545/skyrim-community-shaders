#include "ScreenSpaceRayTracing/ssrt_common.hlsli"

Texture2D<float4> DiffuseTexture : register(t0);
Texture2D<float3> SpecularTexture : register(t1);

RWTexture2D<float4> ColorCombinedOutput : register(u0);

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID)
{
    // Keep the history and the environment fallback in the same radiance units.
    float3 diffuse = PreExposure::Decode(DiffuseTexture[DTid.xy].xyz);
    float3 specular = PreExposure::Decode(SpecularTexture[DTid.xy].xyz);
    float3 color = ColorManagement::LinearToScene(ColorManagement::SceneToLinear(diffuse) + specular);
    ColorCombinedOutput[DTid.xy] = float4(color, 1.0f);
}
