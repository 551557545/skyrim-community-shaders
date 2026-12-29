#pragma once
#include "world.h"
#include "draw.h"

namespace sbh_cs
{
	// CS runs its screen-space solver once per camera. It needs one geometry
	// record per raster pixel, independent of MSAA used for the final colour.
	// Keep those inputs private: skin scattering and water still see the exact
	// host depth, motion, radiance and material before the hair is composited.
	class StrandRenderer final : public hair::Renderer
	{
		hair::SurfaceSet indirect;
		hair::Buffer constants;
		struct Outputs
		{
			void bind(ID3D11DeviceContext* c, const hair::SurfaceSet& dst) const
			{
				ID3D11RenderTargetView* targets[]{ dst.rgba.rtv.Get(), dst.motion.rtv.Get(), dst.extra[2].rtv.Get() };
				c->OMSetRenderTargets(3, targets, dst.depth.dsv.Get());
			}
		};

		void allocate(int w, int h)
		{
			if (w == indirect.W && h == indirect.H)
				return;
			hair::SurfaceSet dst;
			dst.W = w;
			dst.H = h;
			dst.samples = 1;
			dst.depth = target(w, h, GPU::Z);
			dst.rgba = target(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT);
			dst.motion = target(w, h, DXGI_FORMAT_R16G16_FLOAT);
			dst.extra[2] = target(w, h, DXGI_FORMAT_R10G10B10A2_UNORM);
			indirect = std::move(dst);
		}

	public:
		// Called at the start of CS SSGI, after all opaque geometry has finished.
		// No active game mesh, main RTV, shader or draw-time material is required.
		void beginScene(const SceneInputs& scene, const SceneCamera& camera, hair::HairMaterial& material)
		{
			hair::check(camera.surface && camera.frame && camera.shared && camera.features, "Missing SSGI camera or surface bindings");
			hair::check(scene.depth, "Missing SSGI scene depth");
			const auto d = hair::description(scene.depth);
			ID3D11ShaderResourceView* sources[]{ scene.depth, scene.diffuse, scene.normal, scene.motion };
			for (auto* src : sources) {
				hair::check(src != nullptr, "Incomplete SSGI scene");
				const auto input = hair::description(src);
				hair::check(input.Width == d.Width && input.Height == d.Height && input.SampleDesc.Count == 1,
					"SSGI input size mismatch");
			}
			const float width = camera.width ? camera.width : float(d.Width);
			const float height = camera.height ? camera.height : float(d.Height);
			hair::check(width > 0 && height > 0 && width <= float(d.Width) && height <= float(d.Height), "Invalid SSGI viewport");
			material.pixel = camera.surface;
			material.cb[5] = camera.shared;
			camera.shared->AddRef();
			material.cb[6] = camera.features;
			camera.features->AddRef();
			material.cb[12] = camera.frame;
			camera.frame->AddRef();
			hair::check(material.hasCamera(), "Invalid SSGI camera");
			material.samplers[0] = clamp.Get();
			material.samplers[0]->AddRef();
			material.viewport = { 0, 0, width, height, 0, 1 };
			allocate(int(d.Width), int(d.Height));

			// Start with a complete opaque view. The hardware depth test will
			// reject hidden fragments, including strands behind helmets or walls.
			D3D11_VIEWPORT full{ 0, 0, float(d.Width), float(d.Height), 0, 1 };
			ctx->RSSetViewports(1, &full);
			ctx->RSSetState(twoSide.Get());
			Outputs{}.bind(ctx.Get(), indirect);
			ctx->OMSetBlendState(nullptr, nullptr, ~0u);
			ctx->OMSetDepthStencilState(always.Get(), 0);
			ctx->PSSetShaderResources(1, 3, sources + 1);
			screen(sources[0], shaders->opaque.Get());
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
		}
		void capture(const hair::StrandFrame& frame, const hair::StrandHistory& history,
			const sbh::Graphics& g, const hair::HairMaterial& material)
		{
			strandPass.run(*this, frame, history, material, true, indirect,
				g.reversedDepth ? depthRev.Get() : depth.Get(), Outputs{});
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
		}
		SceneInputs inputs() const
		{
			return { indirect.depth.srv.Get(), indirect.rgba.srv.Get(),
				indirect.extra[2].srv.Get(), indirect.motion.srv.Get() };
		}

		// These are per-draw bindings on a private command list. Do not alter
		// CS globals, the scalp, or a material owned by another character.
		Indirect bindLighting(hair::HairMaterial& m, const StrandLighting& light, bool receive)
		{
			if (!light.source || m.cb[4] != light.source || m.slice(4) ||
				hair::HairMaterial::bytes(light.source) < sizeof(light.constants))
				return Indirect::None;
			U32 data[16];
			memcpy(data, light.constants, sizeof(data));
			enum : U32
			{
				Strand = 1u << 17,
				AmbientOcclusion = 1u << 18,
				Bounce = 1u << 19,
				Specular = 1u << 20,
				Directional = 1u << 21
			};
			auto& flags = data[2];
			flags |= Strand;
			if (light.shadow && light.cascades && m.views[18] == light.shadow && m.views[98] == light.cascades)
				flags |= Directional;
			if (receive && light.ao) {
				ID3D11ShaderResourceView* maps[]{ light.ao, light.y, light.coCg, light.specular };
				flags |= AmbientOcclusion;
				if (light.y && light.coCg)
					flags |= Bounce;
				if (light.specular)
					flags |= Specular;
				for (unsigned i = 0; i < 4; i++) {
					auto*& slot = m.views[117 + i];
					if (maps[i])
						maps[i]->AddRef();
					if (slot)
						slot->Release();
					slot = maps[i];
				}
			}
			if (!constants)
				constants = cb(4);
			ctx->UpdateSubresource(constants.Get(), 0, nullptr, data, 0, 0);
			m.cb[4]->Release();
			m.cb[4] = constants.Get();
			m.cb[4]->AddRef();
			m.first[4] = m.length[4] = 0;
			if (!receive || !light.ao)
				return Indirect::None;
			return light.y && light.coCg ? Indirect::Bounce : Indirect::Occlusion;
		}
	};
}
