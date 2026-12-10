#ifndef FABRIC_OIL_SHEEN_HLSLI
#define FABRIC_OIL_SHEEN_HLSLI

cbuffer FabricOilSheenCB : register(b13)
{
	// x=Enabled, y=NormalStrength, z=BaseGain, w=OpacityExponent
	float4 OilSurface;
	// x=FineWeight, y=FineRoughness, z=BroadRoughness, w=Anisotropy
	float4 OilLobes;
	// x=NativeSpecular(F0), y=Smoothness, z=FiberRotationRad, w=SpecularGain
	float4 OilOptics;
	// x=FineReflectionGain, y=BroadReflectionGain, z=BlackDye, w=EnvironmentGain
	float4 OilFinish;
	// x=AlphaReflectionPower, y=AlphaReflectionInfluence, z=SpecularAA, w=SuppressEmission
	float4 OilFabric;
	// x=EdgeOpacityStrength, y=EdgeOpacityPower, z=EdgeOpacityMaxPath, w=FrontOpacityScale
	float4 OilAngleOpacity;
	// x=FresnelOpacity, y=FresnelBaseOpacity, z=HighlightAmount, w=TimeSec
	float4 OilOpacityControl;
	float4 OilReserved;
}

namespace FabricOilSheen
{
	static const float PI = 3.14159265359;

	bool IsEnabled()
	{
		return OilSurface.x > 0.5;
	}

	bool IsHighlighted()
	{
		return OilOpacityControl.z > 0.01;
	}

	float GetEnvironmentGain()
	{
		return OilFinish.w;
	}

	float3 SafeNormalize(float3 v, float3 fallback)
	{
		float lenSq = dot(v, v);
		return (lenSq > 1e-10 && lenSq < 1e20) ? (v * rsqrt(lenSq)) : fallback;
	}

	void ApplySurfaceBase(inout float3 albedo, inout float3 N, float3 geoN, float3 V, float rawAlpha)
	{
		float baseGain = OilSurface.z;
		float blackDye = saturate(OilFinish.z);
		float3 tinted = albedo * baseGain;
		float3 nylonBlack = float3(0.0024, 0.0020, 0.0018);
		albedo = lerp(tinted, nylonBlack, blackDye);

		float edgeStr = saturate(OilAngleOpacity.x) * saturate(OilOpacityControl.x);
		if (edgeStr > 0.001) {
			float ndv = saturate(abs(dot(geoN, V)));
			float edgePow = clamp(OilAngleOpacity.y, 0.25, 8.0);
			float rim = pow(1.0 - ndv, edgePow);
			float darken = saturate(rim * edgeStr * (0.55 + 0.35 * saturate(OilOpacityControl.y)));
			albedo *= (1.0 - darken);
		}

		float normalStrength = saturate(OilSurface.y);
		N = SafeNormalize(lerp(geoN, N, normalStrength), geoN);
	}

	void BuildFiberFrame(float3 N, float3 rawT, out float3 T_rot, out float3 B_rot, out float2 specAAVar)
	{
		float3 fallbackAxis = (abs(N.z) < 0.999) ? float3(1.0, 0.0, 0.0) : float3(0.0, 0.0, 1.0);
		float3 fallbackT = SafeNormalize(cross(fallbackAxis, N), float3(1.0, 0.0, 0.0));
		float3 orthoT = rawT - N * dot(rawT, N);
		float3 T0 = SafeNormalize(orthoT, fallbackT);
		float3 B0 = SafeNormalize(cross(N, T0), float3(0.0, 1.0, 0.0));

		float s, c;
		sincos(OilOptics.z, s, c);
		T_rot = SafeNormalize(T0 * c + B0 * s, T0);
		B_rot = SafeNormalize(B0 * c - T0 * s, B0);

		float3 dNdx = ddx_coarse(N);
		float3 dNdy = ddy_coarse(N);
		float vx = dot(dNdx, T_rot);
		float vy = dot(dNdy, T_rot);
		float ux = dot(dNdx, B_rot);
		float uy = dot(dNdy, B_rot);
		float2 rawVar = float2(vx * vx + vy * vy, ux * ux + uy * uy) * 0.25;
		specAAVar = min(max(rawVar, 0.0) * max(OilFabric.z, 0.0), 0.02);
	}

	float EvalAnisoGGX(float NdotH, float TdotH, float BdotH, float NdotV, float TdotV, float BdotV, float NdotL, float TdotL, float BdotL, float2 aXY)
	{
		float2 hScaled = float2(TdotH, BdotH) / aXY;
		float denom = NdotH * NdotH + dot(hScaled, hScaled);
		float D = 1.0 / max(PI * aXY.x * aXY.y * denom * denom, 1e-6);
		float lambdaV = NdotL * length(float3(TdotV * aXY.x, BdotV * aXY.y, NdotV));
		float lambdaL = NdotV * length(float3(TdotL * aXY.x, BdotL * aXY.y, NdotL));
		float V = 0.5 / max(lambdaV + lambdaL, 1e-6);
		return D * V;
	}

	float3 EvaluateDirectSpecular(
		float3 N,
		float3 T_rot,
		float3 B_rot,
		float2 specAAVar,
		float3 V,
		float3 L,
		float3 lightColor,
		float shadow,
		float rawAlpha)
	{
		float NdotV = dot(N, V);
		float NdotL = dot(N, L);
		if (NdotV <= 1e-4 || NdotL <= 1e-4 || shadow <= 1e-4) {
			return 0.0.xxx;
		}
		float3 H = SafeNormalize(L + V, N);
		float NdotH = saturate(dot(N, H));
		float TdotH = dot(T_rot, H);
		float BdotH = dot(B_rot, H);
		float TdotV = dot(T_rot, V);
		float BdotV = dot(B_rot, V);
		float TdotL = dot(T_rot, L);
		float BdotL = dot(B_rot, L);

		float rFine = clamp(OilLobes.y, 0.055, 1.0);
		float rBroad = clamp(OilLobes.z, 0.055, 1.0);
		float aniso = clamp(OilLobes.w, -0.98, 0.98);
		float aBroad = rBroad * rBroad;
		float2 aBroadXY = min(sqrt(aBroad * aBroad + specAAVar), 1.0);
		float aFine = rFine * rFine;
		float2 aFineRaw = max(aFine * float2(1.0 + aniso, 1.0 - aniso), 0.02);
		float2 aFineXY = min(sqrt(aFineRaw * aFineRaw + specAAVar), 1.0);

		float broadDV = EvalAnisoGGX(NdotH, TdotH, BdotH, NdotV, TdotV, BdotV, NdotL, TdotL, BdotL, aBroadXY);
		float fineDV = EvalAnisoGGX(NdotH, TdotH, BdotH, NdotV, TdotV, BdotV, NdotL, TdotL, BdotL, aFineXY);

		float VdotH = saturate(dot(V, H));
		float om = 1.0 - VdotH;
		float om2 = om * om;
		float F0 = saturate(OilOptics.x);
		float F = F0 + (1.0 - F0) * (om2 * om2 * om);

		float fineWeight = saturate(OilLobes.x);
		float broadGain = max(OilFinish.y, 0.0);
		float fineGain = max(OilFinish.x, 0.0);
		float specGain = max(OilOptics.w, 0.0);
		float aPow = max(OilFabric.x, 0.05);
		float aInfl = saturate(OilFabric.y);
		float alphaMask = lerp(1.0, pow(saturate(rawAlpha), aPow), aInfl);
		float lobeSum = broadDV * (1.0 - fineWeight) * broadGain + fineDV * fineWeight * fineGain;
		float specScalar = lobeSum * F * NdotL * specGain * alphaMask * 2.5;
		return max(lightColor, 0.0.xxx) * shadow * specScalar;
	}

	// Lightweight single-lobe anisotropic specular for clustered/point light loops.
	float3 EvaluatePointSpecular(
		float3 N,
		float3 T_rot,
		float3 B_rot,
		float2 specAAVar,
		float3 V,
		float3 L,
		float3 lightColor,
		float shadow,
		float rawAlpha)
	{
		float NdotV = dot(N, V);
		float NdotL = dot(N, L);
		if (NdotV <= 1e-4 || NdotL <= 1e-4 || shadow <= 1e-4) {
			return 0.0.xxx;
		}
		float3 H = SafeNormalize(L + V, N);
		float NdotH = saturate(dot(N, H));
		float TdotH = dot(T_rot, H);
		float BdotH = dot(B_rot, H);

		float rFine = clamp(OilLobes.y, 0.055, 1.0);
		float aniso = clamp(OilLobes.w, -0.98, 0.98);
		float aFine = rFine * rFine;
		float2 aFineA = max(aFine * float2(1.0 + aniso, 1.0 - aniso), 0.02);
		float2 aXY = min(sqrt(aFineA * aFineA + specAAVar), 1.0);
		float2 hScaled = float2(TdotH, BdotH) / aXY;
		float denom = NdotH * NdotH + dot(hScaled, hScaled);
		float D = 1.0 / max(PI * aXY.x * aXY.y * denom * denom, 1e-6);
		float om = 1.0 - saturate(dot(V, H));
		float om2 = om * om;
		float F0 = saturate(OilOptics.x);
		float F = F0 + (1.0 - F0) * (om2 * om2 * om);
		float gain = (max(OilFinish.x, 0.0) * saturate(OilLobes.x) + max(OilFinish.y, 0.0) * (1.0 - saturate(OilLobes.x))) * max(OilOptics.w, 0.0);
		float specScalar = D * 0.25 * F * NdotL * gain * 2.0;
		return max(lightColor, 0.0.xxx) * shadow * specScalar;
	}

	float3 EvaluateAmbientSheen(
		float3 N,
		float3 T_rot,
		float3 B_rot,
		float3 V,
		float3 ambientColor,
		float rawAlpha)
	{
		float NdotV = saturate(dot(N, V));
		float3 softL = SafeNormalize(V + float3(0.0, 0.0, 0.35), V);
		float3 H = SafeNormalize(softL + V, N);
		float NdotH = saturate(dot(N, H));
		float TdotH = dot(T_rot, H);
		float BdotH = dot(B_rot, H);

		float rFine = clamp(OilLobes.y, 0.055, 1.0);
		float aniso = clamp(OilLobes.w, -0.98, 0.98);
		float aFine = rFine * rFine;
		float2 aXY = max(aFine * float2(1.0 + aniso, 1.0 - aniso), 0.04);
		float2 hScaled = float2(TdotH, BdotH) / aXY;
		float denom = NdotH * NdotH + dot(hScaled, hScaled);
		float finePeak = saturate(1.0 / max(denom * denom * 8.0, 1.0));
		float rBroad = clamp(OilLobes.z, 0.055, 1.0);
		float broadPeak = pow(NdotH, lerp(24.0, 3.0, rBroad));
		float om = 1.0 - NdotV;
		float F0 = saturate(OilOptics.x);
		float fresnel = F0 + (1.0 - F0) * (om * om * om * om * om);
		float fineWeight = saturate(OilLobes.x);
		float fineGain = max(OilFinish.x, 0.0);
		float broadGain = max(OilFinish.y, 0.0);
		float envGain = max(OilFinish.w, 0.0);
		float specGain = max(OilOptics.w, 0.0);
		float aPow = max(OilFabric.x, 0.05);
		float aInfl = saturate(OilFabric.y);
		float alphaMask = lerp(1.0, pow(saturate(rawAlpha), aPow), aInfl);
		float sheen = (finePeak * fineWeight * fineGain * 0.45 + broadPeak * (1.0 - fineWeight) * broadGain * 0.25)
			* (0.35 + fresnel * 3.0) * envGain * specGain * alphaMask;
		return max(ambientColor, 0.02.xxx) * sheen;
	}

	float ComputeGrazingAlpha(float rawAlpha, float3 N, float3 V)
	{
		float baseAlpha = pow(saturate(rawAlpha), max(OilSurface.w, 0.25));
		if (baseAlpha <= 1e-4) {
			return 0.0;
		}
		float ndv = min(abs(dot(N, V)), 1.0);
		float frontScale = saturate(OilAngleOpacity.w);
		float edgeStr = saturate(OilAngleOpacity.x);
		float edgePow = clamp(OilAngleOpacity.y, 0.25, 8.0);
		float maxPath = clamp(OilAngleOpacity.z, 1.0, 16.0);
		float frontAlpha = baseAlpha * frontScale;
		float finalAlpha = frontAlpha;
		if (edgeStr > 0.0 && frontAlpha > 0.0 && frontAlpha < 1.0) {
			float invNdv = 1.0 / max(ndv, 0.0001);
			float path = min(maxPath, pow(invNdv, edgePow));
			float effPath = lerp(1.0, path, edgeStr);
			finalAlpha = 1.0 - pow(1.0 - frontAlpha, effPath);
		}
		float baseCover = saturate(OilOpacityControl.y);
		float totalAmt = saturate(OilOpacityControl.x);
		float covered = finalAlpha + (1.0 - finalAlpha) * baseCover;
		return saturate(lerp(frontAlpha, covered, totalAmt));
	}

	void ApplyHighlightOverlay(inout float3 color)
	{
		if (IsHighlighted()) {
			float pulse = 0.45 + 0.35 * sin(OilOpacityControl.w * 6.5);
			float3 tint = float3(0.08, 0.95, 1.0);
			color = lerp(color, tint, pulse * OilOpacityControl.z);
		}
	}
}

#endif
