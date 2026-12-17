#include "Common/GBuffer.hlsli"

cbuffer RRFrame : register(b0)
{
	row_major float4x4 viewToClip;
	row_major float4x4 clipToView;
	uint2 inputSize;
	float farDepth;
	float pad;
};

Texture2D<float3> encodedNormals : register(t0);
Texture2D<float> sceneDepth : register(t1);
Texture2D<float4> scene : register(t2);
Texture2D<float2> motion : register(t3);
Texture2D<float3> albedo : register(t4);
Texture2D<float3> reflectance : register(t5);
RWTexture2D<float4> outColor : register(u0);
RWTexture2D<float> outDepth : register(u1);
RWTexture2D<float2> outMotion : register(u2);
RWTexture2D<float4> outAlbedo : register(u3);
RWTexture2D<float4> outSpecular : register(u4);
RWTexture2D<float4> normalRoughness : register(u5);
RWTexture2D<float> specularDistance : register(u6);

float3 ViewPosition(float2 uv, float z)
{
	float4 pos = mul(float4(uv * float2(2, -2) + float2(-1, 1), z, 1), clipToView);
	return pos.xyz / pos.w;
}

// Estimate the first visible reflection hit. Off-screen rays and depth discontinuities are misses.
float HitDistance(float3 origin, float3 normal)
{
	float3 ray = reflect(normalize(origin), normal);
	float stride = max(0.15, abs(origin.z) * 3.0 / inputSize.y);
	float travel = stride;
	float previous = 0;
	[loop] for (uint i = 0; i < 12; ++i) {
		float3 pointVS = origin + travel * ray;
		float4 clip = mul(float4(pointVS, 1), viewToClip);
		if (clip.w <= 0 || clip.z < 0 || clip.z > clip.w)
			break;
		float2 uv = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
		if (any(uv <= 0) || any(uv >= 1))
			break;
		float z = sceneDepth[uint2(uv * inputSize)];
		if (z != farDepth) {
			float3 hit = ViewPosition(uv, z);
			float gap = abs(pointVS.z) - abs(hit.z);
			if (gap >= 0 && previous < 0 && gap < stride)
				return min(length(hit - origin), 65504.0);
			previous = gap;
		} else {
			previous = 0;
		}
		stride *= 1.45;
		travel += stride;
	}
	return 0;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint2 p = id.xy;
	if (any(p >= inputSize))
		return;
	float3 packed = encodedNormals[p];
	float3 normal = GBuffer::DecodeNormal(packed.xy);
	float roughness = saturate(1 - packed.z);
	float z = sceneDepth[p];
	float distanceVS = 0;
	[branch] if (z != farDepth && roughness < 0.6)
		distanceVS = HitDistance(ViewPosition((float2(p) + 0.5) / inputSize, z), normal);
	outColor[p] = scene[p];
	outDepth[p] = z;
	outMotion[p] = motion[p];
	outAlbedo[p] = float4(saturate(albedo[p]), 1);
	outSpecular[p] = float4(saturate(reflectance[p]), 1);
	normalRoughness[p] = float4(normal, roughness);
	specularDistance[p] = distanceVS;
}
