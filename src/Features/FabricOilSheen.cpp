#include "FabricOilSheen.h"

#include "CSEditor/Browser/BrowserWidgets.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "IconsTabler.h"
#include "State.h"
#include "Utils/FileSystem.h"
#include "Utils/Format.h"
#include "Utils/Serialize.h"

#include <DirectXTex.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <format>
#include <imgui_stdlib.h>
#include <numbers>
#include <string_view>

#define I18N_KEY_PREFIX "feature.fabric_oil_sheen."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	FabricOilSheen::Preset,
	name,
	fineReflectionGain,
	broadReflectionGain,
	specularGain,
	environmentGain,
	fineRoughness,
	broadRoughness,
	fineWeight,
	anisotropy,
	fiberRotationDegrees,
	nativeSpecular,
	fresnelBaseOpacity,
	fresnelOpacity,
	edgeOpacityStrength,
	edgeOpacityPower,
	edgeOpacityMaxPath,
	frontOpacityScale,
	opacityExponent,
	blackDye,
	baseGain,
	normalStrength,
	specularAA,
	knitCustomPath,
	knitStrength,
	knitScale,
	knitRotationDegrees,
	knitTargetStd,
	knitFlipY,
	aoStrength);

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	FabricOilSheen::TargetRule,
	shapeName,
	diffuseFilter,
	displayName,
	presetName,
	enabled);

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	FabricOilSheen::Settings,
	globalEnabled,
	playerOnlyEffect,
	toggleKey,
	presets,
	rules);

namespace
{
	constexpr const char* DEFAULT_PRESET_NAME = "Classic Black Oil";

	float Clamp01(float a_value, float a_fallback) { return Util::ClampFinite(a_value, a_fallback, 0.0f, 1.0f); }
	float Clamp(float a_value, float a_fallback, float a_min, float a_max) { return Util::ClampFinite(a_value, a_fallback, a_min, a_max); }

	void SanitizePreset(FabricOilSheen::Preset& a_preset)
	{
		a_preset.fineReflectionGain = Clamp(a_preset.fineReflectionGain, 1.0f, 0.0f, 20.0f);
		a_preset.broadReflectionGain = Clamp(a_preset.broadReflectionGain, 0.5f, 0.0f, 20.0f);
		a_preset.specularGain = Clamp(a_preset.specularGain, 1.0f, 0.0f, 20.0f);
		a_preset.environmentGain = Clamp(a_preset.environmentGain, 0.5f, 0.0f, 20.0f);
		a_preset.fineRoughness = Clamp(a_preset.fineRoughness, 0.08f, 0.055f, 1.0f);
		a_preset.broadRoughness = Clamp(a_preset.broadRoughness, 0.35f, 0.055f, 1.0f);
		a_preset.fineWeight = Clamp01(a_preset.fineWeight, 0.6f);
		a_preset.anisotropy = Clamp(a_preset.anisotropy, 0.5f, -0.98f, 0.98f);
		a_preset.fiberRotationDegrees = Clamp(a_preset.fiberRotationDegrees, 0.0f, -360.0f, 360.0f);
		a_preset.nativeSpecular = Clamp01(a_preset.nativeSpecular, 0.04f);
		a_preset.fresnelBaseOpacity = Clamp01(a_preset.fresnelBaseOpacity, 0.5f);
		a_preset.fresnelOpacity = Clamp01(a_preset.fresnelOpacity, 0.0f);
		a_preset.edgeOpacityStrength = Clamp01(a_preset.edgeOpacityStrength, 0.5f);
		a_preset.edgeOpacityPower = Clamp(a_preset.edgeOpacityPower, 1.0f, 0.25f, 8.0f);
		a_preset.edgeOpacityMaxPath = Clamp(a_preset.edgeOpacityMaxPath, 4.0f, 1.0f, 16.0f);
		a_preset.frontOpacityScale = Clamp01(a_preset.frontOpacityScale, 1.0f);
		a_preset.opacityExponent = Clamp(a_preset.opacityExponent, 1.0f, 0.25f, 16.0f);
		a_preset.blackDye = Clamp01(a_preset.blackDye, 0.0f);
		a_preset.baseGain = Clamp(a_preset.baseGain, 1.0f, 0.0f, 20.0f);
		a_preset.normalStrength = Clamp01(a_preset.normalStrength, 0.5f);
		a_preset.specularAA = Clamp(a_preset.specularAA, 1.0f, 0.0f, 20.0f);
		a_preset.knitStrength = Clamp01(a_preset.knitStrength, 0.0f);
		a_preset.knitScale = Clamp(a_preset.knitScale, 0.2f, 0.01f, 10.0f);
		a_preset.knitRotationDegrees = Clamp(a_preset.knitRotationDegrees, 0.0f, -360.0f, 360.0f);
		a_preset.knitTargetStd = Clamp(a_preset.knitTargetStd, 0.25f, 0.01f, 1.0f);
		a_preset.aoStrength = Clamp01(a_preset.aoStrength, 0.0f);
	}

	const std::filesystem::path kKnitCustomFolder = std::filesystem::path(L"Data") / L"Shaders" / L"Stocking" / L"Custom";

	/** @brief Uploaded at t99: texel 0 = knit strength, knit scale, rotation (rad), AO strength. */
	std::array<float, 32> BuildPresetDataValues(const FabricOilSheen::Preset& a_preset)
	{
		std::array<float, 32> values{};
		values[0] = a_preset.knitStrength;
		values[1] = a_preset.knitScale;
		values[2] = a_preset.knitRotationDegrees * (std::numbers::pi_v<float> / 180.0f);
		values[3] = a_preset.aoStrength;
		return values;
	}

	// Normal maps are frequently BC-compressed, sRGB or BGRA, so pick a conversion path per source.
	HRESULT CopyKnitPixelsToRgba8(const DirectX::ScratchImage& a_source, DirectX::ScratchImage& a_result)
	{
		const auto& meta = a_source.GetMetadata();
		const auto* src = a_source.GetImage(0, 0, 0);
		if (!src || !src->pixels) {
			return E_INVALIDARG;
		}

		HRESULT hr = a_result.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, meta.width, meta.height, 1, 1);
		if (FAILED(hr)) {
			return hr;
		}
		const auto* dst = a_result.GetImage(0, 0, 0);
		if (!dst || !dst->pixels) {
			return E_POINTER;
		}

		const bool bgra = meta.format == DXGI_FORMAT_B8G8R8A8_UNORM || meta.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
		                  meta.format == DXGI_FORMAT_B8G8R8X8_UNORM;
		const bool tenBit = meta.format == DXGI_FORMAT_R10G10B10A2_UNORM;
		if (!bgra && !tenBit && meta.format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && meta.format != DXGI_FORMAT_R8G8B8A8_UNORM) {
			return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
		}

		for (std::size_t y = 0; y < meta.height; ++y) {
			const auto* srcRow = src->pixels + y * src->rowPitch;
			auto* dstRow = dst->pixels + y * dst->rowPitch;
			for (std::size_t x = 0; x < meta.width; ++x) {
				std::uint8_t r = 0, g = 0, b = 0, a = 255;
				if (tenBit) {
					const auto value = reinterpret_cast<const std::uint32_t*>(srcRow)[x];
					r = static_cast<std::uint8_t>(((value >> 0) & 0x3FF) >> 2);
					g = static_cast<std::uint8_t>(((value >> 10) & 0x3FF) >> 2);
					b = static_cast<std::uint8_t>(((value >> 20) & 0x3FF) >> 2);
					a = static_cast<std::uint8_t>(((value >> 30) & 0x3) * 85);
				} else {
					const auto* px = srcRow + x * 4;
					if (bgra) {
						b = px[0];
						g = px[1];
						r = px[2];
						a = px[3];
					} else {
						r = px[0];
						g = px[1];
						b = px[2];
						a = px[3];
					}
				}
				dstRow[x * 4 + 0] = r;
				dstRow[x * 4 + 1] = g;
				dstRow[x * 4 + 2] = b;
				dstRow[x * 4 + 3] = a;
			}
		}
		return S_OK;
	}

	// Reads any normal map into a plain R8G8B8A8_UNORM copy.
	HRESULT LoadKnitImageRgba8(const std::filesystem::path& a_path, DirectX::ScratchImage& a_source, DirectX::ScratchImage& a_result)
	{
		const bool isDds = Util::ToLower(Util::PathHelpers::ToUtf8(a_path.extension())) == ".dds";
		HRESULT hr = isDds ? DirectX::LoadFromDDSFile(a_path.c_str(), DirectX::DDS_FLAGS_NONE, nullptr, a_source) :
		                     DirectX::LoadFromWICFile(a_path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, a_source);
		if (FAILED(hr)) {
			// Files are frequently mislabelled (.jpg that is really DDS and vice versa).
			DirectX::ScratchImage retry;
			const HRESULT hr2 = isDds ? DirectX::LoadFromWICFile(a_path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, retry) :
			                            DirectX::LoadFromDDSFile(a_path.c_str(), DirectX::DDS_FLAGS_NONE, nullptr, retry);
			if (FAILED(hr2)) {
				logger::error("[FabricOilSheen] normal map read failed for {} (dds=0x{:08X}, wic=0x{:08X})", Util::PathHelpers::ToUtf8(a_path),
					static_cast<std::uint32_t>(isDds ? hr : hr2), static_cast<std::uint32_t>(isDds ? hr2 : hr));
				return hr2;
			}
			a_source = std::move(retry);
		}

		const auto& meta = a_source.GetMetadata();
		const DXGI_FORMAT format = meta.format;

		if (DirectX::IsCompressed(format)) {
			hr = DirectX::Decompress(a_source.GetImages(), a_source.GetImageCount(), meta, DXGI_FORMAT_R8G8B8A8_UNORM, a_result);
			if (FAILED(hr)) {
				logger::error("[FabricOilSheen] normal map decompress failed 0x{:08X}", static_cast<std::uint32_t>(hr));
				return hr;
			}
			return S_OK;
		}

		hr = DirectX::Convert(a_source.GetImages(), a_source.GetImageCount(), meta, DXGI_FORMAT_R8G8B8A8_UNORM,
			DirectX::TEX_FILTER_DEFAULT, 0, a_result);
		if (SUCCEEDED(hr)) {
			return S_OK;
		}
		// sRGB sources (JPEG / many PNGs) need the explicit conversion flags.
		hr = DirectX::Convert(a_source.GetImages(), a_source.GetImageCount(), meta, DXGI_FORMAT_R8G8B8A8_UNORM,
			static_cast<DirectX::TEX_FILTER_FLAGS>(DirectX::TEX_FILTER_DEFAULT | DirectX::TEX_FILTER_SRGB_IN | DirectX::TEX_FILTER_SRGB_OUT),
			0, a_result);
		if (SUCCEEDED(hr)) {
			return S_OK;
		}

		// Last resort: swizzle the 32-bit layouts by hand (a normal map needs no gamma maths).
		hr = CopyKnitPixelsToRgba8(a_source, a_result);
		if (FAILED(hr)) {
			logger::error("[FabricOilSheen] unsupported normal map format {} for {}", static_cast<int>(format), Util::PathHelpers::ToUtf8(a_path));
		}
		return hr;
	}

	// Dominant period (in texels) of a normal map, from the autocorrelation of its column-averaged profile.
	float EstimateKnitPeriod(const std::uint8_t* a_pixels, std::size_t a_width, std::size_t a_height, std::size_t a_rowPitch, std::size_t a_channel)
	{
		if (!a_pixels || a_width < 8 || a_height < 4) {
			return 0.0f;
		}

		std::vector<float> profile(a_width, 0.0f);
		for (std::size_t y = 0; y < a_height; ++y) {
			const std::uint8_t* row = a_pixels + y * a_rowPitch;
			for (std::size_t x = 0; x < a_width; ++x) {
				profile[x] += static_cast<float>(row[x * 4 + a_channel]);
			}
		}

		float mean = 0.0f;
		for (auto& value : profile) {
			value /= static_cast<float>(a_height);
			mean += value;
		}
		mean /= static_cast<float>(profile.size());
		for (auto& value : profile) {
			value -= mean;
		}

		double energy = 0.0;
		for (float value : profile) {
			energy += static_cast<double>(value) * value;
		}
		if (energy <= 1e-6) {
			return 0.0f;
		}

		const std::size_t maxLag = a_width / 2;
		float bestLag = 0.0f;
		double bestScore = 0.0;
		for (std::size_t lag = 2; lag < maxLag; ++lag) {
			double sum = 0.0;
			for (std::size_t x = 0; x + lag < a_width; ++x) {
				sum += static_cast<double>(profile[x]) * profile[x + lag];
			}
			const double score = sum / energy;
			if (score > bestScore) {
				bestScore = score;
				bestLag = static_cast<float>(lag);
			}
		}
		return bestScore > 0.25 ? bestLag : 0.0f;
	}
}

void FabricOilSheen::RestoreDefaultSettings()
{
	settings = {};
	Preset preset;
	preset.name = DEFAULT_PRESET_NAME;
	settings.presets.push_back(preset);
	SyncPresetTextures();
}

void FabricOilSheen::LoadSettings(json& o_json)
{
	settings = o_json;

	for (auto& preset : settings.presets)
		SanitizePreset(preset);

	if (settings.presets.empty()) {
		Preset preset;
		preset.name = DEFAULT_PRESET_NAME;
		settings.presets.push_back(preset);
	}
	// Loaded settings may carry a different knit target strength; reload the custom weaves.
	presetKnitSnapshots.clear();
	SyncPresetTextures();
}

void FabricOilSheen::SaveSettings(json& o_json)
{
	o_json = settings;
}

const FabricOilSheen::Preset* FabricOilSheen::FindPreset(const std::string& a_name) const
{
	for (const auto& preset : settings.presets) {
		if (preset.name == a_name)
			return &preset;
	}
	return nullptr;
}

FabricOilSheen::CbData FabricOilSheen::MakeCbData(const Preset& a_preset, bool a_enabled, float a_timeSec, float a_highlight)
{
	CbData cb{};
	const float enabled = a_enabled ? 1.0f : 0.0f;
	const float fiberRotationRad = a_preset.fiberRotationDegrees * (std::numbers::pi_v<float> / 180.0f);

	cb.OilSurface = float4(enabled, a_preset.normalStrength, a_preset.baseGain, a_preset.opacityExponent);
	cb.OilLobes = float4(a_preset.fineWeight, a_preset.fineRoughness, a_preset.broadRoughness, a_preset.anisotropy);
	// Fixed defaults for params StockingOil keeps out of its UI: Smoothness=0.5,
	// AlphaReflectionPower=1.0, AlphaReflectionInfl=1.0, SuppressEmission=0.0.
	cb.OilOptics = float4(a_preset.nativeSpecular, 0.5f, fiberRotationRad, a_preset.specularGain);
	cb.OilFinish = float4(a_preset.fineReflectionGain, a_preset.broadReflectionGain, a_preset.blackDye, a_preset.environmentGain);
	cb.OilFabric = float4(1.0f, 1.0f, a_preset.specularAA, 0.0f);
	cb.OilAngleOpacity = float4(a_preset.edgeOpacityStrength, a_preset.edgeOpacityPower, a_preset.edgeOpacityMaxPath, a_preset.frontOpacityScale);
	cb.OilOpacityControl = float4(a_preset.fresnelOpacity, a_preset.fresnelBaseOpacity, a_highlight, a_timeSec);
	cb.OilReserved = float4(a_preset.knitStrength, a_preset.knitScale,
		a_preset.knitRotationDegrees * (std::numbers::pi_v<float> / 180.0f), a_preset.aoStrength);
	return cb;
}

void FabricOilSheen::SetupResources()
{
	// One float4 per element: the shader declares StructuredBuffer<float4> (stride 16),
	// and CbData is 8 contiguous float4s, so element i reads field i.
	static_assert(sizeof(CbData) == sizeof(float4) * 8);
	oilSB = std::make_unique<StructuredBuffer>(StructuredBufferDesc<float4>(8u, true), 8u, "FabricOilSheenParams");
	oilSB->CreateSRV();
	oilSBDisabled = std::make_unique<StructuredBuffer>(StructuredBufferDesc<float4>(8u, true), 8u, "FabricOilSheenParamsDisabled");
	oilSBDisabled->CreateSRV();

	// The disabled buffer is immutable after setup: Enabled=0 makes every shader
	// branch short-circuit, so unmatched passes only pay for one pointer swap.
	Preset disabled{};
	const CbData disabledData = MakeCbData(disabled, false, 0.0f);
	oilSBDisabled->Update(&disabledData, sizeof(CbData));

	currentCB = disabledData;
	oilSB->Update(&currentCB, sizeof(CbData));
	lastUploadedPreset = nullptr;
	lastUploadedEnabled = false;

	// Attached textures are recreated with the device. A 1x1 neutral weave normal
	// (alpha = AO mask 0) keeps t101 defined when a preset has no custom weave.
	presetDataTextures.clear();
	presetKnitTextures.clear();
	presetDataSnapshots.clear();
	presetKnitSnapshots.clear();
	currentDataTexture = nullptr;
	currentKnitTexture = nullptr;
	knitNeutral.reset();

	if (auto* device = globals::d3d::device) {
		const std::uint8_t pixel[4] = { 128, 128, 255, 0 };
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = 1;
		desc.Height = 1;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc = { 1, 0 };
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA data{};
		data.pSysMem = pixel;
		data.SysMemPitch = sizeof(pixel);
		ID3D11Texture2D* texture = nullptr;
		if (SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture))) {
			auto wrapped = std::make_unique<Texture2D>(texture, "FabricOilSheen::NeutralKnit");
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
			srv.Format = desc.Format;
			srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srv.Texture2D.MostDetailedMip = 0;
			srv.Texture2D.MipLevels = 1;
			wrapped->CreateSRV(srv);
			knitNeutral = std::move(wrapped);
		} else {
			logger::error("[FabricOilSheen] failed to create neutral knit texture");
		}
	}
	RefreshCustomNormals();
	SyncPresetTextures();
}

void FabricOilSheen::ClearShaderCache()
{
	// No compile-time shader resources owned by this feature.
}

void FabricOilSheen::BindPassTextures()
{
	// The preset buffer (t100) is bound for every pass so unmatched draws cannot inherit
	// stale Enabled=1. Attached textures (t99 parameter data, t101 custom weave normal)
	// are only bound for matched passes.
	if (!loaded || !oilSB || !oilSBDisabled)
		return;
	auto* context = globals::d3d::context;
	ID3D11ShaderResourceView* oilSrv = (currentEnabled ? oilSB : oilSBDisabled)->SRV(0);
	context->PSSetShaderResources(100, 1, &oilSrv);
	if (!currentEnabled)
		return;
	ID3D11ShaderResourceView* dataSrv = currentDataTexture ? currentDataTexture->srv.get() : nullptr;
	context->PSSetShaderResources(99, 1, &dataSrv);
	const Texture2D* knit = currentKnitTexture ? currentKnitTexture : knitNeutral.get();
	ID3D11ShaderResourceView* knitSrv = knit ? knit->srv.get() : nullptr;
	context->PSSetShaderResources(101, 1, &knitSrv);
}

namespace
{
	bool ContainsIgnoreCase(std::string_view a_haystack, std::string_view a_needle)
	{
		if (a_needle.empty())
			return true;
		if (a_needle.size() > a_haystack.size())
			return false;
		return std::search(a_haystack.begin(), a_haystack.end(), a_needle.begin(), a_needle.end(),
			[](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }) != a_haystack.end();
	}

	std::string_view GetDiffusePath(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry)
			return {};
		auto& property = a_geometry->GetGeometryRuntimeData().shaderProperty;
		if (!property || property->GetRTTI() != globals::rtti::BSLightingShaderPropertyRTTI.get())
			return {};
		auto* lighting = static_cast<RE::BSLightingShaderProperty*>(property.get());
		auto* material = static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material);
		const char* path = material && material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
		return path ? path : "";
	}

	std::string_view GetDiffusePath(RE::BSRenderPass* a_pass)
	{
		return a_pass ? GetDiffusePath(a_pass->geometry) : "";
	}

	std::string_view GetNormalPath(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry)
			return {};
		auto& property = a_geometry->GetGeometryRuntimeData().shaderProperty;
		if (!property || property->GetRTTI() != globals::rtti::BSLightingShaderPropertyRTTI.get())
			return {};
		auto* lighting = static_cast<RE::BSLightingShaderProperty*>(property.get());
		auto* material = static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material);
		const char* path = material && material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kNormal) : nullptr;
		return path ? path : "";
	}

	bool IsOwnedByPlayer(RE::BSRenderPass* a_pass)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_pass || !a_pass->geometry)
			return false;
		// Walk the parent chain looking for an actor user-data that owns this geometry,
		// mirroring Skin::Runtime::Surfaces::Owner().
		for (auto* object = static_cast<RE::NiAVObject*>(a_pass->geometry); object; object = object->parent) {
			if (auto* userData = object->GetUserData())
				if (auto* actor = userData->As<RE::Actor>(); actor == player)
					return true;
		}
		return false;
	}
}

void FabricOilSheen::ScanEquippedArmors()
{
	equippedArmors.clear();

	auto* player = RE::PlayerCharacter::GetSingleton();
	if (!player)
		return;
	const auto& biped = player->GetBiped(false);
	if (!biped)
		return;

	// Only TESObjectARMO items are garments; the naked body, hair, face and eyes live
	// in non-armor slots (item == nullptr or a non-armor form), so they are skipped.
	for (int slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
		const auto& object = biped->objects[slot];
		auto* armor = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
		if (!armor)
			continue;

		ArmorEntry entry;
		entry.slot = slot;
		const char* name = armor->GetName();
		entry.name = name ? name : "";
		if (object.partClone) {
			RE::BSVisit::TraverseScenegraphGeometries(object.partClone.get(), [&](RE::BSGeometry* geometry) {
				if (!geometry)
					return RE::BSVisit::BSVisitControl::kContinue;
				ArmorPart part;
				part.shape = geometry->name.c_str();
				part.texture = std::string(GetDiffusePath(geometry));
				part.normalTexture = std::string(GetNormalPath(geometry));
				if (!part.normalTexture.empty() && std::find(entry.normalTextures.begin(), entry.normalTextures.end(), part.normalTexture) == entry.normalTextures.end())
					entry.normalTextures.push_back(part.normalTexture);
				entry.parts.push_back(std::move(part));
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		equippedArmors.push_back(std::move(entry));
	}

	lastScanFrame = globals::state->frameCount;
}

void FabricOilSheen::RefreshEquippedArmors()
{
	ScanEquippedArmors();
	PruneMatchCache();
	lastUploadedPreset = nullptr;
}

bool FabricOilSheen::RuleMatchesEquipped(const TargetRule& a_rule) const
{
	// A rule without filters matches every garment, so it has no concrete gear to
	// look for and stays visible.
	if (a_rule.shapeName.empty() && a_rule.diffuseFilter.empty())
		return true;

	// Same substring semantics as MatchPreset(): a non-empty filter must match the
	// corresponding part field, matching being case-insensitive.
	for (const auto& entry : equippedArmors) {
		for (const auto& part : entry.parts) {
			if (!a_rule.shapeName.empty() && !ContainsIgnoreCase(part.shape, a_rule.shapeName))
				continue;
			if (!a_rule.diffuseFilter.empty() && !ContainsIgnoreCase(part.texture, a_rule.diffuseFilter))
				continue;
			return true;
		}
	}
	return false;
}

const FabricOilSheen::Preset* FabricOilSheen::MatchPreset(RE::BSRenderPass* a_pass) const
{
	if (!a_pass || !a_pass->geometry || settings.rules.empty())
		return nullptr;

	const void* key = a_pass->geometry;
	if (auto it = matchCache.find(key); it != matchCache.end())
		return it->second;

	// Non-skinned geometry is never a valid target (body Parts, eyes, hair, etc.).
	const bool skinned = a_pass->geometry->GetGeometryRuntimeData().skinInstance != nullptr;
	if (!skinned)
		return nullptr;

	const std::string_view shapeName = a_pass->geometry->name.c_str();
	const std::string_view diffuse = GetDiffusePath(a_pass);
	if (shapeName.empty() && diffuse.empty())
		return nullptr;

	const bool playerOwned = IsOwnedByPlayer(a_pass);
	if (settings.playerOnlyEffect && !playerOwned)
		return nullptr;

	const Preset* result = nullptr;
	for (const auto& rule : settings.rules) {
		if (!rule.enabled)
			continue;
		bool matched = true;
		if (!rule.shapeName.empty()) {
			if (shapeName.empty() || !ContainsIgnoreCase(shapeName, rule.shapeName)) {
				matched = false;
			}
		}
		if (matched && !rule.diffuseFilter.empty()) {
			if (diffuse.empty() || !ContainsIgnoreCase(diffuse, rule.diffuseFilter)) {
				matched = false;
			}
		}
		if (!matched)
			continue;
		result = FindPreset(rule.presetName);
		break;
	}

	matchCache.emplace(key, result);
	return result;
}

void FabricOilSheen::PruneMatchCache()
{
	matchCache.clear();
	matchCacheCalls = 0;
}

void FabricOilSheen::RefreshCustomNormals()
{
	customNormals.clear();
	customNormalsScanned = true;

	std::error_code ec;
	std::filesystem::create_directories(kKnitCustomFolder, ec);
	std::filesystem::directory_iterator it(kKnitCustomFolder, std::filesystem::directory_options::skip_permission_denied, ec);
	if (ec) {
		logger::warn("[FabricOilSheen] cannot open Data/Shaders/Stocking/Custom");
		return;
	}
	for (const auto& entry : it) {
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc)) {
			continue;
		}
		const std::string extension = Util::ToLower(Util::PathHelpers::ToUtf8(entry.path().extension()));
		if (extension != ".dds" && extension != ".png" && extension != ".jpg" && extension != ".jpeg") {
			continue;
		}
		customNormals.push_back(Util::PathHelpers::ToUtf8(entry.path().filename()));
	}
	std::sort(customNormals.begin(), customNormals.end());
	// Retry custom weave loads on the next sync so a file added or fixed on disk is picked up.
	presetKnitSnapshots.clear();
}

std::unique_ptr<Texture2D> FabricOilSheen::CreatePresetDataTexture(const Preset& a_preset) const
{
	auto* device = globals::d3d::device;
	if (!device) {
		return nullptr;
	}

	const auto values = BuildPresetDataValues(a_preset);

	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = 8;
	desc.Height = 1;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	desc.SampleDesc = { 1, 0 };
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA data{};
	data.pSysMem = values.data();
	data.SysMemPitch = sizeof(float) * 4 * 8;

	ID3D11Texture2D* texture = nullptr;
	if (FAILED(device->CreateTexture2D(&desc, &data, &texture))) {
		logger::error("[FabricOilSheen] failed to create data texture for '{}'", a_preset.name);
		return nullptr;
	}

	auto wrapped = std::make_unique<Texture2D>(texture, "FabricOilSheen::Params");
	D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MostDetailedMip = 0;
	srv.Texture2D.MipLevels = 1;
	wrapped->CreateSRV(srv);
	return wrapped;
}

bool FabricOilSheen::LoadCustomKnit(const Preset& a_preset)
{
	auto* device = globals::d3d::device;
	if (!device) {
		return false;
	}
	presetKnitTextures.erase(a_preset.name);
	if (a_preset.knitCustomPath.empty()) {
		return false;
	}

	DirectX::ScratchImage source;
	DirectX::ScratchImage rgba;
	const std::filesystem::path path = Util::PathHelpers::FromUtf8(a_preset.knitCustomPath);

	HRESULT hr = LoadKnitImageRgba8(path, source, rgba);
	if (FAILED(hr)) {
		logger::error("[FabricOilSheen] custom knit '{}' read/convert failed (0x{:08X})", a_preset.knitCustomPath, static_cast<std::uint32_t>(hr));
		return false;
	}

	const auto* image = rgba.GetImage(0, 0, 0);
	if (!image || !image->pixels || image->width < 4 || image->height < 4) {
		logger::warn("[FabricOilSheen] custom knit '{}' has no usable image data", a_preset.knitCustomPath);
		return false;
	}
	auto* pixels = image->pixels;
	const std::size_t width = image->width;
	const std::size_t height = image->height;
	const std::size_t pitch = image->rowPitch;

	// Measure current strength (xy treated as [-1,1]).
	double sumX = 0.0, sumY = 0.0, sumXX = 0.0, sumYY = 0.0;
	const std::size_t count = width * height;
	for (std::size_t y = 0; y < height; ++y) {
		const std::uint8_t* row = pixels + y * pitch;
		for (std::size_t x = 0; x < width; ++x) {
			const double nx = (static_cast<double>(row[x * 4 + 0]) / 255.0) * 2.0 - 1.0;
			const double ny = (static_cast<double>(row[x * 4 + 1]) / 255.0) * 2.0 - 1.0;
			sumX += nx;
			sumY += ny;
			sumXX += nx * nx;
			sumYY += ny * ny;
		}
	}
	const double meanX = sumX / static_cast<double>(count);
	const double meanY = sumY / static_cast<double>(count);
	const double stdX = std::sqrt(std::max(sumXX / static_cast<double>(count) - meanX * meanX, 0.0));
	const double stdY = std::sqrt(std::max(sumYY / static_cast<double>(count) - meanY * meanY, 0.0));
	const double measuredStd = std::max(0.5 * (stdX + stdY), 1e-4);
	const double gain = std::clamp(static_cast<double>(a_preset.knitTargetStd) / measuredStd, 0.05, 20.0);

	// Normalise the amplitude, optional Y flip, rebuild Z.
	for (std::size_t y = 0; y < height; ++y) {
		std::uint8_t* row = pixels + y * pitch;
		for (std::size_t x = 0; x < width; ++x) {
			double nx = (static_cast<double>(row[x * 4 + 0]) / 255.0) * 2.0 - 1.0;
			double ny = (static_cast<double>(row[x * 4 + 1]) / 255.0) * 2.0 - 1.0;
			nx *= gain;
			ny = (a_preset.knitFlipY ? -ny : ny) * gain;
			const double xy2 = std::min(nx * nx + ny * ny, 0.999);
			const double nz = std::sqrt(1.0 - xy2);
			row[x * 4 + 0] = static_cast<std::uint8_t>(std::clamp(nx * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5);
			row[x * 4 + 1] = static_cast<std::uint8_t>(std::clamp(ny * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5);
			row[x * 4 + 2] = static_cast<std::uint8_t>(std::clamp(nz * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5);
			row[x * 4 + 3] = 255;
		}
	}

	// Bake the weave AO mask from the processed normal's concavity into the unused alpha
	// channel. The negative divergence of tangent-space XY is positive in pits/creases.
	{
		std::vector<float> curvature(count, 0.0f);
		double sumSq = 0.0;
		auto readNx = [&](std::size_t x, std::size_t y) {
			const std::uint8_t* r = pixels + y * pitch;
			return static_cast<float>(r[x * 4 + 0]) / 255.0f * 2.0f - 1.0f;
		};
		auto readNy = [&](std::size_t x, std::size_t y) {
			const std::uint8_t* r = pixels + y * pitch;
			return static_cast<float>(r[x * 4 + 1]) / 255.0f * 2.0f - 1.0f;
		};
		for (std::size_t y = 0; y < height; ++y) {
			const std::size_t yPrev = (y + height - 1) % height;
			const std::size_t yNext = (y + 1) % height;
			for (std::size_t x = 0; x < width; ++x) {
				const std::size_t xPrev = (x + width - 1) % width;
				const std::size_t xNext = (x + 1) % width;
				const float curv = -0.5f * ((readNx(xNext, y) - readNx(xPrev, y)) + (readNy(x, yNext) - readNy(x, yPrev)));
				curvature[y * width + x] = curv;
				sumSq += static_cast<double>(curv) * static_cast<double>(curv);
			}
		}
		const double rms = std::sqrt(sumSq / static_cast<double>(count));
		// Keep some dependence on the processed normal strength, then normalise the shape.
		const double amplitude = std::clamp(static_cast<double>(a_preset.knitTargetStd) / 0.25, 0.25, 1.5);
		for (std::size_t y = 0; y < height; ++y) {
			std::uint8_t* row = pixels + y * pitch;
			for (std::size_t x = 0; x < width; ++x) {
				const float curv = curvature[y * width + x];
				const float ao = rms > 1e-8 ? static_cast<float>(std::clamp(static_cast<double>(curv) / (rms * 1.5) * amplitude, 0.0, 1.0)) : 0.0f;
				row[x * 4 + 3] = static_cast<std::uint8_t>(ao * 255.0f + 0.5f);
			}
		}
	}

	// Measure the dominant period on the normalised data.
	const float periodTexels = EstimateKnitPeriod(pixels, width, height, pitch, 0);

	DirectX::ScratchImage mipChain;
	hr = DirectX::GenerateMipMaps(rgba.GetImages(), rgba.GetImageCount(), rgba.GetMetadata(), DirectX::TEX_FILTER_DEFAULT, 0, mipChain);
	if (FAILED(hr)) {
		logger::error("[FabricOilSheen] custom knit '{}' mip generation failed (0x{:08X})", a_preset.knitCustomPath, static_cast<std::uint32_t>(hr));
		return false;
	}

	ID3D11Resource* resource = nullptr;
	hr = DirectX::CreateTexture(device, mipChain.GetImages(), mipChain.GetImageCount(), mipChain.GetMetadata(), &resource);
	if (FAILED(hr) || !resource) {
		logger::error("[FabricOilSheen] custom knit '{}' texture creation failed (0x{:08X})", a_preset.knitCustomPath, static_cast<std::uint32_t>(hr));
		return false;
	}

	auto texture = std::make_unique<Texture2D>(reinterpret_cast<ID3D11Texture2D*>(resource), "FabricOilSheen::KnitCustom");
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Format = texture->desc.Format;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MostDetailedMip = 0;
	srvDesc.Texture2D.MipLevels = static_cast<UINT>(-1);
	texture->CreateSRV(srvDesc);
	presetKnitTextures[a_preset.name] = std::move(texture);

	logger::info("[FabricOilSheen] custom knit '{}' {}x{} | strength {:.3f} -> {:.3f} (x{:.2f}) | period {} texels",
		a_preset.knitCustomPath, width, height, measuredStd, a_preset.knitTargetStd, gain, periodTexels);
	return true;
}

void FabricOilSheen::SyncPresetTextures()
{
	if (!globals::d3d::device) {
		return;
	}

	// Drop textures of presets that no longer exist.
	for (auto it = presetDataTextures.begin(); it != presetDataTextures.end();) {
		if (!FindPreset(it->first)) {
			presetDataSnapshots.erase(it->first);
			it = presetDataTextures.erase(it);
		} else {
			++it;
		}
	}
	for (auto it = presetKnitTextures.begin(); it != presetKnitTextures.end();) {
		if (!FindPreset(it->first)) {
			presetKnitSnapshots.erase(it->first);
			it = presetKnitTextures.erase(it);
		} else {
			++it;
		}
	}

	for (const auto& preset : settings.presets) {
		const auto values = BuildPresetDataValues(preset);
		const auto snapshotIt = presetDataSnapshots.find(preset.name);
		if (snapshotIt == presetDataSnapshots.end() || snapshotIt->second != values) {
			presetDataTextures[preset.name] = CreatePresetDataTexture(preset);
			presetDataSnapshots[preset.name] = values;
		}

		if (preset.knitCustomPath.empty()) {
			presetKnitTextures.erase(preset.name);
			presetKnitSnapshots.erase(preset.name);
			continue;
		}
		std::string knitKey = preset.knitCustomPath;
		knitKey += preset.knitFlipY ? "|1" : "|0";
		const auto knitSnapshotIt = presetKnitSnapshots.find(preset.name);
		if (knitSnapshotIt == presetKnitSnapshots.end() || knitSnapshotIt->second != knitKey) {
			LoadCustomKnit(preset);
			presetKnitSnapshots[preset.name] = knitKey;
		}
	}
}

void FabricOilSheen::UpdateForPass(RE::BSRenderPass* a_pass)
{
	if (++matchCacheCalls >= CACHE_PRUNE_INTERVAL)
		PruneMatchCache();

	currentEnabled = false;
	currentDataTexture = nullptr;
	currentKnitTexture = nullptr;

	if (!settings.globalEnabled || !a_pass || !a_pass->geometry)
		return;

	// Skip geometry the effect never targets (non-skinned body parts, eyes, hair).
	// MatchPreset() repeats this check, but doing it here avoids the rule scan too.
	if (a_pass->geometry->GetGeometryRuntimeData().skinInstance == nullptr)
		return;

	const Preset* preset = MatchPreset(a_pass);
	if (!preset)
		return;

	currentEnabled = true;
	if (auto it = presetDataTextures.find(preset->name); it != presetDataTextures.end())
		currentDataTexture = it->second.get();
	if (auto it = presetKnitTextures.find(preset->name); it != presetKnitTextures.end())
		currentKnitTexture = it->second.get();

	// Hover preview: highlight the geometry whose shape/texture matches the part the
	// mouse is over. Only enabled, matched geometry can be highlighted.
	const bool highlighted = [&]() {
		if (hoverShape.empty() && hoverDiffuse.empty())
			return false;
		const std::string_view shapeName = a_pass->geometry->name.c_str();
		if (!hoverShape.empty() && !ContainsIgnoreCase(shapeName, hoverShape))
			return false;
		const std::string_view diffuse = GetDiffusePath(a_pass);
		if (!hoverDiffuse.empty() && !ContainsIgnoreCase(diffuse, hoverDiffuse))
			return false;
		return true;
	}();

	// Re-upload when the preset changes, or whenever the highlight state changes,
	// or every frame while highlighted (the cyan pulse animates from TimeSec).
	// Unchanged, non-highlighted passes skip the upload entirely.
	if (preset == lastUploadedPreset && lastUploadedEnabled && !highlighted && !lastUploadedHighlighted)
		return;

	currentCB = MakeCbData(*preset, true, globals::state->timer, highlighted ? 1.0f : 0.0f);
	if (oilSB)
		oilSB->Update(&currentCB, sizeof(CbData));
	lastUploadedPreset = preset;
	lastUploadedEnabled = true;
	lastUploadedHighlighted = highlighted;
}

void FabricOilSheen::DrawSettings()
{
	// Hover highlight is transient: reset every frame, then re-set below when the
	// mouse is over a garment part.
	hoverShape.clear();
	hoverDiffuse.clear();

	if (settings.presets.empty()) {
		Preset preset;
		preset.name = DEFAULT_PRESET_NAME;
		settings.presets.push_back(preset);
	}

	// Index currently selected preset (kept by name so it survives re-serialization).
	static char selectedPresetName[128] = "";
	if (selectedPresetName[0] == '\0' || !FindPreset(selectedPresetName)) {
		std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", settings.presets.front().name.c_str());
	}
	const auto findSelectedPreset = [&]() -> Preset* {
		for (auto& preset : settings.presets)
			if (preset.name == selectedPresetName)
				return &preset;
		return &settings.presets.front();
	};
	Preset* selected = findSelectedPreset();
	if (selected->name != selectedPresetName)
		std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", selected->name.c_str());

	// Auto-refresh the equipped-armor scan so equipping/unequipping while the menu is
	// open shows up without a manual click. Cheap: only the player's biped is walked.
	if (globals::state->frameCount - lastScanFrame >= 120) {
		ScanEquippedArmors();
	}

	bool invalidateMatches = false;
	bool presetChanged = false;
	bool presetStructureChanged = false;
	bool texturesDirty = false;

	{
		Util::SectionCard card("##FOSGeneral", ICON_TI_POWER, T(TKEY("sec.general"), "General"));
		Util::SettingColumns columns("##FOSGeneralColumns", 2, 14.0f);
		ImGui::Checkbox(T(TKEY("enabled"), "Enable Fabric Oil Sheen"), &settings.globalEnabled);
		columns.Next();
		ImGui::Checkbox(T(TKEY("player_only"), "Player only (hide NPCs)"), &settings.playerOnlyEffect);
	}

	// Preset sliders put their label to the right of the bar so long names stay readable in a narrow pane.
	const auto drawSlider = [&](const char* label, float* value, float minValue, float maxValue, const char* format) {
		Util::FitNextItemWithLabel(label);
		if (ImGui::SliderFloat(label, value, minValue, maxValue, format, ImGuiSliderFlags_AlwaysClamp))
			presetChanged = true;
	};

	const auto drawRulesPane = [&]() {
		Util::SectionCard card("##FOSRulesCard", ICON_TI_BRUSH, T(TKEY("sec.garments"), "Garments & Rules"));

		// Detected garments: what the character is currently wearing, with one click to
		// turn a visible shape/texture into a matching rule.
		// ### keeps the header's open state when the equipped item count changes.
		const std::string detectedLabel = std::format("{} ({})###FOSDetectedHeader", T(TKEY("sec.detected"), "Detected Garments (equipped)"), equippedArmors.size());
		if (ImGui::CollapsingHeader(detectedLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
			const char* rescanLabel = T(TKEY("rescan"), "Rescan");
			BrowserUI::SameLineIfFits(Util::MeasureLabeledButton(Icons::TI(ICON_TI_REFRESH), rescanLabel));
			if (Util::LabeledButton("##FOSRescan", Icons::TI(ICON_TI_REFRESH), rescanLabel))
				ScanEquippedArmors();

			if (equippedArmors.empty())
				Util::SettingHint(T(TKEY("detected_hint"), "Nothing equipped. Switch to 3rd person / tfc to populate."), false);

			for (const auto& entry : equippedArmors) {
				ImGui::PushID(entry.slot);
				if (ImGui::TreeNode(entry.name.empty() ? T(TKEY("unnamed"), "(unnamed)") : entry.name.c_str())) {
					int partId = 0;
					for (const auto& part : entry.parts) {
						ImGui::PushID(partId++);
						const float buttonSize = Util::IconButtonSize();
						const float gap = ImGui::GetStyle().ItemSpacing.x;
						ImGui::AlignTextToFramePadding();
						ImGui::Bullet();
						ImGui::SameLine();
						BrowserUI::EllipsizedText(part.shape.empty() ? T(TKEY("unnamed_shape"), "(unnamed shape)") : part.shape.c_str(),
							std::max(1.0f, ImGui::GetContentRegionAvail().x - buttonSize - gap), ImGui::GetStyleColorVec4(ImGuiCol_Text));
						bool partHovered = ImGui::IsItemHovered();
						BrowserUI::RightAlign(buttonSize);
						if (Util::IconButton("##FOSAddRuleFromPart", Icons::TI(ICON_TI_PLUS), T(TKEY("add_rule_tooltip"), "Add a rule for this part"))) {
							TargetRule rule;
							rule.displayName = part.shape.empty() ? part.texture : part.shape;
							rule.shapeName = part.shape;
							rule.diffuseFilter = part.texture;
							rule.presetName = selected->name;
							settings.rules.push_back(rule);
							invalidateMatches = true;
						}
						if (!part.texture.empty()) {
							BrowserUI::MetaText(part.texture.c_str());
							partHovered = partHovered || ImGui::IsItemHovered();
						}
						if (!part.normalTexture.empty()) {
							const std::string normalText = std::format("{}: {}", T(TKEY("field.normal"), "Normal"), part.normalTexture);
							BrowserUI::MetaText(normalText.c_str());
						}
						if (partHovered) {
							hoverShape = part.shape;
							hoverDiffuse = part.texture;
						}
						ImGui::PopID();
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
		}

		static std::string search;
		Util::SearchField("##FOSSearch", search, T(TKEY("search_hint"), "Search shape / texture..."), ImGui::GetContentRegionAvail().x, false);
		static bool hideUnequipped = true;
		ImGui::Checkbox(T(TKEY("hide_unequipped"), "Hide unequipped"), &hideUnequipped);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("hide_unequipped_tooltip"), "Hide rules that match no currently equipped garment"));
		const std::string searchLower = Util::ToLower(search);

		int shownRules = 0;
		for (size_t i = 0; i < settings.rules.size();) {
			auto& rule = settings.rules[i];
			if (!searchLower.empty()) {
				const std::string hay = Util::ToLower(rule.displayName + " " + rule.shapeName + " " + rule.diffuseFilter);
				if (hay.find(searchLower) == std::string::npos) {
					++i;
					continue;
				}
			}
			if (hideUnequipped && !RuleMatchesEquipped(rule)) {
				++i;
				continue;
			}
			if (shownRules > 0)
				ImGui::Separator();
			++shownRules;

			ImGui::PushID(static_cast<int>(i));
			ImGui::AlignTextToFramePadding();
			if (ImGui::Checkbox("##FOSRuleEnabled", &rule.enabled))
				invalidateMatches = true;
			ImGui::SameLine();
			const float removeWidth = Util::IconButtonSize();
			const float gap = ImGui::GetStyle().ItemSpacing.x;
			std::string label = rule.displayName.empty() ? (rule.shapeName.empty() ? rule.diffuseFilter : rule.shapeName) : rule.displayName;
			if (label.empty())
				label = T(TKEY("unnamed"), "(unnamed)");
			BrowserUI::EllipsizedText(label.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x - removeWidth - gap), ImGui::GetStyleColorVec4(ImGuiCol_Text));
			bool ruleHovered = ImGui::IsItemHovered();
			BrowserUI::RightAlign(removeWidth);
			if (Util::IconButton("##FOSRemoveRule", Icons::TI(ICON_TI_TRASH), T(TKEY("remove_rule_tooltip"), "Remove this rule"), false, Util::DestructiveIconColor())) {
				settings.rules.erase(settings.rules.begin() + static_cast<std::ptrdiff_t>(i));
				invalidateMatches = true;
				ImGui::PopID();
				continue;
			}
			const std::string details = std::format("{}: {}   {}: {}",
				T(TKEY("field.shape"), "Shape"), rule.shapeName,
				T(TKEY("field.texture"), "Texture"), rule.diffuseFilter);
			BrowserUI::MetaText(details.c_str());
			ruleHovered = ruleHovered || ImGui::IsItemHovered();
			if (ruleHovered) {
				hoverShape = rule.shapeName;
				hoverDiffuse = rule.diffuseFilter;
			}

			Util::FitNextItemWithLabel(T(TKEY("bound_preset"), "Bound Preset"));
			if (ImGui::BeginCombo(T(TKEY("bound_preset"), "Bound Preset"), rule.presetName.c_str())) {
				for (const auto& preset : settings.presets) {
					const bool isSelected = preset.name == rule.presetName;
					if (Util::Selectable(preset.name.c_str(), isSelected) && !isSelected) {
						rule.presetName = preset.name;
						invalidateMatches = true;
					}
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			++i;
		}

		if (shownRules == 0 && !settings.rules.empty())
			Util::SettingHint(T(TKEY("no_visible_rules"), "No rules match currently equipped gear."), false);

		if (Util::Button(T(TKEY("add_rule"), "Add Rule"), ImVec2(-1, 0))) {
			TargetRule rule;
			rule.displayName = T(TKEY("new_rule_name"), "New Garment");
			rule.presetName = selected->name;
			settings.rules.push_back(rule);
			invalidateMatches = true;
		}
	};

	const auto drawPresetPane = [&]() {
		Util::SectionCard card("##FOSPresetCard", ICON_TI_ADJUSTMENTS_HORIZONTAL, T(TKEY("sec.preset"), "Preset & Tuning"));

		Util::FitNextItemWithLabel(T(TKEY("preset"), "Preset"));
		if (ImGui::BeginCombo(T(TKEY("preset"), "Preset"), selectedPresetName)) {
			for (auto& preset : settings.presets) {
				const bool isSelected = preset.name == selectedPresetName;
				if (Util::Selectable(preset.name.c_str(), isSelected)) {
					std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", preset.name.c_str());
					selected = &preset;
				}
				if (isSelected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		static std::string newPresetName;
		const char* cloneLabel = T(TKEY("clone_preset"), "Clone");
		const char* deleteLabel = T(TKEY("delete_preset"), "Delete");
		const float padding = ImGui::GetStyle().FramePadding.x * 2.0f;
		const float cloneWidth = ImGui::CalcTextSize(cloneLabel).x + padding;
		const float deleteWidth = ImGui::CalcTextSize(deleteLabel).x + padding;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 8.0f, ImGui::GetContentRegionAvail().x - cloneWidth - deleteWidth - spacing * 2.0f));
		ImGui::InputTextWithHint("##FOSNewPreset", T(TKEY("new_preset_hint"), "New preset name..."), &newPresetName);
		const bool missingName = newPresetName.empty();
		BrowserUI::SameLineIfFits(cloneWidth);
		{
			const Util::DisableGuard disable(missingName);
			if (Util::Button(cloneLabel) && !missingName) {
				Preset clone = *selected;
				clone.name = newPresetName;
				settings.presets.push_back(std::move(clone));
				std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", settings.presets.back().name.c_str());
				newPresetName.clear();
				// push_back may have reallocated presets, so re-resolve the pointer before it is read again.
				selected = findSelectedPreset();
				invalidateMatches = true;
				presetStructureChanged = true;
			}
		}
		if (missingName)
			Util::AddTooltip(T(TKEY("clone_needs_name"), "Enter a preset name first"), Util::kTooltipWhenDisabled);

		const bool canDelete = settings.presets.size() > 1;
		BrowserUI::SameLineIfFits(deleteWidth);
		{
			const Util::DisableGuard disable(!canDelete);
			if (Util::ErrorButton(deleteLabel) && canDelete) {
				const std::string deleted = selected->name;
				settings.presets.erase(std::remove_if(settings.presets.begin(), settings.presets.end(),
										   [&](const Preset& p) { return p.name == deleted; }),
					settings.presets.end());
				for (auto& rule : settings.rules)
					if (rule.presetName == deleted)
						rule.presetName = settings.presets.front().name;
				std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", settings.presets.front().name.c_str());
				selected = findSelectedPreset();
				invalidateMatches = true;
				presetStructureChanged = true;
			}
		}
		if (!canDelete)
			Util::AddTooltip(T(TKEY("delete_needs_two"), "At least one preset must remain"), Util::kTooltipWhenDisabled);

		// Refresh pointer after any structural edit above.
		selected = findSelectedPreset();
		if (selected->name != selectedPresetName)
			std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", selected->name.c_str());

		if (Util::Button(T(TKEY("apply_all"), "Apply to All"))) {
			for (auto& rule : settings.rules)
				rule.presetName = selected->name;
			invalidateMatches = true;
		}
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("apply_all_tooltip"), "Bind every rule to this preset"));

		if (ImGui::CollapsingHeader(T(TKEY("sec.specular"), "Oil Sheen & Anisotropic Specular"), ImGuiTreeNodeFlags_DefaultOpen)) {
			drawSlider(T(TKEY("s.spec_gain"), "Direct Specular Gain"), &selected->specularGain, 0.0f, 20.0f, "%.2f");
			drawSlider(T(TKEY("s.fine_reflection"), "Fine Reflection Gain"), &selected->fineReflectionGain, 0.0f, 20.0f, "%.2f");
			drawSlider(T(TKEY("s.broad_reflection"), "Broad Reflection Gain"), &selected->broadReflectionGain, 0.0f, 20.0f, "%.2f");
			drawSlider(T(TKEY("s.env_gain"), "Environment Gain"), &selected->environmentGain, 0.0f, 20.0f, "%.2f");
			drawSlider(T(TKEY("s.fine_roughness"), "Fine Roughness"), &selected->fineRoughness, 0.055f, 1.0f, "%.3f");
			drawSlider(T(TKEY("s.broad_roughness"), "Broad Roughness"), &selected->broadRoughness, 0.055f, 1.0f, "%.3f");
			drawSlider(T(TKEY("s.fine_weight"), "Fine Lobe Weight"), &selected->fineWeight, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.anisotropy"), "Anisotropy"), &selected->anisotropy, -0.98f, 0.98f, "%.2f");
			drawSlider(T(TKEY("s.fiber_rotation"), "Fiber Rotation (degrees)"), &selected->fiberRotationDegrees, -360.0f, 360.0f, "%.1f");
			drawSlider(T(TKEY("s.native_specular"), "Native Specular (F0)"), &selected->nativeSpecular, 0.0f, 1.0f, "%.3f");
		}
		if (ImGui::CollapsingHeader(T(TKEY("sec.alpha"), "Albedo, Normal & Opacity"))) {
			drawSlider(T(TKEY("s.fresnel_base"), "Fresnel Base Opacity"), &selected->fresnelBaseOpacity, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.fresnel"), "Fresnel Opacity"), &selected->fresnelOpacity, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.edge_str"), "Edge Opacity Strength"), &selected->edgeOpacityStrength, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.edge_pow"), "Edge Opacity Power"), &selected->edgeOpacityPower, 0.25f, 8.0f, "%.2f");
			drawSlider(T(TKEY("s.edge_max"), "Edge Max Optical Path"), &selected->edgeOpacityMaxPath, 1.0f, 16.0f, "%.2f");
			drawSlider(T(TKEY("s.front_scale"), "Front Opacity Scale"), &selected->frontOpacityScale, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.opacity_exp"), "Opacity Exponent"), &selected->opacityExponent, 0.25f, 16.0f, "%.2f");
		}
		if (ImGui::CollapsingHeader(T(TKEY("sec.finish"), "Finish & Performance"))) {
			drawSlider(T(TKEY("s.black_dye"), "Black Dye"), &selected->blackDye, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.base_gain"), "Base Gain"), &selected->baseGain, 0.0f, 20.0f, "%.2f");
			drawSlider(T(TKEY("s.normal_str"), "Normal Strength"), &selected->normalStrength, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.spec_aa"), "Specular AA Strength"), &selected->specularAA, 0.0f, 20.0f, "%.2f");
		}
		if (ImGui::CollapsingHeader(T(TKEY("sec.textures"), "Attached Textures"))) {
			if (!customNormalsScanned)
				RefreshCustomNormals();

			const std::string noneLabel = T(TKEY("none"), "<none>");
			const std::string currentFile = selected->knitCustomPath.empty() ? noneLabel :
			                                                                       Util::PathHelpers::ToUtf8(Util::PathHelpers::FromUtf8(selected->knitCustomPath).filename());
			Util::FitNextItemWithLabel(T(TKEY("knit_texture"), "Weave Normal Texture"));
			if (ImGui::BeginCombo(T(TKEY("knit_texture"), "Weave Normal Texture"), currentFile.c_str())) {
				const std::string searchText = Util::DrawComboSearchInput("##FOSKnitSearch");
				const auto matches = [&](const std::string& a_text) {
					return searchText.empty() || Util::StringMatchesSearch(a_text, searchText);
				};
				if (matches(noneLabel) && Util::Selectable(noneLabel.c_str(), selected->knitCustomPath.empty())) {
					selected->knitCustomPath.clear();
					presetKnitSnapshots.erase(selected->name);
					texturesDirty = true;
					Util::ClearComboSearch("##FOSKnitSearch");
				}
				for (const auto& file : customNormals) {
					if (!matches(file))
						continue;
					const bool isSelected = currentFile == file;
					if (Util::Selectable(file.c_str(), isSelected)) {
						selected->knitCustomPath = Util::PathHelpers::ToGenericUtf8(kKnitCustomFolder / Util::PathHelpers::FromUtf8(file));
						presetKnitSnapshots.erase(selected->name);
						texturesDirty = true;
						Util::ClearComboSearch("##FOSKnitSearch");
					}
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			} else {
				Util::ClearComboSearch("##FOSKnitSearch");
			}

			const char* refreshLabel = T(TKEY("refresh_textures"), "Refresh");
			BrowserUI::SameLineIfFits(Util::MeasureLabeledButton(Icons::TI(ICON_TI_REFRESH), refreshLabel));
			if (Util::LabeledButton("##FOSRefreshTextures", Icons::TI(ICON_TI_REFRESH), refreshLabel)) {
				RefreshCustomNormals();
				texturesDirty = true;
			}

			drawSlider(T(TKEY("s.knit_strength"), "Weave Normal Strength"), &selected->knitStrength, 0.0f, 1.0f, "%.2f");
			drawSlider(T(TKEY("s.knit_scale"), "Weave Scale"), &selected->knitScale, 0.01f, 10.0f, "%.2f");
			drawSlider(T(TKEY("s.knit_rotation"), "Weave Rotation (degrees)"), &selected->knitRotationDegrees, -360.0f, 360.0f, "%.1f");
			drawSlider(T(TKEY("s.knit_target_std"), "Weave Normal Strength Target"), &selected->knitTargetStd, 0.01f, 1.0f, "%.3f");
			// Reload the processed weave only after the value is committed, not on every drag frame.
			if (ImGui::IsItemDeactivatedAfterEdit()) {
				presetKnitSnapshots.erase(selected->name);
				presetKnitTextures.erase(selected->name);
				texturesDirty = true;
			}
			if (ImGui::Checkbox(T(TKEY("s.knit_flip_y"), "Flip Weave Y"), &selected->knitFlipY))
				presetChanged = true;

			drawSlider(T(TKEY("s.ao_strength"), "Weave AO Strength"), &selected->aoStrength, 0.0f, 1.0f, "%.2f");
			Util::SettingHint(T(TKEY("textures_hint"), "Custom weave normals are loaded from Data/Shaders/Stocking/Custom."), false);
		}
	};

	const float minPaneWidth = ImGui::GetFontSize() * 22.0f;
	const bool sideBySide = ImGui::GetContentRegionAvail().x >= minPaneWidth * 2.0f + ImGui::GetStyle().CellPadding.x;
	if (sideBySide && ImGui::BeginTable("##FOSPanes", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_BordersInnerV)) {
		ImGui::TableNextColumn();
		drawRulesPane();
		ImGui::TableNextColumn();
		drawPresetPane();
		ImGui::EndTable();
	} else {
		drawRulesPane();
		drawPresetPane();
	}

	if (invalidateMatches) {
		PruneMatchCache();
		lastUploadedPreset = nullptr;
	}
	if (presetChanged || presetStructureChanged || texturesDirty) {
		lastUploadedPreset = nullptr;
		SyncPresetTextures();
	}

	Util::SettingHint(T(TKEY("help"), "Add a rule with a shape or texture substring, then bind a preset to it."), false);
}

void FabricOilSheen::PostPostLoad()
{
	Hooks::Install();
}

void FabricOilSheen::DataLoaded()
{
	RefreshEquippedArmors();
}

void FabricOilSheen::GameLoaded()
{
	RefreshEquippedArmors();
}

void FabricOilSheen::GameReset()
{
	RefreshEquippedArmors();
}

void FabricOilSheen::Hooks::BSLightingShader_SetupGeometry::thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
{
	auto& feature = globals::features::fabricOilSheen;
	feature.UpdateForPass(a_pass);
	feature.BindPassTextures();
	func(a_shader, a_pass, a_renderFlags);
}

void FabricOilSheen::Hooks::Install()
{
	stl::write_vfunc<0x6, BSLightingShader_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
	logger::info("[FabricOilSheen] Installed hooks - BSLightingShader::SetupGeometry");
}

#undef I18N_KEY_PREFIX
