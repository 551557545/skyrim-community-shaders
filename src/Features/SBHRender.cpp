#include "SBHRender.h"

#include "../Globals.h"
#include "../Deferred.h"
#include "../ShaderCache.h"
#include "../State.h"
#include "../Util.h"
#include "HairSpecular.h"
#include "ScreenSpaceGI.h"
#include "VolumetricShadows.h"
#include "CapLighting.h"
#include "SBHRender/world.h"

#include <bit>
#include <cmath>
#include <cstring>

namespace
{
    thread_local CapLighting capLighting;

    // Follow the camera projection even when the bound depth state still
    // describes vanilla Z. Either matrix convention can put the unit term first.
    bool ReversedDepth(const float (&p)[4][4]) noexcept
    {
        if (!(std::abs(p[3][3]) < 1e-5f && p[0][0] > 0 && p[1][1] > 0))
            return false;
        for (const float w : { p[2][3], p[3][2] }) {
            if (std::abs(std::abs(w) - 1.0f) < 1e-5f)
                return p[2][2] * w <= 0.0f;
        }
        return false;
    }

    bool HasGI()
    {
        auto& gi = globals::features::screenSpaceGI;
        return gi.loaded && gi.settings.Enabled && gi.ShadersOK() && !globals::state->IsFlatWorldMapOpen();
    }

    sbh_cs::StrandLighting StrandLight()
    {
        sbh_cs::StrandLighting light{};
        auto* state = globals::state;
        if (!state->permutationCB)
            return light;
        // The bridge mirrors only the 64-byte prefix of b4; features may append after it.
        static_assert(sizeof(State::PermutationCB) >= sizeof(light.constants));
        static_assert(offsetof(State::PermutationCB, ExtraShaderDescriptor) == 2 * sizeof(uint32_t));
        light.source = state->permutationCB->CB();
        if (state->customPixelShader)
            light.shader = reinterpret_cast<ID3D11PixelShader*>(state->customPixelShader->shader);
        std::memcpy(light.constants, &state->permutationDataPrevious, sizeof(light.constants));

        auto* scene = globals::deferred;
        auto& shadows = globals::features::volumetricShadows;
        if (shadows.loaded && shadows.shadowCopySRV && scene->directionalShadowLights && scene->GetDirectionalShadowMap()) {
            light.shadow = shadows.shadowCopySRV;
            light.cascades = scene->directionalShadowLights->srv.get();
        }
        if (HasGI()) {
            auto& gi = globals::features::screenSpaceGI;
            auto [ao, y, coCg, specular] = gi.GetOutputTextures();
            light.ao = ao;
            if (gi.settings.EnableGI) {
                light.y = y;
                light.coCg = coCg;
                if (gi.settings.EnableExperimentalSpecularGI)
                    light.specular = specular;
            }
        }
        return light;
    }

    sbh_cs::View CameraView()
    {
        sbh_cs::View view{};
        view.device = globals::d3d::device;
        view.context = globals::d3d::context;
        if (auto* shadow = globals::game::shadowState) {
            const auto camera = shadow->GetRuntimeData().cameraData.getEye();
            view.reversed = ReversedDepth(camera.projMat.m) ? 1u : 0u;
        }
        return view;
    }

    void PaintRegisteredHair(RE::BSGeometry* geometry)
    {
        if (globals::deferred->deferredPass || !sbh_cs::matchesCap(geometry))
            return;
        auto* renderer = globals::game::renderer;
        if (!renderer || !globals::d3d::context)
            return;
        auto& targets = renderer->GetRuntimeData().renderTargets;
        auto& depth = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
        auto view = CameraView();
        view.color = REX::W32::AsReal(targets[RE::RENDER_TARGETS::kMAIN].RTV);
        view.depth = REX::W32::AsReal(depth.views[0]);
        view.depthView = REX::W32::AsReal(depth.depthSRV);
        view.motion = REX::W32::AsReal(targets[RE::RENDER_TARGETS::kMOTION_VECTOR].RTV);
        if (!sbh_cs::paintCap(geometry, view, false, StrandLight()))
            return;
        using sbh_cs::Indirect;
        const auto result = sbh_cs::lightingChange(geometry);
        if (result != Indirect::Unchanged) {
            const char* status = result == Indirect::Bounce ? "CS HairTint + SSGI AO + indirect lighting" :
                                 result == Indirect::Occlusion ? "CS HairTint + SSGI AO" :
                                 result == Indirect::Unconfirmed ? "SSGI bound, active CS shader unconfirmed" :
                                 "no SSGI bound";
            logger::info("[SBHRender] Forward strand coverage for {} | {}", geometry->name.c_str(), status);
        }
    }

    struct RestoreHairGeometry
    {
        static void thunk(RE::BSShader* shader, RE::BSRenderPass* pass, std::uint32_t flags)
        {
            // Restore the user's full highlight settings before capturing
            // the HairTint material for the actual strands.
            capLighting.Restore();
            if (pass && pass->geometry && SBHRender::World::Active() && sbh_cs::hasBatch()) {
                try {
                    PaintRegisteredHair(pass->geometry);
                } catch (...) {
                    // A failed view query must never break the restore chain.
                }
            }
            func(shader, pass, flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };
}

std::string SBHRender::GetDisplayName()
{
    return T("feature.sbh_render.name", "基于发丝的毛发渲染器");
}

std::pair<std::string, std::vector<std::string>> SBHRender::GetFeatureSummary()
{
    return { T("feature.sbh_render.summary", "Renders strand-based hair using physical curves."), {} };
}

void SBHRender::DrawSettings()
{
    const auto dll = ::GetModuleHandleW(L"SBHCore.dll");
    const bool connected = dll && ::GetProcAddress(dll, "SBH_GetStrandSource");
    ImGui::TextUnformatted(connected ?
        T("feature.sbh_render.connected", "Core connected") :
        T("feature.sbh_render.disconnected", "Core interface not detected"));
}

void SBHRender::CaptureSettings(const unsigned char* data, size_t size, size_t offset) noexcept
{
    using Settings = HairSpecular::Settings;
    if (offset <= size && size - offset >= sizeof(Settings))
        capLighting.Snapshot(data, size, offset + offsetof(Settings, SpecularMult),
                             offset + offsetof(Settings, SpecularIndirectMult));
}

void SBHRender::SetupCap(const void* geometry) noexcept
{
    capLighting.Restore();
    if (!geometry || !World::Active() || !sbh_cs::matchesCap(geometry))
        return;
    const auto& specular = globals::features::hairSpecular;
    if (!specular.loaded || !specular.settings.Enabled)
        return;
    auto* state = globals::state;
    if (state && state->featureDataCB)
        capLighting.Bind(globals::d3d::context, state->featureDataCB->CB());
}

void SBHRender::PrepareGI(ID3D11ShaderResourceView*& depth, ID3D11ShaderResourceView*& diffuse,
                        ID3D11ShaderResourceView*& normal, ID3D11ShaderResourceView*& motion) noexcept
{
    if (!World::Active() || !sbh_cs::hasBatch())
        return;
    auto* state = globals::state;
    const auto resources = sbh_cs::getResources(globals::d3d::device);
    auto* surface = resources ? resources->surface.Get() : nullptr;
    if (!surface || !state->featureDataCB || !state->sharedDataCB)
        return;
    auto* screen = globals::game::graphicsState;
    const auto size = Util::ConvertToDynamic(float2{ float(screen->screenWidth), float(screen->screenHeight) });
    const sbh_cs::SceneCamera camera{
        surface, *globals::game::perFrame, state->sharedDataCB->CB(), state->featureDataCB->CB(),
        std::floor(size.x), std::floor(size.y),
        [](const char* reason) noexcept {
            static bool warned{};
            if (!warned) {
                logger::warn("[SBHRender] Could not prepare SSGI inputs: {}", reason);
                warned = true;
            }
        }
    };
    sbh_cs::SceneInputs scene{ depth, diffuse, normal, motion };
    if (!sbh_cs::prepareGI(scene, CameraView(), camera))
        return;
    depth = scene.depth;
    diffuse = scene.diffuse;
    normal = scene.normal;
    motion = scene.motion;
    static bool reported{};
    if (!reported) {
        logger::info("[SBHRender] SSGI scene includes current strand depth, diffuse, normal and motion");
        reported = true;
    }
}

void SBHRender::DataLoaded()
{
    // Install after the other CS features have chained their PostPostLoad hooks.
    stl::write_vfunc<0x7, RestoreHairGeometry>(RE::VTABLE_BSLightingShader[0]);
}

void SBHRender::SetupResources()
{
    // Target recreation can reuse the device. Preserve history in that case.
    auto* current = globals::d3d::device;
    if (device_ && device_ != current) {
        resources_.store(nullptr);
        capLighting.Reset();
        sbh_cs::shutdown();
    }
    device_ = current;
    if (!resources_.load())
        ClearShaderCache();
}

void SBHRender::ClearShaderCache()
{
    if (!device_ || device_ != globals::d3d::device)
        return;

    try {
        auto next = std::make_shared<sbh_cs::Resources>();
        next->load([](const wchar_t* file, const sbh_cs::Resources::Defines& defines,
                      const char* target, const char* entry) {
            return Util::CompileShader(file, defines, target, entry);
        }, device_);

        // SSGI is optional. Never make main-view hair depend on its shaders.
        if (globals::features::screenSpaceGI.loaded) {
            next->surface.Attach(static_cast<ID3D11PixelShader*>(
                Util::CompileShader(L"Data\\Shaders\\SBHRender\\StrandSurface.hlsl", {}, "ps_5_0")));
            if (!next->surface)
                logger::warn("[SBHRender] Strand surface compilation failed. SSGI inputs unavailable.");
        }
        resources_.store(std::move(next));
    } catch (const std::exception& error) {
        logger::error("[SBHRender] {}. {}", error.what(),
            resources_.load() ? "Keeping the previous resources." : "Strand rendering unavailable.");
    }
}

thread_local SBHRender::World* SBHRender::World::current_{};

std::shared_ptr<const sbh_cs::Resources> sbh_cs::getResources(ID3D11Device* device)
{
    const auto* world = SBHRender::World::current_;
    if (!world || !world->snapshot_ || world->snapshot_->device != device)
        return {};
    return world->snapshot_;
}

bool SBHRender::World::Active() noexcept
{
    const auto* state = globals::state;
    return current_ && !current_->parent_ && state && state->inWorld &&
        globals::deferred &&
        !(state->permutationData.ExtraShaderDescriptor &
          static_cast<uint32_t>(State::ExtraShaderDescriptors::IsReflections));
}

SBHRender::World::World() noexcept : parent_(current_)
{
    current_ = this;
    if (parent_)
        return;
    const sbh_cs::Source* source = nullptr;
    const auto& feature = globals::features::sbhRender;
    if (feature.loaded)
        snapshot_ = feature.resources_.load();
    if (snapshot_ && snapshot_->device == globals::d3d::device &&
        globals::shaderCache && globals::shaderCache->IsEnabled() &&
        ::GetModuleHandleExW(0, L"SBHCore.dll", &module_)) {
        const auto query = std::bit_cast<sbh_cs::SourceQuery>(::GetProcAddress(module_, "SBH_GetStrandSource"));
        if (query)
            source = query();
    }
    sbh_cs::enterWorld(source);
}

SBHRender::World::~World() noexcept
{
    if (!parent_) {
        capLighting.Restore();
        sbh_cs::leaveWorld();
        if (module_)
            ::FreeLibrary(module_);
    }
    current_ = parent_;
}
