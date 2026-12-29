#pragma once

#include "Settings.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(EyeGlitterValues,
	Enabled, Brightness, Sharpness, Scatter, Width, Density, Twinkle, Speed, Red, Green, Blue, Tint)

namespace EyePaint
{
	using Profiles = std::map<std::string, EyeGlitterValues, std::less<>>;

	// Identical across the NiSourceTexture name, RaceMenu's texture-set path,
	// a loose Data directory and saved presets. Never key on the slot/filename.
	inline std::string Key(std::string_view path)
	{
		if (path.empty() || path.size() > 1024)
			return {};
		std::string result;
		result.reserve(path.size() + 9);
		for (const unsigned char c : path) {
			if (c < 32 || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
				return {};
			if (c == '/' || c == '\\') {
				if (!result.empty() && result.back() != '/')
					result.push_back('/');
			} else {
				result.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
			}
		}
		// Some material loaders retain the game's absolute prefix. Keep
		// only the relative Data resource, never an absolute filesystem path.
		if (const auto nested = result.rfind("/textures/"); nested != std::string::npos && !result.starts_with("textures/"))
			result.erase(0, nested + 1);
		if (result.find(':') != std::string::npos)
			return {};
		if (!result.starts_with("textures/"))
			result.insert(0, "textures/");
		if (!result.ends_with(".dds") || result.ends_with("/.dds") ||
			result.find("/../") != std::string::npos || result.find("/./") != std::string::npos ||
			result.find(" /") != std::string::npos || result.find("./") != std::string::npos)
			return {};
		return result;
	}

	inline EyeGlitterValues Sanitize(EyeGlitterValues settings)
	{
		const EyeGlitterValues defaults{};
		const auto bounded = [](float value, float fallback, float low, float high) {
			return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
		};
		settings.Enabled = settings.Enabled ? 1u : 0u;
		settings.Brightness = bounded(settings.Brightness, defaults.Brightness, 0.0f, 4.0f);
		settings.Sharpness = bounded(settings.Sharpness, defaults.Sharpness, 12.0f, 600.0f);
		settings.Scatter = bounded(settings.Scatter, defaults.Scatter, 0.0f, 3.0f);
		settings.Width = bounded(settings.Width, defaults.Width, 0.15f, 4.0f);
		settings.Density = bounded(settings.Density, defaults.Density, 0.0f, 1.0f);
		settings.Twinkle = bounded(settings.Twinkle, defaults.Twinkle, 0.0f, 1.0f);
		settings.Speed = bounded(settings.Speed, defaults.Speed, 0.1f, 5.0f);
		settings.Tint = bounded(settings.Tint, defaults.Tint, 0.0f, 1.0f);
		settings.Red = bounded(settings.Red, defaults.Red, 0.0f, 1.0f);
		settings.Green = bounded(settings.Green, defaults.Green, 0.0f, 1.0f);
		settings.Blue = bounded(settings.Blue, defaults.Blue, 0.0f, 1.0f);
		return settings;
	}

	// A complete array is one replacement in CS's baseline + user-edit merge.
	// This also makes deleting the final override unambiguous on preset switch.
	inline nlohmann::json Encode(const EyeGlitterValues& shared, const Profiles& profiles)
	{
		nlohmann::json data = shared;
		auto& array = data["Paints"] = nlohmann::json::array();
		for (const auto& [key, values] : profiles) {
			nlohmann::json row = values;
			row["Texture"] = key;
			array.push_back(std::move(row));
		}
		return data;
	}

	inline size_t Decode(const nlohmann::json& data, EyeGlitterValues& shared, Profiles& profiles)
	{
		size_t invalid = 0;
		profiles.clear();
		try {
			shared = Sanitize(data.get<EyeGlitterValues>());
		} catch (const nlohmann::json::exception&) {
			shared = {};
			++invalid;
		}
		const auto rows = data.find("Paints");
		if (rows == data.end())
			return invalid;
		if (!rows->is_array())
			return invalid + 1;
		for (const auto& row : *rows) {
			try {
				const auto field = row.find("Texture");
				if (field == row.end() || !field->is_string()) {
					++invalid;
					continue;
				}
				const auto key = Key(field->get_ref<const std::string&>());
				if (key.empty()) {
					++invalid;
					continue;
				}
				nlohmann::json complete = shared;
				complete.update(row);
				profiles.insert_or_assign(key, Sanitize(complete.get<EyeGlitterValues>()));
			} catch (const nlohmann::json::exception&) {
				++invalid;
			}
		}
		return invalid;
	}

	// Named sets must round-trip without repair. Unlike a legacy main config,
	// a damaged preset must not partially replace live tuning.
	inline bool ApplyPreset(const nlohmann::json& data, const std::string& key, EyeGlitterValues& shared, Profiles& profiles)
	{
		EyeGlitterValues values;
		Profiles next;
		if (Decode(data, values, next) != 0 || Encode(values, next) != data)
			return false;
		if (key.empty()) {
			shared = values;
			profiles.swap(next);
			return true;
		}
		const auto row = next.find(key);
		if (row == next.end())
			return false;
		profiles.insert_or_assign(key, row->second);
		return true;
	}

	inline void Resolve(const Profiles& profiles, std::string_view key, EyeGlitterValues& draw)
	{
		const auto it = profiles.find(key);
		if (it == profiles.end()) {
			draw.Enabled = 0;
			return;
		}
		draw = it->second;
		draw.Enabled = draw.Enabled ? 1u : 2u;
	}
}
