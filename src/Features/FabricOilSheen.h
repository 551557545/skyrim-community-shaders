#pragma once

#include "Buffer.h"

#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// C4324: the aligned CbData member pads the struct
#pragma warning(push)
#pragma warning(disable: 4324)

/**
 * @brief Per-garment oil sheen / anisotropic specular effect for translucent fabric.
 *
 * Ported from StockOilSKSE (author: user). The feature owns an independent per-draw
 * resource at t100 (structured buffer) because each equipped garment can bind a different
 * preset, which requires per-draw switching instead of the shared per-frame FeatureData CB.
 * A structured buffer is used instead of a constant buffer bank so it cannot collide with
 * LodTerrain (b13), WindowShadow (t104/t107) or the shared CB slots.
 */
struct FabricOilSheen : Feature
{
public:
	virtual inline std::string GetName() override { return "Fabric Oil Sheen"; }
	virtual std::string GetDisplayName() override { return T("feature.fabric_oil_sheen.name", "Fabric Oil Sheen"); }
	virtual inline std::string GetShortName() override { return "FabricOilSheen"; }
	virtual inline std::string_view GetShaderDefineName() override { return "FABRIC_OIL_SHEEN"sv; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kMaterials; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.fabric_oil_sheen.description", "Per-garment oil sheen and anisotropic specular for translucent fabric."),
			{ T("feature.fabric_oil_sheen.key_feature_1", "Anisotropic GGX specular with dual roughness lobes"),
				T("feature.fabric_oil_sheen.key_feature_2", "Per-garment presets matched by shape and texture name"),
				T("feature.fabric_oil_sheen.key_feature_3", "View-dependent edge opacity and black-dye tuning") } };
	}

	/** @brief Only the lighting shader draws the affected fabric. */
	virtual bool HasShaderDefine(RE::BSShader::Type shaderType) override
	{
		return shaderType == RE::BSShader::Type::Lighting;
	}

	virtual void RestoreDefaultSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void DrawSettings() override;

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;
	virtual void DataLoaded() override;
	virtual void GameLoaded() override;
	virtual void GameReset() override;

	// ---------------------------------------------------------------------
	// Settings data
	// ---------------------------------------------------------------------

	/** @brief One oil preset: all 21 tunables plus a display name. */
	struct Preset
	{
		std::string name = "Default";
		float fineReflectionGain = 1.0f;
		float broadReflectionGain = 0.5f;
		float specularGain = 1.0f;
		float environmentGain = 0.5f;
		float fineRoughness = 0.08f;
		float broadRoughness = 0.35f;
		float fineWeight = 0.6f;
		float anisotropy = 0.5f;
		float fiberRotationDegrees = 0.0f;
		float nativeSpecular = 0.04f;
		float fresnelBaseOpacity = 0.5f;
		float fresnelOpacity = 0.0f;
		float edgeOpacityStrength = 0.5f;
		float edgeOpacityPower = 1.0f;
		float edgeOpacityMaxPath = 4.0f;
		float frontOpacityScale = 1.0f;
		float opacityExponent = 1.0f;
		float blackDye = 0.0f;
		float baseGain = 1.0f;
		float normalStrength = 0.5f;
		float specularAA = 1.0f;
		// Attached textures: per-preset weave normal (X/Y normal, alpha = baked AO mask).
		std::string knitCustomPath;  // relative to the game Data folder
		float knitStrength = 0.0f;   // weave normal strength, 0 disables the weave normal
		float knitScale = 0.2f;      // UV tiling of the weave
		float knitRotationDegrees = 0.0f;
		float knitTargetStd = 0.25f;  // normal amplitude the loaded weave is normalised to (applied on release)
		bool knitFlipY = false;
		float aoStrength = 0.0f;      // baked weave AO overlay strength
	};

	/** @brief A target rule: substring match on shape name and/or diffuse texture path. */
	struct TargetRule
	{
		std::string shapeName;
		std::string diffuseFilter;
		std::string displayName;
		std::string presetName;
		bool enabled = true;
	};

	struct Settings
	{
		bool globalEnabled = true;
		bool playerOnlyEffect = true;
		int toggleKey = 0;  // virtual key code, 0 = disabled
		std::vector<Preset> presets = {};
		std::vector<TargetRule> rules = {};
	};

	Settings settings{};

	// ---------------------------------------------------------------------
	// GPU preset buffer: 8 float4 = 128 bytes, bound as a structured buffer at t100
	// ---------------------------------------------------------------------
	struct alignas(16) CbData
	{
		// x=Enabled, y=NormalStrength, z=BaseGain, w=OpacityExponent
		float4 OilSurface;
		// x=FineWeight, y=FineRoughness, z=BroadRoughness, w=Anisotropy
		float4 OilLobes;
		// x=NativeSpecular(F0), y=Smoothness, z=FiberRotationRad, w=SpecularGain
		float4 OilOptics;
		// x=FineReflectionGain, y=BroadReflectionGain, z=BlackDye, w=EnvironmentGain
		float4 OilFinish;
		// x=AlphaReflectionPower, y=AlphaReflectionInfl, z=SpecularAA, w=SuppressEmission
		float4 OilFabric;
		// x=EdgeOpacityStrength, y=EdgeOpacityPower, z=EdgeOpacityMaxPath, w=FrontOpacityScale
		float4 OilAngleOpacity;
		// x=FresnelOpacity, y=FresnelBaseOpacity, z=HighlightAmount, w=TimeSec
		float4 OilOpacityControl;
		// x=KnitStrength, y=KnitScale, z=KnitRotationRad, w=AOStrength (gate for t99/t101 sampling)
		float4 OilReserved;
	};
	STATIC_ASSERT_ALIGNAS_16(CbData);

	/** @brief Builds the CbData from a preset (a_highlight drives the in-game cyan pulse). */
	static CbData MakeCbData(const Preset& a_preset, bool a_enabled, float a_timeSec, float a_highlight = 0.0f);

	/** @brief Returns the preset with the given name, or nullptr. */
	const Preset* FindPreset(const std::string& a_name) const;

	/** @brief Binds the preset buffer (t100) and attached textures (t99/t101) from the SetupGeometry hook. */
	void BindPassTextures();

	/** @brief Called from the SetupGeometry hook to select the preset for the current draw. */
	void UpdateForPass(RE::BSRenderPass* a_pass);

	/** @brief True when the effect is enabled for the current pass. */
	bool IsCurrentPassEnabled() const { return currentEnabled; }

	/** @brief Periodically prunes stale geometry entries from the match cache. */
	void PruneMatchCache();

	/** @brief Lists image files in Data\Shaders\Stocking\Custom. */
	void RefreshCustomNormals();

	/** @brief Rebuilds the 8x1 parameter data texture (t99) and custom weave textures (t101) when settings changed. */
	void SyncPresetTextures();

	/** @brief Loads a preset's custom weave normal into the t101 texture map. */
	bool LoadCustomKnit(const Preset& a_preset);

	/** @brief Creates the 8x1 RGBA32F parameter data texture bound at t99. */
	std::unique_ptr<Texture2D> CreatePresetDataTexture(const Preset& a_preset) const;

private:
	struct Hooks
	{
		struct BSLightingShader_SetupGeometry
		{
			static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		static void Install();
	};

	/** @brief Scans equipped player armors and rebuilds the cached rule list. */
	void RefreshEquippedArmors();

	/** @brief Re-enumerates the player's equipped armors into equippedArmors (no cache pruning). */
	void ScanEquippedArmors();

	/** @brief Resolves a preset name for a given geometry, using cached matches. */
	const Preset* MatchPreset(RE::BSRenderPass* a_pass) const;

	/** @brief True when the rule matches any currently equipped player armor part. */
	bool RuleMatchesEquipped(const TargetRule& a_rule) const;

	// Two preallocated buffers: the disabled one is uploaded once and never touched
	// again, so passes without a matching preset only pay for a pointer swap.
	std::unique_ptr<StructuredBuffer> oilSB = nullptr;
	std::unique_ptr<StructuredBuffer> oilSBDisabled = nullptr;
	CbData currentCB{};
	bool currentEnabled = false;
	const Preset* lastUploadedPreset = nullptr;
	bool lastUploadedEnabled = false;
	bool lastUploadedHighlighted = false;

	// Transient hover-highlight target (not serialized): hovering a garment part in
	// the UI pulses the matching in-game pixels cyan. Empty = no highlight.
	std::string hoverShape;
	std::string hoverDiffuse;

	// Match cache trimming: clear every N SetupGeometry calls so stale geometry
	// pointers cannot accumulate indefinitely. Re-matching is cheap (few rules).
	static constexpr uint32_t CACHE_PRUNE_INTERVAL = 4096;
	uint32_t matchCacheCalls = 0;

	// Cached names of equipped player armors (shape names / diffuse paths).
	struct ArmorPart
	{
		std::string shape;
		std::string texture;
		std::string normalTexture;
	};
	struct ArmorEntry
	{
		std::string name;
		int slot = -1;
		std::vector<ArmorPart> parts;
		std::vector<std::string> normalTextures;
	};
	std::vector<ArmorEntry> equippedArmors{};

	// Attached textures (t99 parameter data texture, t101 custom weave normal).
	std::unique_ptr<Texture2D> knitNeutral = nullptr;  // 1x1 neutral normal fallback
	std::unordered_map<std::string, std::unique_ptr<Texture2D>> presetDataTextures{};
	std::unordered_map<std::string, std::unique_ptr<Texture2D>> presetKnitTextures{};
	std::unordered_map<std::string, std::array<float, 32>> presetDataSnapshots{};
	std::unordered_map<std::string, std::string> presetKnitSnapshots{};
	std::vector<std::string> customNormals{};
	bool customNormalsScanned = false;

	// Textures selected for the current draw by UpdateForPass.
	const Texture2D* currentDataTexture = nullptr;
	const Texture2D* currentKnitTexture = nullptr;

	// Frame of the last equipped-armor rescan (throttles periodic auto-refresh).
	uint32_t lastScanFrame = 0;

	// Match cache keyed by geometry pointer, invalidated on rule/armor change.
	mutable std::unordered_map<const void*, const Preset*> matchCache{};
};

#pragma warning(pop)
