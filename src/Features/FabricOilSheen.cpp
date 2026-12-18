#include "FabricOilSheen.h"

#include "Globals.h"
#include "I18n/I18n.h"
#include "State.h"
#include "Utils/Format.h"
#include "Utils/Serialize.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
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
	specularAA);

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
	}
}

void FabricOilSheen::RestoreDefaultSettings()
{
	settings = {};
	Preset preset;
	preset.name = DEFAULT_PRESET_NAME;
	settings.presets.push_back(preset);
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
	cb.OilReserved = float4(0.0f, 0.0f, 0.0f, 0.0f);
	return cb;
}

void FabricOilSheen::SetupResources()
{
	oilCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<CbData>(), "FabricOilSheenCB");
	oilCBDisabled = std::make_unique<ConstantBuffer>(ConstantBufferDesc<CbData>(), "FabricOilSheenCBDisabled");

	// The disabled buffer is immutable after setup: Enabled=0 makes every shader
	// branch short-circuit, so unmatched passes only pay for one pointer swap.
	Preset disabled{};
	const CbData disabledData = MakeCbData(disabled, false, 0.0f);
	oilCBDisabled->Update(disabledData);

	currentCB = disabledData;
	oilCB->Update(currentCB);
	lastUploadedPreset = nullptr;
	lastUploadedEnabled = false;
}

void FabricOilSheen::ClearShaderCache()
{
	// No compile-time shader resources owned by this feature.
}

void FabricOilSheen::SetShaderResources()
{
	if (!loaded || !oilCB || !oilCBDisabled)
		return;
	// Always bind a valid buffer so unmatched draws cannot inherit stale Enabled=1.
	auto* context = globals::d3d::context;
	ID3D11Buffer* cb = currentEnabled ? oilCB->CB() : oilCBDisabled->CB();
	context->PSSetConstantBuffers(13, 1, &cb);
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

void FabricOilSheen::UpdateForPass(RE::BSRenderPass* a_pass)
{
	if (++matchCacheCalls >= CACHE_PRUNE_INTERVAL)
		PruneMatchCache();

	currentEnabled = false;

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
	if (oilCB)
		oilCB->Update(currentCB);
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

	ImGui::Checkbox(T(TKEY("enabled"), "Enable Fabric Oil Sheen"), &settings.globalEnabled);
	ImGui::SameLine();
	ImGui::Checkbox(T(TKEY("player_only"), "Player only (hide NPCs)"), &settings.playerOnlyEffect);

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
	Preset* selected = nullptr;
	for (auto& preset : settings.presets)
		if (preset.name == selectedPresetName) {
			selected = &preset;
			break;
		}
	if (!selected) {
		selected = &settings.presets.front();
		std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", selected->name.c_str());
	}

	ImGui::SeparatorText(T(TKEY("sec.garments"), "Garments & Rules"));

	// Auto-refresh the equipped-armor scan so equipping/unequipping while the menu is
	// open shows up without a manual click. Cheap: only the player's biped is walked.
	if (globals::state->frameCount - lastScanFrame >= 120) {
		ScanEquippedArmors();
	}

	// Detected garments: what the character is currently wearing, with one click to
	// turn a visible shape/texture into a matching rule.
	if (ImGui::CollapsingHeader(T(TKEY("sec.detected"), "Detected Garments (equipped)"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SameLine();
		ImGui::TextDisabled("(%zu)", equippedArmors.size());
		ImGui::SameLine();
		if (ImGui::SmallButton(T(TKEY("rescan"), "Rescan"))) {
			ScanEquippedArmors();
		}
		if (equippedArmors.empty()) {
			ImGui::TextDisabled("%s", T(TKEY("detected_hint"), "Nothing equipped. Switch to 3rd person / tfc to populate."));
		}
		for (const auto& entry : equippedArmors) {
			ImGui::PushID(entry.slot);
			if (ImGui::TreeNode(entry.name.empty() ? "(unnamed)" : entry.name.c_str())) {
				int partId = 0;
				for (const auto& part : entry.parts) {
					ImGui::PushID(partId++);
					ImGui::Bullet();
					ImGui::TextUnformatted(part.shape.empty() ? "(unnamed shape)" : part.shape.c_str());
					bool partHovered = ImGui::IsItemHovered();
					if (!part.texture.empty()) {
						ImGui::SameLine();
						ImGui::TextDisabled("- %s", part.texture.c_str());
						partHovered = partHovered || ImGui::IsItemHovered();
					}
					if (partHovered) {
						hoverShape = part.shape;
						hoverDiffuse = part.texture;
					}
					ImGui::SameLine();
					if (ImGui::SmallButton(T(TKEY("add_rule"), "Add Rule"))) {
						TargetRule rule;
						rule.displayName = part.shape.empty() ? part.texture : part.shape;
						rule.shapeName = part.shape;
						rule.diffuseFilter = part.texture;
						rule.presetName = selected->name;
						settings.rules.push_back(rule);
						PruneMatchCache();
						lastUploadedPreset = nullptr;
					}
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}
	}

	// Left pane: rule list with enable toggles and preset binding.
	if (ImGui::BeginChild("##FOSRules", ImVec2(ImGui::GetContentRegionAvail().x * 0.45f, 340), ImGuiChildFlags_Borders)) {
		static char search[128] = "";
		ImGui::InputTextWithHint("##FOSSearch", T(TKEY("search_hint"), "Search shape / texture..."), search, sizeof(search));
		static bool hideUnequipped = true;
		ImGui::Checkbox(T(TKEY("hide_unequipped"), "Hide unequipped"), &hideUnequipped);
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
			++shownRules;

			ImGui::PushID(static_cast<int>(i));
			ImGui::Checkbox("##FOSRuleEnabled", &rule.enabled);
			ImGui::SameLine();
			std::string label = rule.displayName.empty() ? (rule.shapeName.empty() ? rule.diffuseFilter : rule.shapeName) : rule.displayName;
			if (label.empty())
				label = "(unnamed)";
			ImGui::TextUnformatted(label.c_str());
			bool ruleHovered = ImGui::IsItemHovered();
			ImGui::TextDisabled("  %s: %s  %s: %s",
				T(TKEY("field.shape"), "Shape"), rule.shapeName.c_str(),
				T(TKEY("field.texture"), "Texture"), rule.diffuseFilter.c_str());
			ruleHovered = ruleHovered || ImGui::IsItemHovered();
			if (ruleHovered) {
				hoverShape = rule.shapeName;
				hoverDiffuse = rule.diffuseFilter;
			}

			if (ImGui::BeginCombo(T(TKEY("bound_preset"), "Bound Preset"), rule.presetName.c_str())) {
				for (const auto& preset : settings.presets) {
					const bool isSelected = preset.name == rule.presetName;
					if (ImGui::Selectable(preset.name.c_str(), isSelected))
						rule.presetName = preset.name;
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::SameLine();
			if (ImGui::Button(T(TKEY("remove_rule"), "Remove"))) {
				settings.rules.erase(settings.rules.begin() + static_cast<std::ptrdiff_t>(i));
				PruneMatchCache();
				lastUploadedPreset = nullptr;
				ImGui::PopID();
				continue;
			}
			ImGui::PopID();
			++i;
		}

		if (shownRules == 0 && !settings.rules.empty())
			ImGui::TextDisabled("%s", T(TKEY("no_visible_rules"), "No rules match currently equipped gear."));

		if (ImGui::Button(T(TKEY("add_rule"), "Add Rule"))) {
			TargetRule rule;
			rule.displayName = "New Garment";
			rule.presetName = selected->name;
			settings.rules.push_back(rule);
			PruneMatchCache();
			lastUploadedPreset = nullptr;
		}
	}
	ImGui::EndChild();

	ImGui::SameLine();

	// Right pane: preset management + 25 tuning sliders.
	if (ImGui::BeginChild("##FOSPresets", ImVec2(0, 340), ImGuiChildFlags_Borders)) {
		if (ImGui::BeginCombo(T(TKEY("preset"), "Preset"), selectedPresetName)) {
			for (auto& preset : settings.presets) {
				const bool isSelected = preset.name == selectedPresetName;
				if (ImGui::Selectable(preset.name.c_str(), isSelected)) {
					std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", preset.name.c_str());
					selected = &preset;
				}
				if (isSelected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		static char newPresetName[128] = "";
		ImGui::InputTextWithHint("##FOSNewPreset", T(TKEY("new_preset_hint"), "New preset name..."), newPresetName, sizeof(newPresetName));
		ImGui::SameLine();
		if (ImGui::Button(T(TKEY("clone_preset"), "Clone")) && newPresetName[0] != '\0') {
			Preset clone = *selected;
			clone.name = newPresetName;
			settings.presets.push_back(clone);
			std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", clone.name.c_str());
			selected = &settings.presets.back();
			newPresetName[0] = '\0';
		}
		ImGui::SameLine();
		if (ImGui::Button(T(TKEY("delete_preset"), "Delete")) && settings.presets.size() > 1) {
			const std::string deleted = selected->name;
			settings.presets.erase(std::remove_if(settings.presets.begin(), settings.presets.end(),
								   [&](const Preset& p) { return p.name == deleted; }),
				settings.presets.end());
			for (auto& rule : settings.rules)
				if (rule.presetName == deleted)
					rule.presetName = settings.presets.front().name;
			std::snprintf(selectedPresetName, sizeof(selectedPresetName), "%s", settings.presets.front().name.c_str());
			selected = &settings.presets.front();
		}
		if (ImGui::Button(T(TKEY("apply_all"), "Apply to All"))) {
			for (auto& rule : settings.rules)
				rule.presetName = selected->name;
			PruneMatchCache();
			lastUploadedPreset = nullptr;
		}

		// Refresh pointer after any structural edit above.
		selected = nullptr;
		for (auto& preset : settings.presets)
			if (preset.name == selectedPresetName) {
				selected = &preset;
				break;
			}
		if (!selected)
			selected = &settings.presets.front();

		if (ImGui::CollapsingHeader(T(TKEY("sec.specular"), "Oil Sheen & Anisotropic Specular"))) {
			ImGui::SliderFloat(T(TKEY("s.spec_gain"), "Direct Specular Gain"), &selected->specularGain, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.fine_reflection"), "Fine Reflection Gain"), &selected->fineReflectionGain, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.broad_reflection"), "Broad Reflection Gain"), &selected->broadReflectionGain, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.env_gain"), "Environment Gain"), &selected->environmentGain, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.fine_roughness"), "Fine Roughness"), &selected->fineRoughness, 0.055f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.broad_roughness"), "Broad Roughness"), &selected->broadRoughness, 0.055f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.fine_weight"), "Fine Lobe Weight"), &selected->fineWeight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.anisotropy"), "Anisotropy"), &selected->anisotropy, -0.98f, 0.98f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.fiber_rotation"), "Fiber Rotation (degrees)"), &selected->fiberRotationDegrees, -360.0f, 360.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.native_specular"), "Native Specular (F0)"), &selected->nativeSpecular, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
		}
		if (ImGui::CollapsingHeader(T(TKEY("sec.alpha"), "Albedo, Normal & Opacity"))) {
			ImGui::SliderFloat(T(TKEY("s.fresnel_base"), "Fresnel Base Opacity"), &selected->fresnelBaseOpacity, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.fresnel"), "Fresnel Opacity"), &selected->fresnelOpacity, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.edge_str"), "Edge Opacity Strength"), &selected->edgeOpacityStrength, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.edge_pow"), "Edge Opacity Power"), &selected->edgeOpacityPower, 0.25f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.edge_max"), "Edge Max Optical Path"), &selected->edgeOpacityMaxPath, 1.0f, 16.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.front_scale"), "Front Opacity Scale"), &selected->frontOpacityScale, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.opacity_exp"), "Opacity Exponent"), &selected->opacityExponent, 0.25f, 16.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		}
		if (ImGui::CollapsingHeader(T(TKEY("sec.finish"), "Finish & Performance"))) {
			ImGui::SliderFloat(T(TKEY("s.black_dye"), "Black Dye"), &selected->blackDye, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.base_gain"), "Base Gain"), &selected->baseGain, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.normal_str"), "Normal Strength"), &selected->normalStrength, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat(T(TKEY("s.spec_aa"), "Specular AA Strength"), &selected->specularAA, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		}

		// Editing a preset can change the current-pass CB only on the next draw;
		// invalidate the match cache so newly bound presets take effect immediately.
		PruneMatchCache();
		lastUploadedPreset = nullptr;
	}
	ImGui::EndChild();

	ImGui::Spacing();
	ImGui::TextDisabled("%s", T(TKEY("help"), "Add a rule with a shape or texture substring, then bind a preset to it."));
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
	globals::features::fabricOilSheen.UpdateForPass(a_pass);
	func(a_shader, a_pass, a_renderFlags);
}

void FabricOilSheen::Hooks::Install()
{
	stl::write_vfunc<0x6, BSLightingShader_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
	logger::info("[FabricOilSheen] Installed hooks - BSLightingShader::SetupGeometry");
}

#undef I18N_KEY_PREFIX
