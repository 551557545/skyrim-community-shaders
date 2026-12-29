#pragma once
#include "Catalog.h"
#include "Utils/FileSystem.h"
#include <atomic>
#include <mutex>

namespace EyePaint
{
	inline std::string Diffuse(const RE::BSShaderProperty* property)
	{
		const auto* base = property ? property->material : nullptr;
		using FeatureID = RE::BSShaderMaterial::Feature;
		if (!base || base->GetType() != RE::BSShaderMaterial::Type::kLighting ||
			(base->GetFeature() != FeatureID::kFaceGen && base->GetFeature() != FeatureID::kFaceGenRGBTint))
			return {};
		const auto* material = static_cast<const RE::BSLightingShaderMaterialBase*>(base);
		if (material->diffuseTexture) {
			const auto* name = material->diffuseTexture->name.c_str();
			if (auto key = Key(name ? name : ""); !key.empty())
				return key;
		}
		if (material->textureSet) {
			const auto* name = material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse);
			return Key(name ? name : "");
		}
		return {};
	}

	inline Marker ResourceMarker(const std::string& key)
	{
		auto path = key;
		std::replace(path.begin(), path.end(), '/', '\\');
		RE::BSResourceNiBinaryStream input(path);
		Prefix bytes{};
		if (input.good() && input.stream && input.stream->totalSize >= bytes.size() &&
			input.read(bytes.data(), static_cast<uint32_t>(bytes.size())))
			return Probe(bytes, input.stream->totalSize);
		// Same winning loose resource as the optional library scan.
		const auto file = std::filesystem::path(std::u8string(key.begin(), key.end()));
		return Catalog::ReadFile(Util::PathHelpers::GetDataPath() / file);
	}

	// Only value copies cross the game/render thread boundary. No RaceMenu
	// interface calls or held actor, geometry, material or texture pointers.
	struct PlayerView
	{
		using Entries = std::vector<std::pair<std::string, std::string>>;
		std::mutex mutex;
		std::atomic<bool> scheduled{ false };
		Entries entries;
		bool ready = false;

		void Request()
		{
			const auto* tasks = SKSE::GetTaskInterface();
			if (!tasks || scheduled.exchange(true))
				return;
			tasks->AddTask([this]() {
				Entries next;
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (auto* root = player ? player->Get3D(false) : nullptr) {
					RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* geometry) {
						const auto* name = geometry ? geometry->name.c_str() : nullptr;
						if (name && FaceSlot(name)) {
							auto* property = geometry->GetGeometryRuntimeData().shaderProperty.get();
							if (auto key = Diffuse(property); !key.empty())
								next.emplace_back(name, std::move(key));
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
				std::lock_guard lock(mutex);
				entries = std::move(next);
				ready = true;
				scheduled.store(false);
			});
		}

		void Deliver(Catalog& library)
		{
			Entries next;
			{
				std::lock_guard lock(mutex);
				if (!ready)
					return;
				next.swap(entries);
				ready = false;
			}
			library.SetCurrent(next, ResourceMarker);
		}
	};

	struct Browser
	{
		Catalog library;
		PlayerView player;
		std::string selected;  // Empty always means the shared controls.
		int lastFrame = -1;
		double nextUpdate = 0.0;
		bool failed = false;

		void Update(bool refresh)
		{
			const int frame = ImGui::GetFrameCount();
			const double now = ImGui::GetTime();
			try {
				if (lastFrame < 0 || refresh) {
					failed = false;
					library.Scan(Util::PathHelpers::GetDataPath());
				}
				if (refresh || frame > lastFrame + 1 || now >= nextUpdate) {
					player.Request();
					nextUpdate = now + 0.5;
				}
				player.Deliver(library);
				library.Advance();
			} catch (const std::exception& e) {
				if (!failed)
					logger::warn("[EyeGlitter] Cannot inspect overlays: {}", e.what());
				failed = true;
				library.pending.clear();
			}
			lastFrame = frame;
		}
	};
}
