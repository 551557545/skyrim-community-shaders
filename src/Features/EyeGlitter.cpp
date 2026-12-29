#include "EyeGlitter.h"
#include "EyeGlitter/Runtime.h"
#include "EyeGlitter/Panel.h"

#include "../I18n/I18n.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "feature.ms_eye_glitter."

namespace
{
	void DrawReflection(EyeGlitterValues& settings)
	{
		ImGui::SliderFloat(T(TKEY("brightness"), "Brightness"), &settings.Brightness, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("sharpness"), "Highlight sharpness"), &settings.Sharpness, 12.0f, 600.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("scatter"), "Facet tilt"), &settings.Scatter, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("width"), "Reflection angle"), &settings.Width, 0.15f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("density"), "Reflective fraction"), &settings.Density, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("twinkle"), "Twinkle amount"), &settings.Twinkle, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("speed"), "Twinkle speed"), &settings.Speed, 0.1f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		float color[3] = { settings.Red, settings.Green, settings.Blue };
		if (ImGui::ColorEdit3(T(TKEY("color"), "Reflection color"), color, ImGuiColorEditFlags_NoInputs)) {
			settings.Red = color[0];
			settings.Green = color[1];
			settings.Blue = color[2];
			if (settings.Tint == 0.0f)
				settings.Tint = 1.0f;
		}
		ImGui::SliderFloat(T(TKEY("tint"), "Tint strength"), &settings.Tint, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::TextWrapped("%s", T(TKEY("tips"), "Turn toward a light to see the glints. At zero twinkle, only the light and viewing angle change them."));
	}

	void ChoosePaint(EyePaint::Browser& browser, const EyePaint::Profiles& saved)
	{
		const auto& library = browser.library;
		auto& selected = browser.selected;
		const auto available = [&](const std::string& key) {
			const auto it = library.known.find(key);
			return it != library.known.end() && it->second != EyePaint::Marker::None;
		};
		const auto count = std::ranges::count_if(library.known, [](const auto& row) { return row.second != EyePaint::Marker::None; });
		if (!selected.empty() && library.pending.empty() && !available(selected) && !saved.contains(selected))
			selected.clear();
		ImGui::TextWrapped("%s %zu   ·   %s %zu   ·   %s %zu",
			T(TKEY("in_use"), "On player"), library.current.size(),
			T(TKEY("detected"), "Detected"), static_cast<size_t>(count),
			T(TKEY("edited"), "Custom"), saved.size());
		if (!library.pending.empty())
			ImGui::TextDisabled("%s", T(TKEY("scanning"), "Checking overlay markers…"));
		else if (browser.failed)
			ImGui::TextWrapped("%s", T(TKEY("failed"), "Some resources could not be checked. Refresh after the character loads."));
		else if (library.current.empty())
			ImGui::TextWrapped("%s", T(TKEY("empty"), "No marked paint on the player yet. Apply one in RaceMenu or edit a detected texture below."));

		const auto shared = T(TKEY("global"), "Global defaults");
		const auto label = [&](const std::string& key) {
			auto text = EyePaint::Label(key);
			if (auto slot = library.current.find(key); slot != library.current.end())
				text += "  ·  " + slot->second;
			if (saved.contains(key))
				text += "  *";
			return text;
		};
		const auto preview = selected.empty() ? std::string(shared) : label(selected);
		ImGui::SeparatorText(T(TKEY("target"), "Edit reflections for"));
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("##paint", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
			if (ImGui::Selectable(shared, selected.empty()))
				selected.clear();
			if (selected.empty())
				ImGui::SetItemDefaultFocus();
			const auto row = [&](const std::string& key) {
				ImGui::PushID(key.c_str());
				if (ImGui::Selectable(label(key).c_str(), selected == key))
					selected = key;
				if (selected == key)
					ImGui::SetItemDefaultFocus();
				Util::AddTooltip(key.c_str());
				ImGui::PopID();
			};
			if (!library.current.empty()) {
				ImGui::SeparatorText(T(TKEY("current"), "On the player"));
				for (const auto& entry : library.current)
					row(entry.first);
			}
			bool first = true;
			for (const auto& [key, marker] : library.known) {
				if (marker == EyePaint::Marker::None || library.current.contains(key))
					continue;
				if (first)
					ImGui::SeparatorText(T(TKEY("library"), "Other detected textures"));
				first = false;
				row(key);
			}
			first = true;
			for (const auto& entry : saved) {
				if (available(entry.first))
					continue;
				if (first)
					ImGui::SeparatorText(T(TKEY("missing"), "Saved, currently undetected"));
				first = false;
				row(entry.first);
			}
			ImGui::EndCombo();
		}
		const auto* hint = T(TKEY("identity"), "A star marks custom settings. Reusing the same texture in another slot or on another actor also reuses its settings.");
		if (selected.empty())
			Util::AddTooltip(hint);
		else
			Util::AddTooltip((selected + "\n" + hint).c_str());
	}
}

void EyeGlitter::DrawSettings()
{
	static EyePaint::Browser browser;
	const auto original = settings;
	bool editedPaint = false;
	bool enabled = settings.Enabled != 0;
	if (ImGui::Checkbox(T(TKEY("enabled"), "Enable reflections"), &enabled))
		settings.Enabled = enabled ? 1u : 0u;
	ImGui::SameLine();
	browser.Update(Util::Button(T(TKEY("refresh"), "Rescan textures")));
	if (!enabled)
		ImGui::TextWrapped("%s", T(TKEY("master_off"), "All glitter reflections are off. You can still edit the values below."));

	// No locks across menu widgets, the resource scan or game-thread requests.
	EyePaint::Profiles snapshot;
	{
		std::lock_guard lock(paintMutex);
		snapshot = paints;
	}
	ChoosePaint(browser, snapshot);
	const auto& key = browser.selected;
	const auto capture = [&]() {
		std::lock_guard lock(paintMutex);
		return EyePaint::Encode(settings, paints);
	};
	const auto apply = [&](const json& preset, bool single) {
		std::lock_guard lock(paintMutex);
		if (!EyePaint::ApplyPreset(preset, single ? key : std::string{}, settings, paints))
			return false;
		hasPaints.store(!paints.empty(), std::memory_order_release);
		snapshot = paints;
		return true;
	};
	const bool loadedPreset = GlitterPresets::Draw(GlitterPresets::Glitter(), capture, apply, key);
	ImGui::SeparatorText(T(TKEY("response"), "Reflection controls"));
	ImGui::PushID(key.empty() ? "global" : key.c_str());
	if (key.empty()) {
		ImGui::TextWrapped("%s", T(TKEY("hint"), "These values apply to all marked paints without their own settings. Select a texture above to tune it independently."));
		DrawReflection(settings);
		if (Util::Button(T(TKEY("reset"), "Reset global values only"))) {
			settings = {};
			settings.Enabled = enabled ? 1u : 0u;
		}
	} else {
		const auto saved = snapshot.find(key);
		const bool custom = saved != snapshot.end();
		ImGui::TextWrapped("%s", custom ?
			T(TKEY("custom"), "Custom reflection. This texture keeps its own values.") :
			T(TKEY("inherited"), "Following global defaults. Editing a control creates independent settings for this texture."));
		auto values = custom ? saved->second : settings;
		if (!custom)
			values.Enabled = 1u;
		const auto before = values;
		bool local = values.Enabled != 0;
		if (ImGui::Checkbox(T(TKEY("local"), "Reflect on this texture"), &local))
			values.Enabled = local ? 1u : 0u;
		DrawReflection(values);
		const bool reset = custom && Util::Button(T(TKEY("inherit"), "Follow global defaults again"));
		if (reset || before != values) {
			editedPaint = true;
			std::lock_guard lock(paintMutex);
			if (reset)
				paints.erase(key);
			else
				paints.insert_or_assign(key, EyePaint::Sanitize(values));
			hasPaints.store(!paints.empty(), std::memory_order_release);
		}
	}
	ImGui::PopID();
	if (!loadedPreset && (editedPaint || original != settings))
		GlitterPresets::Glitter().Record(capture());
}

void EyeGlitter::ResolvePaint(const RE::BSRenderPass* pass, Settings& draw) const
{
	draw.Enabled = 0;
	if (!pass || !pass->geometry || !pass->shaderProperty)
		return;
	const auto key = EyePaint::Diffuse(pass->shaderProperty);
	if (key.empty())
		return;
	std::lock_guard lock(paintMutex);
	EyePaint::Resolve(paints, key, draw);
}

void EyeGlitter::LoadSettings(json& data)
{
	std::lock_guard lock(paintMutex);
	const auto invalid = EyePaint::Decode(data, settings, paints);
	hasPaints.store(!paints.empty(), std::memory_order_release);
	if (invalid)
		logger::warn("[EyeGlitter] Ignored {} invalid settings entries", invalid);
}

void EyeGlitter::SaveSettings(json& data)
{
	std::lock_guard lock(paintMutex);
	data = EyePaint::Encode(settings, paints);
}

void EyeGlitter::RestoreDefaultSettings()
{
	std::lock_guard lock(paintMutex);
	settings = Settings{};
	paints.clear();
	hasPaints.store(false, std::memory_order_release);
}

#undef I18N_KEY_PREFIX
