#pragma once

#include "../Feature.h"
#include "SBHRender/resources.h"
#include <atomic>

struct ID3D11Device;
struct ID3D11PixelShader;
struct ID3D11ShaderResourceView;

struct SBHRender final : Feature
{
    std::string GetName() override { return "Strand-based Hair Render"; }
    std::string GetDisplayName() override;
    std::string GetShortName() override { return "SBHRender"; }

    std::string_view GetCategory() const override { return FeatureCategories::kCharacters; }
    std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;
    void DrawSettings() override;
    bool UsesMainSettings() const override { return false; }
    void DataLoaded() override;
    void SetupResources() override;
    void ClearShaderCache() override;
    static void CaptureSettings(const unsigned char* data, size_t size, size_t offset) noexcept;
    static void SetupCap(const void* geometry) noexcept;
    static void PrepareGI(ID3D11ShaderResourceView*& depth, ID3D11ShaderResourceView*& diffuse,
                          ID3D11ShaderResourceView*& normal, ID3D11ShaderResourceView*& motion) noexcept;

    // Borrow a single simulation frame for the main world. Nested views
    // cannot consume its actors or advance their motion history.
    class World final
    {
    public:
        World() noexcept;
        ~World() noexcept;
        World(const World&) = delete;
        World& operator=(const World&) = delete;
        static bool Active() noexcept;

    private:
        friend std::shared_ptr<const sbh_cs::Resources> sbh_cs::getResources(ID3D11Device*);
        static thread_local World* current_;
        World* parent_{};
        HMODULE module_{};
        std::shared_ptr<const sbh_cs::Resources> snapshot_;
    };

private:
    std::atomic<std::shared_ptr<const sbh_cs::Resources>> resources_;
    ID3D11Device* device_{};  // Borrowed identity, never dereferenced.
};
