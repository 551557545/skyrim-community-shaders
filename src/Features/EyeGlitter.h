#pragma once

#include "EyeGlitter/Settings.h"
#include <atomic>
#include <map>
#include <mutex>

/** UBE overlays with embedded, individually oriented glitter facets. */
struct EyeGlitter : Feature
{
	std::string GetName() override { return "Eye Glitter"; }
	std::string GetDisplayName() override { return T("feature.ms_eye_glitter.name", "Eye Glitter"); }
	std::string GetShortName() override { return "EyeGlitter"; }
	std::string_view GetShaderDefineName() override { return "CS_EYE_GLITTER"; }
	bool HasShaderDefine(RE::BSShader::Type type) override { return type == RE::BSShader::Type::Lighting; }
	std::string_view GetCategory() const override { return FeatureCategories::kCharacters; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.ms_eye_glitter.description", "Tune glitter per RaceMenu face paint. Unedited textures inherit the global values."), {} };
	}

	using Settings = EyeGlitterValues;
	Settings settings;

	// Resolve an optional override for the current lighting pass.
	void ResolvePaint(const RE::BSRenderPass* pass, Settings& draw) const;
	bool HasPaints() const { return hasPaints.load(std::memory_order_acquire); }

	void DrawSettings() override;
	void LoadSettings(json& data) override;
	void SaveSettings(json& data) override;
	void RestoreDefaultSettings() override;

private:
	mutable std::mutex paintMutex;
	std::map<std::string, Settings, std::less<>> paints;
	std::atomic<bool> hasPaints{ false };
};
