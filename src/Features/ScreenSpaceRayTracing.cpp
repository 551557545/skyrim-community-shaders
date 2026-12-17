#include "ScreenSpaceRayTracing.h"

#include <DDSTextureLoader.h>

#include "Deferred.h"
#include "I18n/I18n.h"
#include "Menu.h"
#include "ShaderCache.h"
#include "State.h"

#include "DynamicCubemaps.h"
#include "Profiler.h"

namespace
{
	struct SSRTProfile
	{
		explicit SSRTProfile(const char* name) { globals::profiler->BeginPass(name); }
		~SSRTProfile() { globals::profiler->EndPass(); }
	};
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	ScreenSpaceRayTracing::Settings,
	Enabled,
	EnableSpecular,
	MaxSteps,
	MaxMips,
	Thickness,
	NormalBias,
	BRDFBias,
	UseDynamicCubemapsAsFallback,
	UseDynamicCubemapsAsFallbackSpecular,
	DiffuseSPP,
	EnableDiffuse,
	SpecularMult,
	DiffuseMult,
	AmbientMult,
	OcclusionStrength,
	CubemapNormalization,
	EnableSVGF,
	MaxAccumulatedFrames,
	AtrousIterations,
	ColorPhi,
	NormalPhi)

std::string ScreenSpaceRayTracing::GetDisplayName()
{
	return I18n::GetSingleton()->GetCurrentLocale() == "zh_CN" ? "屏幕空间光线追踪（SSRT）" : GetName();
}

std::pair<std::string, std::vector<std::string>> ScreenSpaceRayTracing::GetFeatureSummary()
{
	if (I18n::GetSingleton()->GetCurrentLocale() == "zh_CN") {
		return {
			"利用屏幕内的场景信息追踪光线，计算间接光照和反射。",
			{
				"模拟光线从周围物体反射回来的间接光照",
				"根据表面粗糙度选择反射光线的采样方向",
				"利用分层深度图（Hi-Z）加快光线追踪",
				"用动态环境贴图补充屏幕外的光照和反射",
				"支持时空方差引导滤波（SVGF）降噪"
			}
		};
	}
	return {
		"Screen Space Ray Tracing provides high-quality global illumination with information in screen space.",
		{
			"Realistic indirect lighting",
			"Importance sampling for advanced reflections based on roughness",
			"Efficient ray marching with Hi-Z buffer",
			"Uses dynamic cubemaps as fallback for missing information",
			"Spatiotemporal Variance-Guided Filtering (SVGF) denoiser"
		}
	};
}

void ScreenSpaceRayTracing::DrawSettings()
{
	const bool zh = I18n::GetSingleton()->GetCurrentLocale() == "zh_CN";
	if (ImGui::Checkbox(zh ? "启用 SSRT（Jiaye 5.28）" : "Enable SSRT (Jiaye 5.28)", &settings.Enabled)) {
		reset = true;
		failed = false;
		recompileFlag = true;
	}
	if (failed)
		ImGui::TextUnformatted(zh ? "SSRT 暂时不可用，请查看 CommunityShaders.log 日志。" : "SSRT unavailable. See CommunityShaders.log.");
	const auto previous = settings;
	ImGui::Checkbox(zh ? "启用镜面反射" : "Enable Specular", &settings.EnableSpecular);
	ImGui::SameLine();
	ImGui::Checkbox(zh ? "启用漫反射" : "Enable Diffuse", &settings.EnableDiffuse);
	ImGui::SliderInt(zh ? "最大追踪步数" : "Max Steps", (int*)&settings.MaxSteps, 1, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderInt(zh ? "最大深度层级（Mip）" : "Max Mip Level", (int*)&settings.MaxMips, 1, maxMips, "%d", ImGuiSliderFlags_AlwaysClamp);
	recompileFlag |= ImGui::SliderInt(zh ? "漫反射采样数（SPP）" : "Diffuse SPP", (int*)&settings.DiffuseSPP, 1, 16, "%d", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "每个像素的漫反射采样次数。采样越多，噪点越少，显卡开销越大。" : "Samples per pixel for diffuse component. Higher values reduce noise but impact performance.");
	ImGui::SliderFloat(zh ? "镜面反射强度" : "Specular Multiplier", &settings.SpecularMult, 0.0f, 5.0f, "%.2f");
	ImGui::SliderFloat(zh ? "漫反射强度" : "Diffuse Multiplier", &settings.DiffuseMult, 0.01f, 5.0f, "%.2f");
	ImGui::SliderFloat(zh ? "遮蔽强度" : "Occlusion Strength", &settings.OcclusionStrength, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat(zh ? "环境光强度" : "Ambient Multiplier", &settings.AmbientMult, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "将游戏原有的环境光混入漫反射。用动态环境贴图补光时，建议将此项设为 0。" : "Mix diffuse with vanilla ambient color. Not suggested if using dynamic cubemaps as fallback.");

	ImGui::Separator();

	ImGui::SliderFloat(zh ? "物体厚度" : "Thickness", &settings.Thickness, 0.0f, 50.0f, "%.2f");
	ImGui::SliderFloat(zh ? "法线偏移" : "Normal Bias", &settings.NormalBias, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "沿表面法线移动光线的起点。若光线误碰附近的物体，可适当调高。" : "To avoid false hits from nearby geometry, increase this value to push the ray origin along the normal.");
	ImGui::SliderFloat(zh ? "反射采样偏向（BRDF）" : "BRDF Bias", &settings.BRDFBias, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "仅影响镜面反射。调高后噪点更少，反射也会更接近光滑的镜面。" : "Specular only. Higher BRDF bias reduces noise but makes reflections more glossy.");
	ImGui::Checkbox(zh ? "漫反射未命中时使用动态环境贴图" : "Use Dynamic Cubemaps as Fallback for Diffuse", &settings.UseDynamicCubemapsAsFallback);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "光线在屏幕内未命中物体时，用动态环境贴图补充漫反射光照。" : "When ray marching misses, use dynamic cubemaps for reflections.");
	ImGui::Checkbox(zh ? "镜面反射未命中时使用动态环境贴图" : "Use Dynamic Cubemaps as Fallback for Specular", &settings.UseDynamicCubemapsAsFallbackSpecular);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "光线在屏幕内未命中物体时，用动态环境贴图补全镜面反射。建议开启。" : "When ray marching misses, use dynamic cubemaps for reflections. Recommended for specular.");
	ImGui::SliderFloat(zh ? "环境贴图亮度匹配" : "Cubemap Normalization", &settings.CubemapNormalization, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "使环境贴图的亮度与环境光亮度相匹配。" : "Matches cubemap luminance with ambient color.");

	ImGui::Separator();

	ImGui::Checkbox(zh ? "启用时空降噪（SVGF）" : "Enable Spatiotemporal Variance-Guided Filtering", &settings.EnableSVGF);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextUnformatted(zh ? "根据相邻像素和前几帧的亮度变化来减少噪点。画面可能略微变糊，运动时可能出现拖影。" : "SVGF denoiser. This may introduce some blurriness and temporal artifacts but significantly reduces noise.");
	if (settings.EnableSVGF) {
		ImGui::SliderInt(zh ? "最大累积帧数" : "Max Accumulated Frames", (int*)&settings.MaxAccumulatedFrames, 1, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderInt(zh ? "小波滤波次数" : "À Trous Iterations", (int*)&settings.AtrousIterations, 1, 5, "%d", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextUnformatted(zh ? "增加滤波次数可以让画面更平滑，但可能模糊细节，也会增加显卡开销。" : "Number of À Trous wavelet filter iterations. More iterations yield smoother results but may blur details and have a higher computational cost.");
		ImGui::SliderFloat(zh ? "颜色差异系数" : "Color Phi", &settings.ColorPhi, 0.01f, 32.0f, "%.2f");
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextUnformatted(zh ? "控制滤波时对颜色差异的敏感度。数值越低，保留的细节越多，也可能留下更多噪点。" : "Controls sensitivity to color differences in the À Trous filter. Lower values preserve more detail but may retain noise.");
		ImGui::SliderFloat(zh ? "法线差异系数" : "Normal Phi", &settings.NormalPhi, 1.0f, 1024.0f, "%.2f");
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextUnformatted(zh ? "控制滤波时对表面法线差异的敏感度。数值越高，保留的细节越多，也可能留下更多噪点。" : "Controls sensitivity to normal differences in the À Trous filter. Higher values preserve more detail but may retain noise.");
	}
	if (settings.EnableSVGF != previous.EnableSVGF || settings.EnableDiffuse != previous.EnableDiffuse || settings.EnableSpecular != previous.EnableSpecular)
		reset = true;
	if (!Ready())
		return;
	ImGui::SeparatorText(zh ? "调试" : "Debug");

	if (ImGui::TreeNode(zh ? "缓冲区预览" : "Buffer Viewer")) {
		static float debugRescale = .3f;
		ImGui::SliderFloat(zh ? "预览缩放" : "View Resize", &debugRescale, 0.f, 1.f);

		BUFFER_VIEWER_NODE_TITLE(texDepth, zh ? "场景深度" : "texDepth", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texColor, zh ? "场景颜色" : "texColor", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texSSRColor, zh ? "镜面反射" : "texSSRColor", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texSSRTDiffuseColor, zh ? "漫反射" : "texSSRTDiffuseColor", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texHistory, zh ? "镜面反射历史" : "texHistory", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texHistoryDiffuse, zh ? "漫反射历史" : "texHistoryDiffuse", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texHitPDF, zh ? "光线命中与概率密度" : "texHitPDF", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texTemporal, zh ? "时域累积" : "texTemporal", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texMoments, zh ? "亮度统计" : "texMoments", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texHistoryMoments, zh ? "镜面反射历史亮度统计" : "texHistoryMoments", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texHistoryMomentsDiffuse, zh ? "漫反射历史亮度统计" : "texHistoryMomentsDiffuse", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texVariance, zh ? "亮度方差" : "texVariance", debugRescale)
		BUFFER_VIEWER_NODE_TITLE(texOutput, zh ? "最终输出" : "texOutput", debugRescale)

		ImGui::TreePop();
	}

}

void ScreenSpaceRayTracing::RestoreDefaultSettings()
{
	settings = {};
	recompileFlag = reset = true;
	failed = false;
}

void ScreenSpaceRayTracing::LoadSettings(json& o_json)
{
	settings = o_json;
	settings.DiffuseSPP = std::clamp(settings.DiffuseSPP, 1u, 16u);
	settings.MaxSteps = std::clamp(settings.MaxSteps, 1u, 256u);
	settings.MaxMips = std::clamp(settings.MaxMips, 1u, maxMips);
	settings.MaxAccumulatedFrames = std::clamp(settings.MaxAccumulatedFrames, 1u, 64u);
	settings.AtrousIterations = std::clamp(settings.AtrousIterations, 1u, 5u);
	settings.NormalBias = std::clamp(settings.NormalBias, 0.0f, 1.0f);
	settings.BRDFBias = std::clamp(settings.BRDFBias, 0.0f, 1.0f);
	settings.AmbientMult = std::clamp(settings.AmbientMult, 0.0f, 1.0f);
	settings.Thickness = std::clamp(settings.Thickness, 0.0f, 50.0f);
	settings.OcclusionStrength = std::clamp(settings.OcclusionStrength, 0.0f, 1.0f);
	settings.CubemapNormalization = std::clamp(settings.CubemapNormalization, 0.0f, 1.0f);
	settings.SpecularMult = std::clamp(settings.SpecularMult, 0.0f, 5.0f);
	settings.DiffuseMult = std::clamp(settings.DiffuseMult, 0.01f, 5.0f);
	settings.ColorPhi = std::clamp(settings.ColorPhi, 0.01f, 32.0f);
	settings.NormalPhi = std::clamp(settings.NormalPhi, 1.0f, 1024.0f);
	failed = false;
	recompileFlag = reset = true;
}

void ScreenSpaceRayTracing::SaveSettings(json& o_json)
{
	o_json = settings;
}

void ScreenSpaceRayTracing::SetupResources()
{
	texDepth.reset();
	failed = false;
	reset = recompileFlag = true;
}

void ScreenSpaceRayTracing::Allocate()
{
	noiseSRV = nullptr;
	linearSampler = nullptr;
	for (auto& v : depthSRVs) v = nullptr;
	for (auto& v : depthUAVs) v = nullptr;
	auto renderer = globals::game::renderer;
	auto device = globals::d3d::device;

	logger::debug("Creating buffers...");
	{
		ssrtCB = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<SSRTCB>(), "SSRT::ssrtCB");
		denoiserCB = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<DenoiserCB>(), "SSRT::denoiserCB");
	}

	logger::debug("Creating textures...");
	{
		auto mainTex = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
		D3D11_TEXTURE2D_DESC texDesc = {};
		REX::W32::AsReal(mainTex.texture)->GetDesc(&texDesc);
		texDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		texDesc.MipLevels = 1;
		texDesc.MiscFlags = 0;
		texDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {
			.Format = texDesc.Format,
			.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
			.Texture2D = {
				.MostDetailedMip = 0,
				.MipLevels = texDesc.MipLevels }
		};
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {
			.Format = texDesc.Format,
			.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
			.Texture2D = { .MipSlice = 0 }
		};

		texColor = eastl::make_unique<Texture2D>(texDesc, "SSRT::texColor");
		texColor->CreateSRV(srvDesc);
		texColor->CreateUAV(uavDesc);
		texSSRColor = eastl::make_unique<Texture2D>(texDesc, "SSRT::texSSRColor");
		texSSRColor->CreateSRV(srvDesc);
		texSSRColor->CreateUAV(uavDesc);
		texSSRTDiffuseColor = eastl::make_unique<Texture2D>(texDesc, "SSRT::texSSRTDiffuseColor");
		texSSRTDiffuseColor->CreateSRV(srvDesc);
		texSSRTDiffuseColor->CreateUAV(uavDesc);
		texHitPDF = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHitPDF");
		texHitPDF->CreateSRV(srvDesc);
		texHitPDF->CreateUAV(uavDesc);
		texHistory = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHistory");
		texHistory->CreateSRV(srvDesc);
		texHistory->CreateUAV(uavDesc);
		texHistoryDiffuse = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHistoryDiffuse");
		texHistoryDiffuse->CreateSRV(srvDesc);
		texHistoryDiffuse->CreateUAV(uavDesc);
		texTemporal = eastl::make_unique<Texture2D>(texDesc, "SSRT::texTemporal");
		texTemporal->CreateSRV(srvDesc);
		texTemporal->CreateUAV(uavDesc);
		texVariance = eastl::make_unique<Texture2D>(texDesc, "SSRT::texVariance");
		texVariance->CreateSRV(srvDesc);
		texVariance->CreateUAV(uavDesc);
		texOutput = eastl::make_unique<Texture2D>(texDesc, "SSRT::texOutput");
		texOutput->CreateSRV(srvDesc);
		texOutput->CreateUAV(uavDesc);

		texDesc.Format = srvDesc.Format = uavDesc.Format = DXGI_FORMAT_R11G11B10_FLOAT;

		texMoments = eastl::make_unique<Texture2D>(texDesc, "SSRT::texMoments");
		texMoments->CreateSRV(srvDesc);
		texMoments->CreateUAV(uavDesc);
		texHistoryMoments = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHistoryMoments");
		texHistoryMoments->CreateSRV(srvDesc);
		texHistoryMoments->CreateUAV(uavDesc);
		texHistoryMomentsDiffuse = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHistoryMomentsDiffuse");
		texHistoryMomentsDiffuse->CreateSRV(srvDesc);
		texHistoryMomentsDiffuse->CreateUAV(uavDesc);

		texDesc.Format = srvDesc.Format = uavDesc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
		texHistoryNormals = eastl::make_unique<Texture2D>(texDesc, "SSRT::texHistoryNormals");
		texHistoryNormals->CreateSRV(srvDesc);
		texHistoryNormals->CreateUAV(uavDesc);

		texDesc.Format = srvDesc.Format = uavDesc.Format = DXGI_FORMAT_R32_FLOAT;

		depthLevels = Util::MipChainLength(texDesc.Width, texDesc.Height, maxMips);
		texDesc.MipLevels = depthLevels;
		srvDesc.Texture2D.MipLevels = texDesc.MipLevels;
		texDepth = eastl::make_unique<Texture2D>(texDesc, "SSRT::texDepth");
		texDepth->CreateSRV(srvDesc);
		texDepth->CreateUAV(uavDesc);

		for (uint i = 0; i < depthLevels; i++) {
			D3D11_SHADER_RESOURCE_VIEW_DESC mipSrvDesc = {
				.Format = texDesc.Format,
				.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MostDetailedMip = i, .MipLevels = 1 }
			};
			DX::ThrowIfFailed(device->CreateShaderResourceView(texDepth->resource.get(), &mipSrvDesc, depthSRVs[i].put()));
			Util::SetResourceName(depthSRVs[i].get(), "SSRT::Depth SRV mip%u", i);

			D3D11_UNORDERED_ACCESS_VIEW_DESC mipUavDesc = {
				.Format = texDesc.Format,
				.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MipSlice = i }
			};
			DX::ThrowIfFailed(device->CreateUnorderedAccessView(texDepth->resource.get(), &mipUavDesc, depthUAVs[i].put()));
			Util::SetResourceName(depthUAVs[i].get(), "SSRT::Depth UAV mip%u", i);
		}
	}
	logger::debug("Creating samplers...");
	{
		D3D11_SAMPLER_DESC samplerDesc = {
			.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
			.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
			.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
			.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
			.MaxAnisotropy = 1,
			.MinLOD = 0,
			.MaxLOD = D3D11_FLOAT32_MAX
		};
		DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, linearSampler.put()));
	}

	logger::debug("Loading noise texture...");
	{
		DX::ThrowIfFailed(DirectX::CreateDDSTextureFromFile(device, globals::d3d::context, L"Data\\Shaders\\ScreenSpaceRayTracing\\noise.dds",
			nullptr, noiseSRV.put()));
	}
	Util::SetResourceName(noiseSRV.get(), "SSRT::Noise SRV");
	Util::SetResourceName(linearSampler.get(), "SSRT::LinearSampler");
}

void ScreenSpaceRayTracing::ClearShaderCache()
{
	recompileFlag = reset = true;
	failed = false;
}

void ScreenSpaceRayTracing::CompileComputeShaders()
{
	struct ShaderCompileInfo
	{
		winrt::com_ptr<ID3D11ComputeShader>* programPtr;
		std::string_view filename;
		std::vector<std::pair<const char*, const char*>> defines;
	};

	std::vector<std::pair<const char*, const char*>> defines;

	if (globals::features::dynamicCubemaps.loaded)
		defines.push_back({ "DYNAMIC_CUBEMAPS", nullptr });

	defines.push_back({ "SSGI", "1" });
	if (withProbes)
		defines.push_back({ "SKYLIGHTING", "1" });
	const std::string DiffuseSPPStr = std::to_string(settings.DiffuseSPP);

	defines.push_back({ "DIFFUSE_SPP", DiffuseSPPStr.c_str() });

	auto definesSpecular = defines;
	definesSpecular.push_back({ "SSRT_SPECULAR", nullptr });

	std::vector<ShaderCompileInfo>
		shaderInfos = {
			{ &raymarchDiffuseCS, "ssrt_raymarch.hlsl", defines },
			{ &raymarchSpecularCS, "ssrt_raymarch.hlsl", definesSpecular },
			{ &prepareColorCS, "ssrt_prepare_color.hlsl", {} },
			{ &preprocessDepthCS, "ssrt_preprocess_depth.hlsl", {} },
			{ &depthDownsampleCS, "ssrt_depth_downsample.hlsl", {} },
			{ &diffuseCompositeCS, "ssrt_diffuse_composite.hlsl", {} },
			{ &temporalCS, "ssrt_temporal.hlsl", {} },
			{ &varianceCS, "ssrt_variance.hlsl", {} },
			{ &spatialCS, "ssrt_spatial.hlsl", {} },
			{ &spatialSpecularCS, "ssrt_spatial.hlsl", definesSpecular },
		};
	for (auto& info : shaderInfos) {
		auto path = std::filesystem::path("Data\\Shaders\\ScreenSpaceRayTracing") / info.filename;
		auto* cs = reinterpret_cast<ID3D11ComputeShader*>(Util::CompileShader(path.c_str(), info.defines, "cs_5_0"));
		if (!cs)
			throw std::runtime_error("SSRT shader unavailable: " + path.string());
		info.programPtr->attach(cs);
	}
}

bool ScreenSpaceRayTracing::Ready() const
{
	return loaded && settings.Enabled && (settings.EnableSpecular || settings.EnableDiffuse) &&
	       !failed && !recompileFlag && texDepth && noiseSRV && raymarchDiffuseCS && raymarchSpecularCS;
}

ScreenSpaceRayTracing::SharedData ScreenSpaceRayTracing::GetCommonBufferData(bool inWorld)
{
	if (!inWorld || !Ready())
		return { 0, 0, 0, 1 };
	return { uint(settings.EnableSpecular), settings.SpecularMult, settings.EnableDiffuse ? settings.DiffuseMult : 0.0f, settings.AmbientMult };
}

void ScreenSpaceRayTracing::BuildDepth()
{
	SSRTProfile profile("SSRT::Depth");
	auto context = globals::d3d::context;
	auto state = globals::state;
	auto* source = Util::GetCurrentSceneDepthSRV(false);
	if (!source)
		return;
	auto graphics = globals::game::graphicsState;
	auto size = Util::ConvertToDynamic(float2{ float(graphics->screenWidth), float(graphics->screenHeight) });
	auto width = static_cast<uint>(size.x);
	auto height = static_cast<uint>(size.y);
	if (!width || !height)
		return;
	if (reset || width != lastWidth || height != lastHeight || lastFrame + 1 != state->frameCount || state->ShouldResetHistory()) {
		const float zero[4]{};
		for (auto* tex : {texHistory.get(), texHistoryMoments.get(), texHistoryDiffuse.get(), texHistoryMomentsDiffuse.get(), texHistoryNormals.get()})
			context->ClearUnorderedAccessViewFloat(tex->uav.get(), zero);
		reset = false;
		lastWidth = width;
		lastHeight = height;
	}
	lastFrame = state->frameCount;
	ID3D11ShaderResourceView* none = nullptr;
	ID3D11UnorderedAccessView* clear = nullptr;
	for (uint i = 0; i < depthLevels && i <= settings.MaxMips; ++i) {
		auto srv = i ? depthSRVs[i - 1].get() : source;
		auto uav = depthUAVs[i].get();
		auto slot = i ? 0u : 4u;
		context->CSSetShaderResources(slot, 1, &srv);
		context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
		context->CSSetShader(i ? depthDownsampleCS.get() : preprocessDepthCS.get(), nullptr, 0);
		context->Dispatch((std::max(1u, width >> i) + 7) / 8, (std::max(1u, height >> i) + 7) / 8, 1);
		context->CSSetShaderResources(slot, 1, &none);
		context->CSSetUnorderedAccessViews(0, 1, &clear, nullptr);
	}
}

void ScreenSpaceRayTracing::Draw(bool specular, ID3D11ShaderResourceView* ao, ID3D11ShaderResourceView* probes)
{
	if (!loaded || !settings.Enabled || failed || (!settings.EnableSpecular && !settings.EnableDiffuse))
		return;
	auto state = globals::state;
	if (!specular && withProbes != (probes != nullptr)) {
		withProbes = probes != nullptr;
		recompileFlag = true;
	}
	if (!specular && recompileFlag) {
		try {
			if (!texDepth)
				Allocate();
			CompileComputeShaders();
			recompileFlag = false;
			reset = true;
			reportDispatch = true;
			logger::info("[SSRT 5.28] Ready. Diffuse {} specular {} SPP {} SVGF {}", settings.EnableDiffuse, settings.EnableSpecular, settings.DiffuseSPP, settings.EnableSVGF);
		} catch (...) {
			texDepth.reset();
			failed = true;
			logger::error("[SSRT 5.28] Setup failed. Check shader errors and noise.dds. Toggle SSRT to retry.");
		}
		return;
	}
	if (!Ready())
		return;
	auto context = globals::d3d::context;
	if (!specular)
		BuildDepth();
	if (lastFrame != state->frameCount || !(specular ? settings.EnableSpecular : settings.EnableDiffuse))
		return;
	SSRTProfile profile("SSRT::Trace");
	auto& rts = globals::game::renderer->GetRuntimeData().renderTargets;
	auto& main = rts[RE::RENDER_TARGETS::kMAIN];
	auto& normal = rts[NORMALROUGHNESS];
	auto* depth = Util::GetCurrentSceneDepthSRV(false);
	auto* mv = REX::W32::AsReal(rts[RE::RENDER_TARGETS::kMOTION_VECTOR].SRV);
	auto* n = REX::W32::AsReal(normal.SRV);
	auto* albedo = REX::W32::AsReal(rts[ALBEDO].SRV);
	auto& dc = globals::features::dynamicCubemaps;
	const bool env = dc.loaded && dc.envTexture && dc.envReflectionsTexture;
	auto* player = globals::game::player;
	auto* cell = player ? player->GetParentCell() : nullptr;
	const bool inside = !cell || cell->IsInteriorCell();
	auto* history = specular ? texHistory.get() : texHistoryDiffuse.get();
	auto* target = specular ? texSSRColor.get() : texSSRTDiffuseColor.get();
	const auto groups = Util::GetScreenDispatchCount(true);
	auto sampler = linearSampler.get();
	context->CSSetSamplers(0, 1, &sampler);
	ID3D11Buffer* shared[] = { state->sharedDataCB->CB(), state->featureDataCB->CB() };
	context->CSSetConstantBuffers(5, 2, shared);
	const bool fallback = specular ? settings.UseDynamicCubemapsAsFallbackSpecular : settings.UseDynamicCubemapsAsFallback;
	SSRTCB cb{settings.MaxSteps, std::min(depthLevels - 1, settings.MaxMips), uint(fallback && env),
		settings.Thickness, settings.NormalBias, settings.BRDFBias, settings.OcclusionStrength, settings.CubemapNormalization};
	ssrtCB->Update(cb);
	auto buffer = ssrtCB->CB();
	context->CSSetConstantBuffers(1, 1, &buffer);
	auto pass = [&](ID3D11ComputeShader* shader, std::array<ID3D11ShaderResourceView*, 13> inputs, std::array<ID3D11UnorderedAccessView*, 2> outputs) {
		context->CSSetShaderResources(0, 13, inputs.data());
		context->CSSetUnorderedAccessViews(0, 2, outputs.data(), nullptr);
		context->CSSetShader(shader, nullptr, 0);
		context->Dispatch(groups.x, groups.y, 1);
		inputs.fill(nullptr);
		outputs.fill(nullptr);
		context->CSSetShaderResources(0, 13, inputs.data());
		context->CSSetUnorderedAccessViews(0, 2, outputs.data(), nullptr);
	};
	pass(prepareColorCS.get(), {REX::W32::AsReal(main.SRV), specular ? REX::W32::AsReal(rts[SPECULAR].SRV) : nullptr, n}, {texColor->uav.get()});
	pass(specular ? raymarchSpecularCS.get() : raymarchDiffuseCS.get(),
		{history->srv.get(), mv, n, texColor->srv.get(), depth, texDepth->srv.get(), noiseSRV.get(),
			env ? dc.envTexture->srv.get() : nullptr, env ? (inside ? dc.envTexture->srv.get() : dc.envReflectionsTexture->srv.get()) : nullptr,
			ao, probes, nullptr, albedo}, {target->uav.get(), texHitPDF->uav.get()});
	if (settings.EnableSVGF)
		Denoise(specular, depth, mv, n);
	context->CopyResource(history->resource.get(), target->resource.get());
	if (specular || !settings.EnableSpecular)
		context->CopyResource(texHistoryNormals->resource.get(), REX::W32::AsReal(normal.texture));
	if (specular)
		context->CopyResource(texOutput->resource.get(), target->resource.get());
	else
		pass(diffuseCompositeCS.get(), {target->srv.get(), albedo}, {REX::W32::AsReal(main.UAV)});
	if (reportDispatch && (specular || !settings.EnableSpecular)) {
		logger::info("[SSRT 5.28] Dispatch {}x{} diffuse {} specular {} SVGF {} probes {}", lastWidth, lastHeight, settings.EnableDiffuse, settings.EnableSpecular, settings.EnableSVGF, withProbes);
		reportDispatch = false;
	}
	context->CSSetShader(nullptr, nullptr, 0);
}

void ScreenSpaceRayTracing::Denoise(bool specular, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* normal)
{
	SSRTProfile profile("SSRT::SVGF");
	auto* history = specular ? texHistory.get() : texHistoryDiffuse.get();
	auto* moments = specular ? texHistoryMoments.get() : texHistoryMomentsDiffuse.get();
	auto* target = specular ? texSSRColor.get() : texSSRTDiffuseColor.get();
	auto context = globals::d3d::context;
	auto dispatchCount = Util::GetScreenDispatchCount(true);

	std::array<ID3D11ShaderResourceView*, 12> srvs = { nullptr };
	std::array<ID3D11UnorderedAccessView*, 2> uavs = { nullptr };

	auto resetViews = [&]() {
		srvs.fill(nullptr);
		uavs.fill(nullptr);

		context->CSSetShaderResources(0, (uint)srvs.size(), srvs.data());
		context->CSSetUnorderedAccessViews(0, (uint)uavs.size(), uavs.data(), nullptr);
	};

	DenoiserCB denoiserCBData;
	{
		denoiserCBData.invMaxAccumulatedFrames = 1.0f / (settings.MaxAccumulatedFrames + 1.0f);
		denoiserCBData.atrousIterations = settings.AtrousIterations;
		denoiserCBData.colorPhi = settings.ColorPhi;
		denoiserCBData.normalPhi = settings.NormalPhi;
	}
	denoiserCB->Update(denoiserCBData);
	auto denoiserBuffer = denoiserCB->CB();
	context->CSSetConstantBuffers(2, 1, &denoiserBuffer);

	// temporal filter
	uavs.at(0) = texTemporal->uav.get();
	uavs.at(1) = texMoments->uav.get();
	srvs.at(0) = history->srv.get();
	srvs.at(1) = motion;
	srvs.at(2) = normal;
	srvs.at(3) = target->srv.get();
	srvs.at(4) = depth;
	srvs.at(5) = moments->srv.get();
	srvs.at(6) = texHistoryNormals->srv.get();

	context->CSSetShaderResources(0, 7, srvs.data());
	context->CSSetUnorderedAccessViews(0, 2, uavs.data(), nullptr);
	context->CSSetShader(temporalCS.get(), nullptr, 0);

	context->Dispatch((uint)dispatchCount.x, (uint)dispatchCount.y, 1);
	resetViews();

	context->CopyResource(moments->resource.get(), texMoments->resource.get());

	// variance filter
	uavs.at(0) = texVariance->uav.get();
	srvs.at(0) = history->srv.get();
	srvs.at(1) = texMoments->srv.get();
	srvs.at(2) = normal;
	srvs.at(3) = texTemporal->srv.get();
	srvs.at(4) = depth;

	context->CSSetShaderResources(0, 5, srvs.data());
	context->CSSetUnorderedAccessViews(0, 1, uavs.data(), nullptr);
	context->CSSetShader(varianceCS.get(), nullptr, 0);

	context->Dispatch((uint)dispatchCount.x, (uint)dispatchCount.y, 1);
	resetViews();

	// spatial filter
	for (int i = 0; i < (int)settings.AtrousIterations; ++i) {
		denoiserCBData.atrousIterations = i;
		denoiserCB->Update(denoiserCBData);
		denoiserBuffer = denoiserCB->CB();
		context->CSSetConstantBuffers(2, 1, &denoiserBuffer);
		uavs.at(0) = (i % 2 == 0) ? target->uav.get() : texVariance->uav.get();
		srvs.at(0) = history->srv.get();
		srvs.at(1) = motion;
		srvs.at(2) = normal;
		srvs.at(3) = (i % 2 == 0) ? texVariance->srv.get() : target->srv.get();
		srvs.at(4) = depth;

		context->CSSetShaderResources(0, 5, srvs.data());
		context->CSSetUnorderedAccessViews(0, 1, uavs.data(), nullptr);
		context->CSSetShader(specular ? spatialSpecularCS.get() : spatialCS.get(), nullptr, 0);

		context->Dispatch((uint)dispatchCount.x, (uint)dispatchCount.y, 1);

		resetViews();
	}

	if (settings.AtrousIterations % 2 == 0) {
		context->CopyResource(target->resource.get(), texVariance->resource.get());
	}
}
