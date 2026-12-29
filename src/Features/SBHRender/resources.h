#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sbh_cs
{
    // Publish a complete set at once. A frame in flight can finish with its old
    // shaders while Community Shaders refreshes the files and its disk cache.
    struct Resources
    {
        template <class T>
        using Ptr = Microsoft::WRL::ComPtr<T>;
        using Pixel = Ptr<ID3D11PixelShader>;
        using Defines = std::vector<std::pair<const char*, const char*>>;

        struct Resolve
        {
            Pixel composite, colour, attachment, prepass;
        };

        ID3D11Device* device{};  // Non-owning identity of the shader device.
        Ptr<ID3D11VertexShader> strand, screen;
        Ptr<ID3D11GeometryShader> geometry;
        Pixel velocity, seed, opaque, surface;
        std::map<int, Resolve> samples;

        template <class Compiler>
        void load(Compiler compile, ID3D11Device* owner)
        {
            if (!owner)
                throw std::runtime_error("Missing strand rendering device");
            device = owner;

            const auto shader = [&]<class T>(Ptr<T>& out, const wchar_t* file, const char* target,
                                              const char* entry, const Defines& defines = {}) {
                out.Attach(static_cast<T*>(compile(file, defines, target, entry)));
                if (!out)
                    throw std::runtime_error(std::string("Could not compile ") + entry);
            };

            constexpr auto character = L"Data\\Shaders\\SBHRender\\character.hlsl";
            constexpr auto scene = L"Data\\Shaders\\SBHRender\\scene.hlsl";
            shader(strand, character, "vs_5_0", "StrandVS");
            shader(geometry, character, "gs_5_0", "StrandGS");
            shader(screen, L"Data\\Shaders\\SBHRender\\studio.hlsl", "vs_5_0", "ScreenVS");
            shader(velocity, L"Data\\Shaders\\SBHRender\\velocity.hlsl", "ps_5_0", "VelocityPS");
            shader(opaque, L"Data\\Shaders\\SBHRender\\scene_inputs.hlsl", "ps_5_0", "OpaqueScenePS");
            shader(seed, scene, "ps_5_0", "SeedPS", { { "DEPTH", "1" } });
            for (int count : { 1, 2, 4, 8 }) {
                const auto value = std::to_string(count);
                const Defines defines{ { "SAMPLES", value.c_str() } };
                auto& pass = samples[count];
                shader(pass.composite, scene, "ps_5_0", "CompositePS", defines);
                shader(pass.colour, scene, "ps_5_0", "ColourPS", defines);
                shader(pass.attachment, scene, "ps_5_0", "AttachmentPS", defines);
                shader(pass.prepass, scene, "ps_5_0", "PrepassPS", defines);
            }
        }
    };

    std::shared_ptr<const Resources> getResources(ID3D11Device* device);
}
