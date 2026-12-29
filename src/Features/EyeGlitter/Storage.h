#pragma once

#include "Utils/FileSystem.h"
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace GlitterPresets
{
	using Json = nlohmann::json;
	using Clock = std::chrono::steady_clock;
	enum class Notice { None, Saved, Loaded, AppliedOne, Reverted, BadName, Duplicate, Invalid, WriteFailed, Removed };

	// A preset name is a JSON key, never a filename. The two fixed paths
	// live outside both the savegame and the active CS configuration.
	struct Bank
	{
		using Collection = std::map<std::string, Json, std::less<>>;
		Collection named;
		Json recent, undo;
		std::string selected, draft;
		Notice notice = Notice::None;
		bool ready = false;
		bool badLibrary = false, badRecent = false;
		bool pending = false, autoFailed = false;
		bool confirmUpdate = false, confirmDelete = false;
		Clock::time_point due{};
		static constexpr size_t kMaxSize = 4 * 1024 * 1024;

		const char* Id() const { return "Glitter"; }

		std::filesystem::path File(bool automatic) const
		{
			return Util::PathHelpers::GetCommunityShaderPath() / "PortraitPresets" /
				(std::string(Id()) + (automatic ? ".Recent.json" : ".json"));
		}

		static bool NameOK(std::string_view name)
		{
			if (name.empty() || name.size() > 120 || name.front() == ' ' || name.back() == ' ' ||
				name.find("##") != std::string_view::npos)
				return false;
			for (const unsigned char c : name)
				if (c < 32 || c == 127)
					return false;
			return true;
		}

		void Select(const std::string& name)
		{
			selected = name;
			confirmUpdate = confirmDelete = false;
			notice = Notice::None;
		}

		const Json* Value() const
		{
			if (selected.empty())
				return recent.is_object() ? &recent : nullptr;
			const auto it = named.find(selected);
			return it == named.end() ? nullptr : &it->second;
		}

		// Preserve invalid files. A problem with one file never prevents reading
		// or writing the other file, or loading the main shader settings.
		void Open()
		{
			if (ready)
				return;
			ready = true;
			for (bool automatic : { false, true }) {
				bool& bad = automatic ? badRecent : badLibrary;
				try {
					std::error_code ec;
					const auto path = File(automatic);
					if (!std::filesystem::exists(path, ec)) {
						bad = bool(ec);
						continue;
					}
					const auto doc = Util::FileHelpers::ReadJsonObject(path, "glitter presets", kMaxSize);
					const char* field = automatic ? "Recent" : "Presets";
					if (!doc || doc->at("Version") != 1 || doc->at("Category") != Id() || !doc->at(field).is_object()) {
						bad = true;
						continue;
					}
					const auto& data = doc->at(field);
					if (automatic) {
						recent = data;
					} else {
						Collection temp;
						for (const auto& [name, value] : data.items()) {
							if (!NameOK(name) || !value.is_object()) {
								bad = true;
								break;
							}
							temp.emplace(name, value);
						}
						if (!bad)
							named = std::move(temp);
					}
				} catch (const std::exception&) {
					bad = true;
				}
			}
			if (!recent.is_object() && !named.empty())
				Select(named.begin()->first);
		}

		bool Write(bool automatic, const Json& data) const
		{
			try {
				const Json doc{ { "Version", 1 }, { "Category", Id() }, { automatic ? "Recent" : "Presets", data } };
				if (doc.dump(1).size() > kMaxSize)
					return false;
				return Util::FileHelpers::WriteJsonAtomically(File(automatic), doc, 1, "glitter presets");
			} catch (const std::exception&) {
				return false;
			}
		}

		// Record a value snapshot, not a pointer to live settings. Do not turn a
		// preset load, scene transition or config switch into a manual edit.
		void Record(Json value)
		{
			Open();
			undo = nullptr;
			notice = Notice::None;
			confirmUpdate = confirmDelete = false;
			if (value == recent && !autoFailed)
				return;
			recent = std::move(value);
			pending = !badRecent;
			autoFailed = badRecent;
			due = Clock::now() + std::chrono::milliseconds(350);
		}

		void Flush(bool force = false)
		{
			if (badRecent || (!pending && !(force && autoFailed)) || (!force && Clock::now() < due))
				return;
			pending = false;
			autoFailed = !Write(true, recent);
		}

		bool Commit(const std::string& name, const Json* data, bool replace)
		{
			Open();
			if (badLibrary || !NameOK(name)) {
				notice = Notice::BadName;
				return false;
			}
			if (named.contains(name) != replace) {
				notice = replace ? Notice::Invalid : Notice::Duplicate;
				return false;
			}
			auto next = named;
			if (data)
				next[name] = *data;
			else
				next.erase(name);
			if (!Write(false, Json(next))) {
				notice = Notice::WriteFailed;
				return false;
			}
			named.swap(next);
			Select(data ? name : std::string{});
			notice = data ? Notice::Saved : Notice::Removed;
			return true;
		}
	};

	inline Bank& Glitter()
	{
		static Bank library;
		return library;
	}
}
