#pragma once

#include "Marker.h"
#include "Profiles.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace EyePaint
{
	inline bool FaceSlot(std::string_view name)
	{
		if (name.starts_with("Face [Ovl"))
			name.remove_prefix(9);
		else if (name.starts_with("Face [SOvl"))
			name.remove_prefix(10);
		else
			return false;
		if (!name.ends_with(']'))
			return false;
		name.remove_suffix(1);
		return !name.empty() && name.find_first_not_of("0123456789") == std::string_view::npos;
	}

	inline std::string Label(std::string_view key)
	{
		const auto start = key.find_last_of('/');
		auto name = key.substr(start == std::string_view::npos ? 0 : start + 1);
		if (key.starts_with("textures/actors/character/overlays/ms_ube_facets/")) {
			if (name == "cma_eyebling_cs.dds") return "CMA Eye Bling CS";
			if (name == "cma_eyeglitter_cs.dds") return "CMA Eye Glitter CS";
			if (name == "cma_doublehearts_cs.dds") return "CMA Double Hearts CS";
			if (name == "vrd_lipglitter_cs.dds") return "VRD Lip Glitter CS";
			if (name == "vrd_lipglitterblur_cs.dds") return "VRD Lip Glitter Blur CS";
			if (name.size() == 12 && name.starts_with("ms_") && name.ends_with("_cs.dds"))
				return "MS EyeGlitter " + std::string(name.substr(3, 2)) + " CS";
		}
		if (name.ends_with(".dds"))
			name.remove_suffix(4);
		return std::string(name);
	}

	struct Catalog
	{
		using Slots = std::map<std::string, std::string, std::less<>>;
		std::map<std::string, Marker, std::less<>> known;
		Slots current;
		std::vector<std::pair<std::string, std::filesystem::path>> pending;

		void Scan(const std::filesystem::path& data)
		{
			namespace fs = std::filesystem;
			known.clear();
			current.clear();
			pending.clear();
			std::error_code ec;
			const auto root = data / "textures/actors/character/overlays";
			for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
				 !ec && it != end; it.increment(ec)) {
				std::error_code typeError;
				if (it->is_directory(typeError)) {
					if (it.depth() > 16 || it->is_symlink(typeError))
						it.disable_recursion_pending();
					continue;
				}
				if (!it->is_regular_file(typeError))
					continue;
				const auto name = it->path().lexically_relative(data).generic_u8string();
				auto key = Key(std::string_view(reinterpret_cast<const char*>(name.data()), name.size()));
				if (!key.empty())
					pending.emplace_back(std::move(key), it->path());
			}
			// Inspect the installed MS pack first. All files still need a valid marker.
			std::stable_partition(pending.begin(), pending.end(), [](const auto& row) {
				return row.first.find("/ms_ube_facets/") == std::string::npos;
			});
		}

		static Marker ReadFile(const std::filesystem::path& path)
		{
			std::error_code ec;
			const auto length = std::filesystem::file_size(path, ec);
			Prefix bytes{};
			if (ec || length < bytes.size())
				return Marker::None;
			std::ifstream input(path, std::ios::binary);
			if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
				return Marker::None;
			return Probe(bytes, length);
		}

		void Advance()
		{
			// No file I/O from a render hook. Spread the optional library scan
			// over visible menu frames and keep all results until manual rescan.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
			for (int i = 0; i < 16 && !pending.empty(); ++i) {
				auto& [key, path] = pending.back();
				if (!known.contains(key))
					known.emplace(key, ReadFile(path));
				pending.pop_back();
				if (std::chrono::steady_clock::now() >= deadline)
					break;
			}
		}

		template <class ResolveMarker>
		void SetCurrent(const std::vector<std::pair<std::string, std::string>>& slots, ResolveMarker&& resolve)
		{
			current.clear();
			for (const auto& [slot, key] : slots) {
				if (!FaceSlot(slot) || key.empty())
					continue;
				if (!known.contains(key))
					known.emplace(key, resolve(key));
				if (known.at(key) == Marker::None)
					continue;
				auto& names = current[key];
				if (!names.empty())
					names += ", ";
				names += slot;
			}
		}
	};
}
