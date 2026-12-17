#pragma once
#include "Buffer.h"

struct ScreenSpaceRayTracing : Feature
{
	virtual inline std::string GetName() override { return "Screen Space Ray Tracing"; }
	virtual inline std::string GetShortName() override { return "ScreenSpaceRayTracing"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kLighting; }
	std::string GetDisplayName() override;
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	virtual void RestoreDefaultSettings() override;
	virtual void DrawSettings() override;

	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	void CompileComputeShaders();

	struct Settings
	{
		bool Enabled = false;
		bool EnableSpecular = true;
		uint MaxSteps = 128;
		uint MaxMips = 6;
		float Thickness = 5.f;
		float NormalBias = 0.1f;
		float BRDFBias = 0.25f;
		bool UseDynamicCubemapsAsFallback = true;
		bool UseDynamicCubemapsAsFallbackSpecular = true;
		uint DiffuseSPP = 2;
		bool EnableDiffuse = true;
		float SpecularMult = 1.0f;
		float DiffuseMult = 1.0f;
		float AmbientMult = 0.0f;
		float OcclusionStrength = 1.0f;
		float CubemapNormalization = 0.0f;
		bool EnableSVGF = false;
		uint MaxAccumulatedFrames = 16;
		uint AtrousIterations = 3;
		float ColorPhi = 0.5f;
		float NormalPhi = 512.0f;

	} settings;

	struct alignas(16) SharedData
	{
		uint EnableSpecular;
		float SpecularMult;
		float DiffuseMult;
		float AmbientMult;
	};

	struct alignas(16) SSRTCB
	{
		uint MaxSteps;
		uint MaxMips;
		uint UseDynamicCubemapsAsFallback;
		float Thickness;
		float NormalBias;
		float BRDFBias;
		float OcclusionStrength;
		float CubemapNormalization;
	};

	struct alignas(16) DenoiserCB
	{
		float invMaxAccumulatedFrames;
		uint atrousIterations;
		float colorPhi;
		float normalPhi;
	};

	eastl::unique_ptr<ConstantBuffer> ssrtCB;
	eastl::unique_ptr<ConstantBuffer> denoiserCB;

	bool recompileFlag = false;

	bool Ready() const;
	void Allocate();
	void BuildDepth();
	void Draw(bool specular, ID3D11ShaderResourceView* ao, ID3D11ShaderResourceView* probes);
	void Denoise(bool specular, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* normal);
	SharedData GetCommonBufferData(bool inWorld);
	bool reset = true;
	bool failed = false;
    bool withProbes = false;
    bool reportDispatch = true;
	uint lastWidth = 0, lastHeight = 0, lastFrame = UINT32_MAX;
	uint depthLevels = 0;

	eastl::unique_ptr<Texture2D> texDepth = nullptr;
	eastl::unique_ptr<Texture2D> texColor = nullptr;
	eastl::unique_ptr<Texture2D> texSSRColor = nullptr;
	eastl::unique_ptr<Texture2D> texSSRTDiffuseColor = nullptr;
	eastl::unique_ptr<Texture2D> texHitPDF = nullptr;
	eastl::unique_ptr<Texture2D> texHistory = nullptr;
	eastl::unique_ptr<Texture2D> texHistoryDiffuse = nullptr;
	eastl::unique_ptr<Texture2D> texTemporal = nullptr;
	eastl::unique_ptr<Texture2D> texMoments = nullptr;
	eastl::unique_ptr<Texture2D> texHistoryMoments = nullptr;
	eastl::unique_ptr<Texture2D> texHistoryMomentsDiffuse = nullptr;
	eastl::unique_ptr<Texture2D> texHistoryNormals = nullptr;
	eastl::unique_ptr<Texture2D> texVariance = nullptr;
	eastl::unique_ptr<Texture2D> texOutput = nullptr;

	winrt::com_ptr<ID3D11ShaderResourceView> noiseSRV = nullptr;

	static const uint maxMips = 9;

	std::array<winrt::com_ptr<ID3D11ShaderResourceView>, maxMips> depthSRVs = { nullptr };
	std::array<winrt::com_ptr<ID3D11UnorderedAccessView>, maxMips> depthUAVs = { nullptr };

	winrt::com_ptr<ID3D11SamplerState> linearSampler = nullptr;

	winrt::com_ptr<ID3D11ComputeShader> preprocessDepthCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> raymarchSpecularCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> raymarchDiffuseCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> prepareColorCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> depthDownsampleCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> diffuseCompositeCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> temporalCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> varianceCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> spatialCS = nullptr;
	winrt::com_ptr<ID3D11ComputeShader> spatialSpecularCS = nullptr;

};
