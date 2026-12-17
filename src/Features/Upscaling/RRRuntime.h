#pragma once

#include "RayReconstruction.h"
#include <filesystem>

namespace RayReconstruction
{
	/** @brief A separate DX12 Streamline instance leaves the FidelityFX swap chain and DX11 Reflex untouched. */
	struct Runtime12
	{
		HMODULE module{};
		std::wstring path;
		const wchar_t* searchPath{};
		Runtime api{};
		PFun_slGetNewFrameToken* getToken{};
		PFun_slShutdown* shutdown{};
		bool initialized{};

		template <class Function>
		Function* Resolve(const char* name) const
		{
			auto fn = reinterpret_cast<Function*>(GetProcAddress(module, name));
			if (!fn)
				throw std::runtime_error(std::format("RR missing {}", name));
			return fn;
		}

		void Init(const std::filesystem::path& directory, HMODULE dx11, ID3D12Device* device)
		{
			if (module || !device || !dx11)
				throw std::runtime_error("RR requires separate DX11 and DX12 runtimes");
			path = std::filesystem::absolute(directory).wstring();
			for (auto file : { L"sl.common.dll", L"sl.dlss_d.dll", L"nvngx_dlssd.dll", L"sl.interposer.dll" })
				if (!std::filesystem::is_regular_file(directory / file))
					throw std::runtime_error("Missing StreamlineDX12 RR component");
			module = LoadLibraryW((directory / L"sl.interposer.dll").c_str());
			if (!module || module == dx11)
				throw std::runtime_error("Cannot load a separate DX12 Streamline runtime");
			auto init = Resolve<PFun_slInit>("slInit");
			auto bind = Resolve<PFun_slSetD3DDevice>("slSetD3DDevice");
			auto supported = Resolve<PFun_slIsFeatureSupported>("slIsFeatureSupported");
			auto feature = Resolve<PFun_slGetFeatureFunction>("slGetFeatureFunction");
			shutdown = Resolve<PFun_slShutdown>("slShutdown");
			getToken = Resolve<PFun_slGetNewFrameToken>("slGetNewFrameToken");
			api.constants = Resolve<PFun_slSetConstants>("slSetConstants");
			api.evaluate = Resolve<PFun_slEvaluateFeature>("slEvaluateFeature");
			api.release = Resolve<PFun_slFreeResources>("slFreeResources");
			sl::Preferences pref{};
			const sl::Feature wanted[] = { sl::kFeatureDLSS_RR };
			searchPath = path.c_str();
			pref.pathsToPlugins = &searchPath;
			pref.numPathsToPlugins = 1;
			pref.featuresToLoad = wanted;
			pref.numFeaturesToLoad = 1;
			pref.engine = sl::EngineType::eCustom;
			pref.engineVersion = "1.0.0";
			pref.projectId = "f8776929-c969-43bd-ac2b-294b4de58aac";
			pref.renderAPI = sl::RenderAPI::eD3D12;
			pref.flags = sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
			pref.showConsole = false;
			pref.logLevel = sl::LogLevel::eOff;
			Backend::Check(init(pref, sl::kSDKVersion), "DX12 init");
			initialized = true;
			try {
				Backend::Check(bind(device), "bind DX12");
				auto luid = device->GetAdapterLuid();
				sl::AdapterInfo adapter{};
				adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
				adapter.deviceLUIDSizeInBytes = sizeof(luid);
				Backend::Check(supported(sl::kFeatureDLSS_RR, adapter), "device support");
				void* options{};
				Backend::Check(feature(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", options), "resolve options");
				api.options = reinterpret_cast<PFun_slDLSSDSetOptions*>(options);
				if (!api)
					throw std::runtime_error("RR runtime incomplete");
			} catch (...) {
				Shutdown();
				throw;
			}
		}

		void Shutdown()
		{
			if (initialized) {
				shutdown();
				initialized = false;
			}
		}
	};
}
