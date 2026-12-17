#include "Common/Color.hlsli"
#include "Common/ColorManagement.hlsli"
#include "Common/SharedData.hlsli"

Texture2D<float4> SSRTDiffuseTexture : register(t0);
Texture2D<float4> AlbedoTexture : register(t1);

RWTexture2D<float4> ColorTextureRW : register(u0);

[numthreads(8, 8, 1)] void main(uint3 dispatchID : SV_DispatchThreadID)
{
    uint width, height;
    ColorTextureRW.GetDimensions(width, height);
    if (dispatchID.x >= width || dispatchID.y >= height)
        return;

    float4 ssrtDiffuse = SSRTDiffuseTexture[dispatchID.xy];
    float4 albedo = AlbedoTexture[dispatchID.xy];
    float4 originalColor = ColorTextureRW[dispatchID.xy];

    float3 direct = ColorManagement::SceneToLinear(PreExposure::Decode(originalColor.xyz));
    float3 color = ColorManagement::LinearToScene(ssrtDiffuse.xyz * ColorManagement::SceneToLinear(albedo.xyz) + direct);
    ColorTextureRW[dispatchID.xy] = float4(PreExposure::Encode(color), originalColor.w);
}
