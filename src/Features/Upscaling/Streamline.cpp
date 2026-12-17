#include "Streamline.h"
#include "RRRuntime.h"
#include "RRSession.h"
#include "Utils/GpuTimestamps.h"
#include <bit>

#include <algorithm>
#include <cmath>
#include <dxgi.h>
#include <dxgi1_3.h>

#include "../../Deferred.h"
#include "../../Hooks.h"
#include "../../State.h"
#include "../../Util.h"
#include "../Upscaling.h"
#include "DX12SwapChain.h"
#include "Utils/Logging.h"

namespace
{
	constexpr UINT NVIDIA_VENDOR_ID = 0x10DE;
}

void LoggingCallback(sl::LogType type, const char* msg)
{
	// Remove trailing newlines from the raw message
	std::string rawMsg(msg);
	while (!rawMsg.empty() && (rawMsg.back() == '\n' || rawMsg.back() == '\r'))
		rawMsg.pop_back();

	// Remove leading bracketed metadata
	const char* p = msg;
	while (*p == '[') {
		const char* close = strchr(p, ']');
		if (!close)
			break;
		p = close + 1;
		// Skip whitespace after each bracketed section
		while (*p == ' ' || *p == '\t') ++p;
	}
	// Now p points to the first non-bracketed section (file/line info or message)
	std::string cleanMsg(p);
	// Trim leading/trailing whitespace and newlines
	size_t start = cleanMsg.find_first_not_of(" \t\r\n");
	size_t end = cleanMsg.find_last_not_of(" \t\r\n");
	if (start != std::string::npos && end != std::string::npos)
		cleanMsg = cleanMsg.substr(start, end - start + 1);
	else
		cleanMsg.clear();

	// If the cleaned message is empty or only bracketed tokens, log the raw message
	bool onlyBrackets = true;
	for (char c : cleanMsg) {
		if (c != '[' && c != ']' && c != ' ' && c != '\t') {
			onlyBrackets = false;
			break;
		}
	}
	if (cleanMsg.empty() || onlyBrackets) {
		logger::info("[StreamlineSDK:RAW] {}", rawMsg);
		return;
	}

	// Use a clear prefix
	const char* prefix = "[StreamlineSDK]";
	switch (type) {
	case sl::LogType::eInfo:
		logger::info("{} {}", prefix, cleanMsg);
		break;
	case sl::LogType::eWarn:
		logger::warn("{} {}", prefix, cleanMsg);
		break;
	case sl::LogType::eError:
		logger::error("{} {}", prefix, cleanMsg);
		break;
	}
}

std::vector<std::pair<std::string, std::string>> Streamline::dllVersions = {};

void Streamline::LoadInterposer()
{
	triedInitialization = true;

	std::wstring interposerPath = std::wstring(Streamline::PluginDir) + L"\\sl.interposer.dll";
	interposer = LoadLibraryW(interposerPath.c_str());
	if (interposer == nullptr) {
		DWORD errorCode = GetLastError();
		logger::info("[Streamline] Failed to load interposer: Error Code {0:x}", errorCode);
		return;
	} else {
		logger::info("[Streamline] Interposer loaded at address: {0:p}", static_cast<void*>(interposer));
	}

	// Dynamically log all DLL versions in the Streamline plugin directory
	std::filesystem::path pluginDir = std::filesystem::path(Streamline::PluginDir);
	Streamline::dllVersions = Util::EnumerateDllVersions(pluginDir);
	for (const auto& [name, versionStr] : Streamline::dllVersions)
		logger::info("[Streamline] {} version: {}", name, versionStr);

	logger::info("[Streamline] Initializing Streamline");

	sl::Preferences pref;

	sl::Feature featuresToLoad[] = { sl::kFeatureDLSS, sl::kFeatureReflex, sl::kFeaturePCL };

	pref.featuresToLoad = featuresToLoad;
	pref.numFeaturesToLoad = _countof(featuresToLoad);

	// Set log level from settings
	switch (globals::features::upscaling.settings.streamlineLogLevel) {
	case 2:
		pref.logLevel = sl::LogLevel::eVerbose;
		break;
	case 1:
		pref.logLevel = sl::LogLevel::eDefault;
		break;
	case 0:
	default:
		pref.logLevel = sl::LogLevel::eOff;
		break;
	}
	pref.logMessageCallback = LoggingCallback;
	pref.showConsole = false;
	std::error_code pluginPathError;
	auto pluginDirAbsolute = std::filesystem::absolute(std::filesystem::path(Streamline::PluginDir), pluginPathError);
	if (pluginPathError)
		pluginDirAbsolute = std::filesystem::path(Streamline::PluginDir);
	static std::wstring pluginDirAbsoluteW;
	pluginDirAbsoluteW = pluginDirAbsolute.wstring();
	static const wchar_t* pluginPaths[1]{};
	pluginPaths[0] = pluginDirAbsoluteW.c_str();
	pref.pathsToPlugins = pluginPaths;
	pref.numPathsToPlugins = 1;
	logger::info("[Streamline] Plugin search path: {}", pluginDirAbsolute.string());

	pref.engine = sl::EngineType::eCustom;
	pref.engineVersion = "1.0.0";
	pref.projectId = "f8776929-c969-43bd-ac2b-294b4de58aac";

	pref.renderAPI = sl::RenderAPI::eD3D11;
	pref.flags = sl::PreferenceFlags::eUseManualHooking;

	// Hook up all of the functions exported by the SL Interposer Library
	slInit = (PFun_slInit*)GetProcAddress(interposer, "slInit");
	slShutdown = (PFun_slShutdown*)GetProcAddress(interposer, "slShutdown");
	slIsFeatureSupported = (PFun_slIsFeatureSupported*)GetProcAddress(interposer, "slIsFeatureSupported");
	slIsFeatureLoaded = (PFun_slIsFeatureLoaded*)GetProcAddress(interposer, "slIsFeatureLoaded");
	slSetFeatureLoaded = (PFun_slSetFeatureLoaded*)GetProcAddress(interposer, "slSetFeatureLoaded");
	slEvaluateFeature = (PFun_slEvaluateFeature*)GetProcAddress(interposer, "slEvaluateFeature");
	slAllocateResources = (PFun_slAllocateResources*)GetProcAddress(interposer, "slAllocateResources");
	slFreeResources = (PFun_slFreeResources*)GetProcAddress(interposer, "slFreeResources");
	slSetTag = (PFun_slSetTag*)GetProcAddress(interposer, "slSetTag");
	slGetFeatureRequirements = (PFun_slGetFeatureRequirements*)GetProcAddress(interposer, "slGetFeatureRequirements");
	slGetFeatureVersion = (PFun_slGetFeatureVersion*)GetProcAddress(interposer, "slGetFeatureVersion");
	slUpgradeInterface = (PFun_slUpgradeInterface*)GetProcAddress(interposer, "slUpgradeInterface");
	slSetConstants = (PFun_slSetConstants*)GetProcAddress(interposer, "slSetConstants");
	slGetNativeInterface = (PFun_slGetNativeInterface*)GetProcAddress(interposer, "slGetNativeInterface");
	slGetFeatureFunction = (PFun_slGetFeatureFunction*)GetProcAddress(interposer, "slGetFeatureFunction");
	slGetNewFrameToken = (PFun_slGetNewFrameToken*)GetProcAddress(interposer, "slGetNewFrameToken");
	slSetD3DDevice = (PFun_slSetD3DDevice*)GetProcAddress(interposer, "slSetD3DDevice");

	if (SL_FAILED(res, slInit(pref, sl::kSDKVersion))) {
		logger::critical("[Streamline] Failed to initialize Streamline: slInit returned {} ({})", magic_enum::enum_name(res), std::to_underlying(res));
	} else {
		initialized = true;
		featureDLSS = false;
		featureReflex = false;
		featurePCL = false;
		reflexSupportedOnCurrentAdapter = false;
		reflexOptionsCache = {};
		lastReflexSleepFrame = UINT32_MAX;
		logger::info("[Streamline] Successfully initialized Streamline");
	}
}

void Streamline::CheckFeatures(IDXGIAdapter* a_adapter)
{
	logger::info("[Streamline] Checking features");
	DXGI_ADAPTER_DESC adapterDesc;
	a_adapter->GetDesc(&adapterDesc);
	reflexSupportedOnCurrentAdapter = adapterDesc.VendorId == NVIDIA_VENDOR_ID;

	sl::AdapterInfo adapterInfo;
	adapterInfo.deviceLUID = (uint8_t*)&adapterDesc.AdapterLuid;
	adapterInfo.deviceLUIDSizeInBytes = sizeof(LUID);

	auto checkFeatureAvailability = [&](sl::Feature feature, const char* featureName, bool& outAvailable) {
		outAvailable = false;
		bool loaded = false;
		if (SL_FAILED(result, slIsFeatureLoaded(feature, loaded))) {
			logger::warn("[Streamline] {} load-state query failed: {}", featureName, magic_enum::enum_name(result));
			return;
		}
		if (!loaded) {
			logger::info("[Streamline] {} feature is not loaded", featureName);
			sl::FeatureRequirements featureRequirements;
			sl::Result requirementsResult = slGetFeatureRequirements(feature, featureRequirements);
			if (requirementsResult != sl::Result::eOk) {
				logger::info("[Streamline] {} feature failed to load due to: {}", featureName, magic_enum::enum_name(requirementsResult));
			}
			return;
		}

		logger::info("[Streamline] {} feature is loaded", featureName);
		outAvailable = slIsFeatureSupported(feature, adapterInfo) == sl::Result::eOk;
	};

	checkFeatureAvailability(sl::kFeatureDLSS, "DLSS", featureDLSS);
	const auto& host = globals::features::upscaling;
	if (featureDLSS && host.d3d12SwapChainActive && host.dx12SwapChain.commandQueue && !rrRuntime) {
		try {
			rrRuntime = std::make_shared<RayReconstruction::Runtime12>();
			rrRuntime->Init(L"Data/Shaders/Upscaling/StreamlineDX12", interposer, host.dx12SwapChain.d3d12Device.get());
			featureRR = true;
		} catch (const std::exception& e) {
			logger::warn("[DLSS-RR CS206] {}. Keeping DLSS SR.", e.what());
		}
	}
	logger::info("[DLSS-RR CS206] DX12 proxy {}, RR available {}, selected {}", host.d3d12SwapChainActive, featureRR, RRSession::selected.load());
	if (reflexSupportedOnCurrentAdapter) {
		checkFeatureAvailability(sl::kFeatureReflex, "Reflex", featureReflex);
		checkFeatureAvailability(sl::kFeaturePCL, "PCL", featurePCL);
	} else {
		featureReflex = false;
		featurePCL = false;
	}

	if (featureDLSS) {
		isRTXBelow40series = IsRTXAndBelow40Series(a_adapter);

		if (isRTXBelow40series)
			logger::info("[Streamline] Older RTX GPU detected, DLSS 4.0 will be used instead of DLSS 4.5");
		else
			logger::info("[Streamline] Newer RTX GPU detected, DLSS 4.5 will be used instead of DLSS 4.0");
	}

	logger::info("[Streamline] DLSS {} available", featureDLSS ? "is" : "is not");
	if (reflexSupportedOnCurrentAdapter) {
		logger::info("[Streamline] Reflex {} available", featureReflex ? "is" : "is not");
		logger::info("[Streamline] PCL {} available", featurePCL ? "is" : "is not");
	} else {
		logger::info("[Streamline] Reflex/PCL disabled on non-NVIDIA adapter");
	}
	reflexOptionsCache = {};
	lastReflexSleepFrame = UINT32_MAX;
}

void Streamline::PostDevice()
{
	// Hook up all of the feature functions using the sl function slGetFeatureFunction

	if (featureDLSS) {
		slGetFeatureFunction(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", (void*&)slDLSSGetOptimalSettings);
		slGetFeatureFunction(sl::kFeatureDLSS, "slDLSSGetState", (void*&)slDLSSGetState);
		slGetFeatureFunction(sl::kFeatureDLSS, "slDLSSSetOptions", (void*&)slDLSSSetOptions);
	}

	slReflexGetState = nullptr;
	slReflexSleep = nullptr;
	slReflexSetOptions = nullptr;
	slPCLSetMarker = nullptr;
	featureReflex = false;
	featurePCL = false;

	if (slGetFeatureFunction && reflexSupportedOnCurrentAdapter) {
		if (slSetFeatureLoaded) {
			// Reflex/PCL availability can change after device bind; request explicit load here.
			const auto requestFeatureLoad = [&](sl::Feature feature, const char* featureName) {
				const sl::Result loadResult = slSetFeatureLoaded(feature, true);
				if (loadResult != sl::Result::eOk)
					logger::warn("[Streamline] Failed to request {} load: {}", featureName, magic_enum::enum_name(loadResult));
			};

			requestFeatureLoad(sl::kFeatureReflex, "Reflex");
			requestFeatureLoad(sl::kFeaturePCL, "PCL");
		}

		const auto bindFeatureFn = [&](sl::Feature feature, const char* functionName, void*& fn) {
			fn = nullptr;
			const sl::Result bindResult = slGetFeatureFunction(feature, functionName, fn);
			if (bindResult != sl::Result::eOk)
				logger::warn("[Streamline] {} bind failed with {}", functionName, magic_enum::enum_name(bindResult));
			return bindResult == sl::Result::eOk && fn != nullptr;
		};

		// Keep runtime controls strict: only advertise Reflex/PCL as available when required entry points bind.
		bool reflexFnsBound = true;
		reflexFnsBound &= bindFeatureFn(sl::kFeatureReflex, "slReflexGetState", (void*&)slReflexGetState);
		reflexFnsBound &= bindFeatureFn(sl::kFeatureReflex, "slReflexSleep", (void*&)slReflexSleep);
		reflexFnsBound &= bindFeatureFn(sl::kFeatureReflex, "slReflexSetOptions", (void*&)slReflexSetOptions);
		featureReflex = reflexFnsBound && slReflexSetOptions && slReflexSleep;

		if (!featureReflex) {
			logger::warn("[Streamline] Reflex functions are missing; Reflex runtime controls will be disabled");
		} else {
			logger::info("[Streamline] Reflex runtime controls are available");
		}

		bool pclFnBound = bindFeatureFn(sl::kFeaturePCL, "slPCLSetMarker", (void*&)slPCLSetMarker);
		featurePCL = pclFnBound && slPCLSetMarker;
		if (!featurePCL) {
			logger::warn("[Streamline] PCL marker function is unavailable; marker optimization requests will be ignored");
		} else {
			logger::info("[Streamline] PCL marker interface is available");
		}
	} else if (!reflexSupportedOnCurrentAdapter) {
		logger::info("[Streamline] Skipping Reflex/PCL binding on non-NVIDIA adapter");
	}

	reflexOptionsCache = {};
	lastReflexSleepFrame = UINT32_MAX;
}

/**
 * @brief Updates and sets camera and frame constants for the current Streamline frame.
 *
 * Populates and submits camera parameters, projection matrices, motion vector settings, and other per-frame constants to the Streamline SDK for the current frame. Uses cached framebuffer data and global state to ensure correct configuration for upscaling and frame generation features.
 */
bool Streamline::EnsureFrameToken()
{
	if (!initialized || !slGetNewFrameToken || !globals::state)
		return false;

	if (!frameChecker.IsNewFrame())
		return frameToken != nullptr;

	static Util::OnceFlag tokenErrorLogged;
	if (SL_FAILED(result, slGetNewFrameToken(frameToken, &globals::state->frameCount))) {
		if (tokenErrorLogged.First())
			logger::error("[Streamline] Could not get frame token: {}", magic_enum::enum_name(result));
		frameToken = nullptr;
		return false;
	}
	tokenErrorLogged.Reset();

	return frameToken != nullptr;
}

bool Streamline::CheckFrameConstants(sl::ViewportHandle p_viewport)
{
	if (!globals::features::upscaling.streamline.initialized)
		return false;

	if (!EnsureFrameToken())
		return false;

	sl::Constants slConstants = {};

	slConstants.cameraAspectRatio = (float)globals::game::graphicsState->screenWidth / (float)globals::game::graphicsState->screenHeight;

	slConstants.cameraFOV = Util::GetVerticalFOVRad();
	slConstants.cameraNear = *globals::game::cameraNear;
	slConstants.cameraFar = *globals::game::cameraFar;

	auto viewMatrix = globals::game::frameBufferCached.GetCameraViewInverse().Transpose();
	auto cameraViewToClip = globals::game::frameBufferCached.GetCameraProjUnjittered().Transpose();

	slConstants.cameraMotionIncluded = sl::Boolean::eTrue;
	slConstants.cameraPinholeOffset = { 0.f, 0.f };
	slConstants.cameraRight = { viewMatrix._11, viewMatrix._12, viewMatrix._13 };
	slConstants.cameraUp = { viewMatrix._21, viewMatrix._22, viewMatrix._23 };
	slConstants.cameraFwd = { viewMatrix._31, viewMatrix._32, viewMatrix._33 };
	slConstants.cameraPos = *(sl::float3*)&globals::game::frameBufferCached.GetCameraPosAdjust();
	slConstants.cameraViewToClip = *(sl::float4x4*)&cameraViewToClip;
	slConstants.depthInverted = sl::Boolean::eFalse;

	recalculateCameraMatrices(slConstants);

	auto& upscaling = globals::features::upscaling;
	auto jitter = upscaling.jitter;
	slConstants.jitterOffset = { -jitter.x, -jitter.y };
	slConstants.reset = globals::state->ShouldResetHistory() ? sl::Boolean::eTrue : sl::Boolean::eFalse;

	slConstants.mvecScale = { 1.0f, 1.0f };
	slConstants.motionVectors3D = sl::Boolean::eFalse;
	slConstants.motionVectorsInvalidValue = FLT_MIN;
	slConstants.orthographicProjection = sl::Boolean::eFalse;
	slConstants.motionVectorsDilated = sl::Boolean::eFalse;
	slConstants.motionVectorsJittered = sl::Boolean::eFalse;
	if (featureRR && RRSession::Requested(upscaling)) {
		rrCamera = slConstants;
		rrWorldToView = std::bit_cast<sl::float4x4>(viewMatrix.Invert());
		rrViewToWorld = std::bit_cast<sl::float4x4>(viewMatrix);
		rrFrame.viewToClip = slConstants.cameraViewToClip;
		rrFrame.clipToView = slConstants.clipToCameraView;
		rrFrame.farDepth = 1.0f;
	}
	rrReset = slConstants.reset == sl::Boolean::eTrue;
	if (featureRR && rrActive.load())
		slConstants.reset = sl::Boolean::eTrue;

	if (SL_FAILED(res, slSetConstants(slConstants, *frameToken, p_viewport))) {
		logger::error("[Streamline] Could not set constants");
		return false;
	}

	return true;
}

bool Streamline::IsRTXAndBelow40Series(IDXGIAdapter* a_adapter)
{
	DXGI_ADAPTER_DESC adapterDesc = {};

	a_adapter->GetDesc(&adapterDesc);

	UINT vendorId = adapterDesc.VendorId;
	UINT deviceId = adapterDesc.DeviceId;

	// Check if NVIDIA
	if (vendorId != 0x10DE)
		return false;

	// RTX 30 series (Ampere) - 0x2200-0x25FF
	if (deviceId >= 0x2200 && deviceId <= 0x2600)
		return true;

	// RTX 20 series (Turing with RT cores) - 0x1E00-0x1FFF
	if (deviceId >= 0x1E00 && deviceId <= 0x1FFF)
		return true;

	return false;
}

void Streamline::SetDLSSOptions(sl::ViewportHandle p_viewport, uint32_t width)
{
	sl::DLSSOptions dlssOptions{};

	// Map quality mode to DLSS mode
	uint32_t qualityMode = globals::features::upscaling.settings.qualityMode;
	switch (qualityMode) {
	case 1:
		dlssOptions.mode = sl::DLSSMode::eMaxQuality;
		break;
	case 2:
		dlssOptions.mode = sl::DLSSMode::eBalanced;
		break;
	case 3:
		dlssOptions.mode = sl::DLSSMode::eMaxPerformance;
		break;
	case 4:
		dlssOptions.mode = sl::DLSSMode::eUltraPerformance;
		break;
	default:
		dlssOptions.mode = sl::DLSSMode::eDLAA;
		break;
	}

	dlssOptions.outputWidth = width;
	dlssOptions.outputHeight = (uint)globals::game::graphicsState->screenHeight;

	// Detect HDR from kMAIN format at runtime
	{
		auto renderer = globals::game::renderer;
		auto& main = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
		D3D11_TEXTURE2D_DESC mainDesc;
		static_cast<ID3D11Texture2D*>(REX::W32::AsReal(main.texture))->GetDesc(&mainDesc);
		bool isHDR = mainDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM;
		dlssOptions.colorBuffersHDR = isHDR ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	}
	dlssOptions.useAutoExposure = sl::Boolean::eTrue;

	std::optional<sl::DLSSPreset> customPreset;
	switch (globals::features::upscaling.settings.presetDLSS) {
	case 1:
		customPreset = sl::DLSSPreset::ePresetJ;
		break;
	case 2:
		customPreset = sl::DLSSPreset::ePresetK;
		break;
	case 3:
		customPreset = sl::DLSSPreset::ePresetL;
		break;
	case 4:
		customPreset = sl::DLSSPreset::ePresetM;
		break;
	}

	if (customPreset.has_value()) {
		dlssOptions.dlaaPreset = customPreset.value();
		dlssOptions.ultraQualityPreset = customPreset.value();
		dlssOptions.qualityPreset = customPreset.value();
		dlssOptions.balancedPreset = customPreset.value();
		dlssOptions.performancePreset = customPreset.value();
		dlssOptions.ultraPerformancePreset = customPreset.value();
	} else if (isRTXBelow40series) {
		dlssOptions.dlaaPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.ultraQualityPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.qualityPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.balancedPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.performancePreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.ultraPerformancePreset = sl::DLSSPreset::ePresetM;
	} else {
		dlssOptions.dlaaPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.ultraQualityPreset = sl::DLSSPreset::ePresetJ;
		dlssOptions.qualityPreset = sl::DLSSPreset::ePresetM;
		dlssOptions.balancedPreset = sl::DLSSPreset::ePresetM;
		dlssOptions.performancePreset = sl::DLSSPreset::ePresetM;
		dlssOptions.ultraPerformancePreset = sl::DLSSPreset::ePresetL;
	}

	dlssOptions.preExposure = globals::state->preExposure;
	dlssOptions.sharpness = 0.0f;

	if (SL_FAILED(result, slDLSSSetOptions(p_viewport, dlssOptions))) {
		logger::critical("[Streamline] Could not enable DLSS");
	}
}

// Sample both paths at the same D3D11 boundaries. Never wait for a timing query.
struct RayReconstruction::PathTiming
{
	using Guard = RRSession::LatencyGuard;
	Guard guard;
	Guard::Action action{};
	Util::TimestampQueryBatch queries;
	unsigned interval{}, samples{};
	double sum{};
	bool pending{}, recording{}, rr{};
	uint32_t width{}, height{}, outWidth{}, outHeight{};

	PathTiming() { queries.Configure(1, "Upscaling::DLSS path"); }

	void RestartSeries(bool keepLimit)
	{
		if (!keepLimit)
			guard = {};
		guard.ClearWindow();
		action = Guard::Action::None;
		pending = false;
		samples = 0;
		sum = 0;
		RRSession::pathMs.store(0);
		RRSession::modelMs.store(0);
		RRSession::limited.store(guard.singleFrame);
	}

	void Begin(ID3D11Device* device, ID3D11DeviceContext* ctx)
	{
		if (++interval % 4 != 0 || queries.CreationFailed())
			return;
		if (pending) {
			const auto result = queries.TryResolve(ctx, [&](uint32_t, uint64_t ticks, uint64_t frequency) {
				const auto ms = static_cast<double>(ticks) * 1000.0 / frequency;
				sum += ms;
				if (rr)
					action = guard.Observe(ms, width, height);
				if (++samples == Guard::window) {
					if (rr)
						RRSession::pathMs.store(static_cast<float>(sum / samples));
					logger::info("[DLSS-RR CS206] DX11 {} path {}x{} -> {}x{}, {:.3f} ms ({} samples)",
						rr ? "RR" : "SR", width, height, outWidth, outHeight, sum / samples, samples);
					samples = 0;
					sum = 0;
				}
			});
			if (result == Util::TimestampQueryBatch::Status::NotReady)
				return;
			pending = false;
		}
		queries.Reset();
		if (queries.BeginBatch(device, ctx)) {
			recording = queries.BeginInterval(device, ctx) >= 0;
			if (!recording)
				queries.EndBatch(ctx);
		}
	}

	void End(ID3D11DeviceContext* ctx, bool usedRR, const sl::Extent& input, const sl::Extent& output, bool valid)
	{
		if (!recording)
			return;
		queries.CommitInterval(ctx);
		queries.EndBatch(ctx);
		recording = false;
		pending = valid;
		if (rr != usedRR || width != input.width || height != input.height || outWidth != output.width || outHeight != output.height) {
			samples = 0;
			sum = 0;
			rr = usedRR;
			width = input.width;
			height = input.height;
			outWidth = output.width;
			outHeight = output.height;
		}
	}
};

namespace
{
	// A busy queue is recoverable. Keep the last viewport alive, including when a
	// resolution change or manual rebuild races an outstanding submission.
	bool RRProgressReady(const RayReconstruction::Backend& backend, RayReconstruction::Backend::Progress progress)
	{
		using Progress = RayReconstruction::Backend::Progress;
		const bool waiting = progress == Progress::Pending;
		if (RRSession::waiting.exchange(waiting) != waiting) {
			if (waiting) {
				logger::warn("[DLSS-RR CS206] Queue busy, temporary SR. Submitted {}, input {}, output {}, frame {}",
					backend.serial, backend.input12->GetCompletedValue(), backend.output12->GetCompletedValue(), globals::state->frameCount);
			} else if (progress == Progress::Ready) {
				logger::info("[DLSS-RR CS206] Queue drained, frame {}", globals::state->frameCount);
			}
		}
		return progress == Progress::Ready;
	}
}

void Streamline::ReleaseRR()
{
	rrActive = false;
	if (rrBackend) {
		const auto result = rrBackend->Retire();
		if (RRProgressReady(*rrBackend, result)) {
			rrOutputView = nullptr;
			rrBackend.reset();
		} else if (result == RayReconstruction::Backend::Progress::Failed) {
			rrFailed = true;
			logger::warn("[DLSS-RR CS206] Cannot safely release RR, retaining resources and using SR");
		}
	}
	RRSession::stable = {};
	RRSession::prepared.store(false);
	RRSession::rebuild.store(false);
	if (rrTiming)
		rrTiming->RestartSeries(false);
	rrConstants.reset();
}

bool Streamline::PrepareRR(const sl::Extent& input, const sl::Extent& output, bool requested)
{
	using Backend = RayReconstruction::Backend;
	using Action = RRSession::LatencyGuard::Action;
	constexpr ULONGLONG idleLifetimeMs = 10000;
	const auto now = GetTickCount64();
	if (!requested && rrBackend) {
		if (!rrBackend->idleSince) {
			rrBackend->idleSince = now;
			if (rrTiming)
				rrTiming->RestartSeries(false);
			rrBackend->singleFrame = false;
		}
		if (rrBackend->retiring || now - rrBackend->idleSince >= idleLifetimeMs)
			ReleaseRR();
	}
	const auto& upscaling = globals::features::upscaling;
	if (!upscaling.settings.qualityMode || input.width >= output.width || input.height >= output.height)
		return false;
	constexpr uint32_t qualityMap[]{ 0, 2, 1, 0, 3 };
	if (upscaling.settings.qualityMode >= std::size(qualityMap))
		return false;
	const auto quality = qualityMap[upscaling.settings.qualityMode];
	const RayReconstruction::Config config{ input.width, input.height, output.width, output.height, quality, false };
	if (!RRSession::stable.Observe(config) || !requested)
		return false;

	const bool changed = rrBackend && rrBackend->cfg != config;
	const bool manual = RRSession::rebuild.exchange(false);
	const auto action = rrTiming ? std::exchange(rrTiming->action, Action::None) : Action::None;
	if (changed || manual || action == Action::Rebuild || (rrBackend && rrBackend->retiring)) {
		rrActive = false;
		if (rrBackend) {
			const auto result = rrBackend->Retire();
			if (!RRProgressReady(*rrBackend, result)) {
				if (result == Backend::Progress::Failed)
					throw std::runtime_error("Could not retire DX12 RR viewport");
				// Retire remembers the request across SR frames.
				RRSession::prepared.store(false);
				return false;
			}
		}
		logger::info("[DLSS-RR CS206] Rebuild reason {}, path {:.2f} ms, model {:.2f} ms, frame {}",
			changed ? "resolution" : manual ? "manual" : action == Action::Rebuild ? "persistent latency" : "deferred release",
			RRSession::pathMs.load(), RRSession::modelMs.load(), globals::state->frameCount);
		rrOutputView = nullptr;
		rrBackend.reset();
		rrConstants.reset();
		RRSession::prepared.store(false);
		if (rrTiming)
			rrTiming->RestartSeries(!changed && !manual);
	} else if (action == Action::Limit) {
		logger::warn("[DLSS-RR CS206] Limiting RR to one outstanding submission, path {:.2f} ms, model {:.2f} ms, frame {}",
			RRSession::pathMs.load(), RRSession::modelMs.load(), globals::state->frameCount);
		RRSession::limited.store(true);
	}
	if (!rrBackend) {
		logger::info("[DLSS-RR CS206] Initializing: {}x{} -> {}x{}, quality {}, reverse Z {}", input.width, input.height, output.width, output.height, quality, config.inverted);
		rrBackend = std::make_shared<Backend>();
		auto& chain = upscaling.dx12SwapChain;
		rrBackend->Init(globals::d3d::device, globals::d3d::context, config,
			chain.d3d12Device.get(), chain.commandQueue.get(),
			rrRuntime->api);
		Util::SetResourceName(rrBackend->inputFence.get(), "RR::InputReady");
		Util::SetResourceName(rrBackend->outputFence.get(), "RR::OutputReady");
		for (UINT i = 0; i < Backend::Count; ++i) {
			Util::SetResourceName(rrBackend->textures[i].get(), "RR::Surface%u", i);
			Util::SetResourceName(rrBackend->uav[i].get(), "RR::Surface%u UAV", i);
		}
		rrConstants = std::make_unique<ConstantBuffer>(ConstantBufferDesc<RRFrame>(), "RR::Frame");
	}
	rrBackend->idleSince = 0;
	rrBackend->singleFrame = rrTiming && rrTiming->guard.singleFrame;
	RRSession::prepared.store(true);
	return true;
}

bool Streamline::EvaluateRR(const sl::Extent& input, const sl::Extent& output, ID3D11Resource* destination)
{
	using Backend = RayReconstruction::Backend;
	TracyD3D11Zone(globals::state->tracyCtx, "Upscaling::RayReconstruction");
	auto& targets = globals::game::renderer->GetRuntimeData().renderTargets;
	auto& depth = globals::game::renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
	auto& main = targets[RE::RENDER_TARGETS::kMAIN];
	auto& albedo = targets[ALBEDO];
	auto& reflectance = targets[REFLECTANCE];
	auto& normals = targets[NORMALROUGHNESS];
	if (!albedo.texture || !reflectance.texture || !normals.SRV || !depth.depthSRV || !main.texture ||
		!destination || input.width >= output.width || input.height >= output.height)
		return false;

	D3D11_TEXTURE2D_DESC desc{};
	REX::W32::AsReal(main.texture)->GetDesc(&desc);
	if (desc.Width != output.width || desc.Height != output.height)
		return false;
	auto& upscaling = globals::features::upscaling;
	const bool convert = desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT;
	if (convert && (!upscaling.sharpenerTexture || !upscaling.sharpenerTexture->uav ||
			upscaling.sharpenerTexture->resource.get() != destination))
		return false;
	if (!rrShader)
		rrShader.attach(reinterpret_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data/Shaders/Upscaling/RayReconstructionCS.hlsl", {}, "cs_5_0")));
	if (convert && !rrConvert)
		rrConvert.attach(reinterpret_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data/Shaders/Upscaling/RRResolveCS.hlsl", {}, "cs_5_0")));
	if (!rrShader || (convert && !rrConvert))
		throw std::runtime_error("RR compute shader unavailable");
	if (convert && !rrOutputView) {
		winrt::check_hresult(globals::d3d::device->CreateShaderResourceView(rrBackend->textures[Backend::Output].get(), nullptr, rrOutputView.put()));
		Util::SetResourceName(rrOutputView.get(), "RR::Output SRV");
	}
	sl::FrameToken* token12 = nullptr;
	if (rrRuntime->getToken(token12, &globals::state->frameCount) != sl::Result::eOk || !token12)
		return false;
	auto* motion = upscaling.motionVectorCopyTexture;
	if (!main.SRV || !albedo.SRV || !reflectance.SRV || !motion || !motion->srv)
		return false;
	const auto progress = rrBackend->Acquire();
	if (!RRProgressReady(*rrBackend, progress)) {
		if (progress == Backend::Progress::Failed)
			throw std::runtime_error("RR fence failure or device removed");
		return false;
	}
	rrFrame.width = input.width;
	rrFrame.height = input.height;
	rrConstants->Update(rrFrame);
	auto context = globals::d3d::context;
	ID3D11Buffer* constants = rrConstants->CB();
	winrt::com_ptr<ID3D11Buffer> oldCB;
	context->CSGetConstantBuffers(0, 1, oldCB.put());
	ID3D11ShaderResourceView* views[]{ REX::W32::AsReal(normals.SRV), REX::W32::AsReal(depth.depthSRV),
		REX::W32::AsReal(main.SRV), motion->srv.get(), REX::W32::AsReal(albedo.SRV), REX::W32::AsReal(reflectance.SRV) };
	ID3D11UnorderedAccessView* outputs[Backend::Output]{};
	for (UINT i = 0; i < Backend::Output; ++i)
		outputs[i] = rrBackend->uav[i].get();
	context->CSSetConstantBuffers(0, 1, &constants);
	context->CSSetShaderResources(0, _countof(views), views);
	context->CSSetUnorderedAccessViews(0, _countof(outputs), outputs, nullptr);
	context->CSSetShader(rrShader.get(), nullptr, 0);
	context->Dispatch((input.width + 7) / 8, (input.height + 7) / 8, 1);
	context->CSSetShader(nullptr, nullptr, 0);
	constants = oldCB.get();
	context->CSSetConstantBuffers(0, 1, &constants);
	ID3D11UnorderedAccessView* emptyOutputs[_countof(outputs)]{};
	ID3D11ShaderResourceView* emptyViews[_countof(views)]{};
	context->CSSetUnorderedAccessViews(0, _countof(emptyOutputs), emptyOutputs, nullptr);
	context->CSSetShaderResources(0, _countof(emptyViews), emptyViews);
	rrCamera.reset = (rrReset || !rrActive.load()) ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	rrBackend->colorHDR = desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM;
	rrBackend->Evaluate(*token12, rrCamera, rrWorldToView, rrViewToWorld, globals::state->preExposure);
	if (convert) {
		auto* source = rrOutputView.get();
		auto* target = upscaling.sharpenerTexture->uav.get();
		context->CSSetShaderResources(0, 1, &source);
		context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
		context->CSSetShader(rrConvert.get(), nullptr, 0);
		context->Dispatch((output.width + 7) / 8, (output.height + 7) / 8, 1);
		context->CSSetShaderResources(0, 1, emptyViews);
		context->CSSetUnorderedAccessViews(0, 1, emptyOutputs, nullptr);
		context->CSSetShader(nullptr, nullptr, 0);
	} else {
		context->CopyResource(destination, rrBackend->textures[Backend::Output].get());
	}
	const auto count = rrBackend->serial;
	if (!rrActive.exchange(true) || count == 60 || count % 600 == 0) {
		logger::info("[DLSS-RR CS206] Active F, {}x{} -> {}x{}, submitted {}, frame {}, FSR FG {}, convert {}",
			input.width, input.height, output.width, output.height, count, globals::state->frameCount, upscaling.IsFrameGenerationActive(), convert);
	}
	auto& stats = *rrBackend;
	if (stats.samples >= 32) {
		const auto gpu = stats.timed ? std::format("{:.3f} ms", stats.gpuMs / stats.timed) : "n/a";
		RRSession::modelMs.store(stats.timed ? static_cast<float>(stats.gpuMs / stats.timed) : 0.f);
		logger::info("[DLSS-RR CS206] {}x{} -> {}x{}, {} frames, host {:.3f} ms (includes throttle {:.3f} ms), GPU {} ({} samples), frame {}",
			input.width, input.height, output.width, output.height, stats.samples, stats.hostMs / stats.samples,
			stats.throttleMs / stats.samples, gpu, stats.timed, globals::state->frameCount);
		stats.hostMs = stats.gpuMs = stats.throttleMs = 0;
		stats.samples = stats.timed = 0;
	}
	return true;
}

void Streamline::EvaluateDLSS(sl::ViewportHandle vp,
	ID3D11Resource* colorIn, ID3D11Resource* colorOut, ID3D11Resource* depth,
	ID3D11Resource* mvec, ID3D11Resource* reactiveMask, ID3D11Resource* transparencyMask,
	const sl::Extent& extentIn, const sl::Extent& extentOut, uint32_t outputWidth)
{
	// Minimizing the window shrinks the engine's targets to 8x8, which NGX rejects (eErrorNGXFailed)
	if (extentIn.width < 16 || extentIn.height < 16 || extentOut.width < 16 || extentOut.height < 16)
		return;

	auto context = globals::d3d::context;

	sl::Resource colorInRes = { sl::ResourceType::eTex2d, colorIn, 0 };
	sl::Resource colorOutRes = { sl::ResourceType::eTex2d, colorOut, 0 };
	sl::Resource depthRes = { sl::ResourceType::eTex2d, depth, 0 };
	sl::Resource mvecRes = { sl::ResourceType::eTex2d, mvec, 0 };
	sl::Resource reactiveMaskRes = { sl::ResourceType::eTex2d, reactiveMask, 0 };
	sl::Resource transparencyMaskRes = { sl::ResourceType::eTex2d, transparencyMask, 0 };

	if (!CheckFrameConstants(vp))
		return;

	const bool emitPCLMarkers =
		globals::features::upscaling.settings.reflexUseMarkersToOptimize &&
		reflexOptionsCache.useMarkersToOptimize &&
		featurePCL;
	const auto emitPCLMarker = [&](sl::PCLMarker marker, const char* stageName, uint32_t stageIndex) {
		if (!emitPCLMarkers || !slPCLSetMarker || !frameToken)
			return;
		const sl::Result markerResult = slPCLSetMarker(marker, *frameToken);
		if (markerResult != sl::Result::eOk) {
			static Util::OnceFlag markerErrorLogged[2];
			const uint32_t boundedStageIndex = std::min(stageIndex, 1u);
			if (!markerErrorLogged[boundedStageIndex].First())
				return;
			logger::warn(
				"[Streamline] slPCLSetMarker({}) failed: {}",
				stageName,
				magic_enum::enum_name(markerResult));
		}
	};

	SetDLSSOptions(vp, outputWidth);

	sl::ResourceTag tags[] = {
		{ &colorInRes, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow, &extentIn },
		{ &colorOutRes, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eOnlyValidNow, &extentOut },
		{ &depthRes, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &extentIn },
		{ &mvecRes, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &extentIn },
		{ &reactiveMaskRes, sl::kBufferTypeBiasCurrentColorHint, sl::ResourceLifecycle::eValidUntilPresent, &extentIn },
		{ &transparencyMaskRes, sl::kBufferTypeTransparencyHint, sl::ResourceLifecycle::eValidUntilPresent, &extentIn }
	};

	sl::ViewportHandle view(vp);
	const sl::BaseStructure* inputs[] = { &view };

	auto state = globals::state;
	if (state->frameAnnotations)
		state->BeginPerfEvent("DLSS Evaluate");

	emitPCLMarker(sl::PCLMarker::eRenderSubmitStart, "DLSS-EvaluateStart", 0);
	const bool measure = featureRR && !state->IsFullScreenMenuOpen() &&
		extentIn.width < extentOut.width && extentIn.height < extentOut.height;
	if (measure) {
		if (!rrTiming)
			rrTiming = std::make_shared<RayReconstruction::PathTiming>();
		rrTiming->Begin(globals::d3d::device, context);
	}
	bool usedRR = false;
	if (featureRR) {
		const auto& host = globals::features::upscaling;
		const bool wantRR = RRSession::Requested(host);
		if (!rrFailed.load()) {
			bool fault = false;
			try {
				if (PrepareRR(extentIn, extentOut, wantRR) && measure) {
					const bool sceneReady = globals::deferred && globals::deferred->sceneDepthFinal;
					if (sceneReady)
						usedRR = EvaluateRR(extentIn, extentOut, colorOut);
					if (!usedRR && !RRSession::waiting.load() && state->frameCount % 300 == 0)
						logger::info("[DLSS-RR CS206] Waiting for scene inputs, deferred depth ready {}, {}x{} -> {}x{}, frame {}",
							sceneReady, extentIn.width, extentIn.height, extentOut.width, extentOut.height, state->frameCount);
				}
			} catch (const winrt::hresult_error& error) {
				fault = true;
				logger::warn("[DLSS-RR CS206] HRESULT 0x{:08X}", static_cast<uint32_t>(error.code()));
			} catch (const std::exception& error) {
				fault = true;
				logger::warn("[DLSS-RR CS206] {}", error.what());
			}
			if (fault) {
				rrFailed = true;
				logger::warn("[DLSS-RR CS206] Stopped for this session, switching to SR. Frame {}", state->frameCount);
				ReleaseRR();
			}
		}
		if (!usedRR && rrActive.exchange(false)) {
			if (rrTiming)
				rrTiming->RestartSeries(wantRR);
			logger::info("[DLSS-RR CS206] SR resumed at frame {}, RR selected: {}", state->frameCount, RRSession::selected.load());
		}
	}
	sl::Result evalResult = sl::Result::eOk;
	if (!usedRR) {
		slSetTag(vp, tags, _countof(tags), context);
		evalResult = slEvaluateFeature(sl::kFeatureDLSS, *frameToken, inputs, _countof(inputs), context);
	}
	if (measure)
		rrTiming->End(context, usedRR, extentIn, extentOut, evalResult == sl::Result::eOk &&
			(usedRR ? rrBackend->serial > 12 : !RRSession::selected.load()));
	if (usedRR)
		context->Flush();
	emitPCLMarker(sl::PCLMarker::eRenderSubmitEnd, "DLSS-EvaluateEnd", 1);

	if (state->frameAnnotations)
		state->EndPerfEvent();

	if (evalResult != sl::Result::eOk) {
		static Util::OnceFlag evalErrorLogged;
		if (evalErrorLogged.First())
			logger::error("[Streamline] slEvaluateFeature failed result={}", (int)evalResult);
	}
}

void Streamline::Upscale(ID3D11Resource* a_upscalingTexture, ID3D11Resource* a_reactiveMask, ID3D11Resource* a_transparencyCompositionMask, ID3D11Resource* a_motionVectors)
{
	auto renderer = globals::game::renderer;
	auto& depthTexture = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];

	float2 screenSize{ (float)globals::game::graphicsState->screenWidth, (float)globals::game::graphicsState->screenHeight };
	auto renderSize = Util::ConvertToDynamic(screenSize);

	// DLSS input and output must not alias. Always write to the intermediate texture,
	// then either sharpen or copy the result back to kMAIN.
	auto& upscaling = globals::features::upscaling;
	ID3D11Resource* colorOut =
		upscaling.sharpenerTexture ? upscaling.sharpenerTexture->resource.get() : a_upscalingTexture;

	sl::Extent extentIn{ 0, 0, (uint)renderSize.x, (uint)renderSize.y };
	sl::Extent extentOut{ 0, 0, (uint)screenSize.x, (uint)screenSize.y };

	EvaluateDLSS(viewport,
		a_upscalingTexture, colorOut,
		REX::W32::AsReal(depthTexture.texture), a_motionVectors, a_reactiveMask, a_transparencyCompositionMask,
		extentIn, extentOut, (uint)screenSize.x);
}

void Streamline::UpdateReflex()
{
	if (!initialized || !reflexSupportedOnCurrentAdapter || !featureReflex || !slReflexSetOptions)
		return;

	const auto applyReflexOptionsIfChanged = [&](const sl::ReflexOptions& options, const char* onFailMessage) {
		if (reflexOptionsCache.valid &&
			reflexOptionsCache.mode == options.mode &&
			reflexOptionsCache.frameLimitUs == options.frameLimitUs &&
			reflexOptionsCache.useMarkersToOptimize == options.useMarkersToOptimize) {
			return;
		}

		if (SL_FAILED(result, slReflexSetOptions(options))) {
			logger::error("[Streamline] {}: {}", onFailMessage, magic_enum::enum_name(result));
			return;
		}

		reflexOptionsCache.valid = true;
		reflexOptionsCache.mode = options.mode;
		reflexOptionsCache.frameLimitUs = options.frameLimitUs;
		reflexOptionsCache.useMarkersToOptimize = options.useMarkersToOptimize;
	};

	const auto& upscaling = globals::features::upscaling;
	const bool reflexBlockedByFrameGeneration = upscaling.IsFrameGenerationDx12PathActive();
	if (reflexBlockedByFrameGeneration) {
		sl::ReflexOptions disabledOptions{};
		disabledOptions.mode = sl::ReflexMode::eOff;
		disabledOptions.frameLimitUs = 0u;
		disabledOptions.useMarkersToOptimize = false;
		applyReflexOptionsIfChanged(disabledOptions, "Failed to disable Reflex while frame-generation DX12 path is active");
		return;
	}

	auto& settings = globals::features::upscaling.settings;

	sl::ReflexOptions options{};
	if (!settings.reflexLowLatencyMode) {
		options.mode = sl::ReflexMode::eOff;
	} else {
		options.mode = settings.reflexLowLatencyBoost ? sl::ReflexMode::eLowLatencyWithBoost : sl::ReflexMode::eLowLatency;
	}

	const float originalReflexFPSLimit = settings.reflexFPSLimit;
	float reflexFPSLimit = originalReflexFPSLimit;
	if (!std::isfinite(reflexFPSLimit)) {
		reflexFPSLimit = 60.0f;
		settings.reflexFPSLimit = reflexFPSLimit;
		logger::warn("[Streamline] reflexFPSLimit is not finite ({}), using {}", originalReflexFPSLimit, reflexFPSLimit);
	}
	const float fpsLimit = std::clamp(reflexFPSLimit, 20.0f, 240.0f);
	options.frameLimitUs = settings.reflexUseFPSLimit ? static_cast<uint32_t>(std::lround(1000000.0 / static_cast<double>(fpsLimit))) : 0u;
	options.useMarkersToOptimize = settings.reflexUseMarkersToOptimize && featurePCL;

	applyReflexOptionsIfChanged(options, "Failed to apply Reflex options");

	if (!slReflexSleep)
		return;

	if (options.mode == sl::ReflexMode::eOff && options.frameLimitUs == 0)
		return;

	const uint32_t currentFrame = globals::state ? globals::state->frameCount : 0;
	// PollInputDevices can run more than once; sleep must happen once per frame token.
	if (lastReflexSleepFrame == currentFrame)
		return;

	if (!EnsureFrameToken())
		return;

	lastReflexSleepFrame = currentFrame;
	if (SL_FAILED(result, slReflexSleep(*frameToken))) {
		logger::warn("[Streamline] Reflex sleep call failed: {}", magic_enum::enum_name(result));
	}
}

/**
 * @brief Releases DLSS resources and disables DLSS for the current viewport.
 *
 * Sets the DLSS mode to off and frees all DLSS-related resources associated with the viewport.
 */
void Streamline::DestroyDLSSResources()
{
	ReleaseRR();
	rrTiming.reset();
	if (!featureDLSS || !slDLSSSetOptions || !slFreeResources)
		return;
	sl::DLSSOptions dlssOptions{};
	dlssOptions.mode = sl::DLSSMode::eOff;

	slDLSSSetOptions(viewport, dlssOptions);
	slFreeResources(sl::kFeatureDLSS, viewport);
}
