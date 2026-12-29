#pragma once
#include "strand_pass.h"
#include "view_state.h"

namespace hair
{
	// The colour renderer accepts a prepared frame and read-only motion history.
	// All state borrowed from the host stays inside one material callback.
	struct Renderer : GPU
	{
		int W = 0, H = 0, S = 0;
		SurfaceSet tile;
		Window area;
		Buffer passCB;
		ComPtr<ID3D11DepthStencilState> always, visible, visibleRev;
		bool reported = false;

	protected:
		StrandPass strandPass;

	private:
		ColourWrites colourWrites;
		// Resolve one attachment at a time, with that slot's original blend
		// equation. Cache descriptors, never the game's resource handles.
		using BlendKey = std::array<UINT, 8>;
		std::map<BlendKey, ComPtr<ID3D11BlendState>> materialBlend;
		ID3D11BlendState* attachmentWrites(const D3D11_RENDER_TARGET_BLEND_DESC& channel)
		{
			if (!channel.BlendEnable && channel.RenderTargetWriteMask == D3D11_COLOR_WRITE_ENABLE_ALL)
				return nullptr;
			BlendKey key{ UINT(channel.BlendEnable), UINT(channel.SrcBlend), UINT(channel.DestBlend), UINT(channel.BlendOp),
				UINT(channel.SrcBlendAlpha), UINT(channel.DestBlendAlpha), UINT(channel.BlendOpAlpha),
				channel.RenderTargetWriteMask };
			auto& state = materialBlend[key];
			if (!state) {
				D3D11_BLEND_DESC desc{};
				desc.RenderTarget[0] = channel;
				dx(dev->CreateBlendState(&desc, &state), "Hair material blend");
			}
			return state.Get();
		}

	public:
		void init(const GPU& source)
		{
			initView(*this, source, D3D11_BLEND_ONE);
			D3D11_DEPTH_STENCIL_DESC ds{};
			ds.DepthEnable = TRUE;
			ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			dx(dev->CreateDepthStencilState(&ds, &depth), "Hair depth");
			ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
			dx(dev->CreateDepthStencilState(&ds, &depthRev), "Reversed hair depth");
			ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			dx(dev->CreateDepthStencilState(&ds, &visibleRev), "Reversed visible hair");
			ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			dx(dev->CreateDepthStencilState(&ds, &visible), "Visible hair");
			ds.DepthFunc = D3D11_COMPARISON_EQUAL;
			dx(dev->CreateDepthStencilState(&ds, &readDepth), "Visible strand samples");
			ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
			dx(dev->CreateDepthStencilState(&ds, &always), "Depth initialise");
			ds.DepthEnable = FALSE;
			ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			dx(dev->CreateDepthStencilState(&ds, &off), "Depth off");
			D3D11_SAMPLER_DESC sm{};
			sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sm.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sm.MaxLOD = D3D11_FLOAT32_MAX;
			sm.MaxAnisotropy = 1;
			sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			dx(dev->CreateSamplerState(&sm, &clamp), "Clamp");
			passCB = cb(1);
			strandPass.init(*this);
		}
		void screen(ID3D11ShaderResourceView* image, ID3D11PixelShader* ps)
		{
			ctx->IASetInputLayout(nullptr);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			ctx->VSSetShader(shaders->screen.Get(), nullptr, 0);
			ctx->HSSetShader(nullptr, nullptr, 0);
			ctx->DSSetShader(nullptr, nullptr, 0);
			ctx->GSSetShader(nullptr, nullptr, 0);
			ctx->PSSetConstantBuffers(0, 1, passCB.GetAddressOf());
			ctx->PSSetShaderResources(0, 1, &image);
			ctx->PSSetShader(ps, nullptr, 0);
			ctx->Draw(3, 0);
			ID3D11ShaderResourceView* empty = nullptr;
			ctx->PSSetShaderResources(0, 1, &empty);
		}
		void fullViewport()
		{
			D3D11_VIEWPORT vp{ 0, 0, float(W), float(H), 0, 1 };
			ctx->RSSetViewports(1, &vp);
			ctx->RSSetState(twoSide.Get());
		}
		void resolve(const GameOutput& output, const sbh::Graphics& g, bool temporal, bool prefilled, ID3D11DepthStencilState* closer)
		{
			fullViewport();
			// A camera prepass already chose the visible surface. Reuse that
			// exact depth, even if the host has made the DSV read-only since.
			if (output.attachments()) {
				constexpr float blank[]{ 0, 0, 0, 0 };
				ctx->ClearRenderTargetView(tile.hit.rtv.Get(), blank);
			}
			ID3D11RenderTargetView* targets[]{ output.target(0), temporal ? g.motion : nullptr, tile.hit.rtv.Get() };
			ctx->OMSetRenderTargets(3, targets, g.depth);
			auto* test = temporal ? closer : off.Get();
			if (!temporal && output.deferred)
				test = g.reversedDepth ? visibleRev.Get() : visible.Get();
			ctx->OMSetDepthStencilState(prefilled ? readDepth.Get() : test, 0);
			colourWrites.select(*this, output.colourMask());
			ctx->OMSetBlendState(alphaBlend.Get(), nullptr, output.sampleMask);
			ID3D11ShaderResourceView* data[]{ tile.motion.srv.Get(), tile.depth.srv.Get() };
			ctx->PSSetShaderResources(1, 2, data);
			const auto& pass = shaders->samples.at(S);
			screen(tile.rgba.srv.Get(), (temporal ? pass.composite : pass.colour).Get());
			// Only successful colour/depth tests recorded an index. Reuse it
			// for the G-buffer attachments without resolving MSAA again.
			if (output.attachments()) {
				ctx->OMSetRenderTargets(0, nullptr, nullptr);
				ctx->PSSetShaderResources(4, 1, tile.hit.srv.GetAddressOf());
				ctx->OMSetDepthStencilState(off.Get(), 0);
				for (unsigned i = 2; i < output.countRT; ++i) {
					auto* dst = output.target(i);
					const auto& permissions = output.channels[i];
					if (!dst || !permissions.RenderTargetWriteMask)
						continue;
					ctx->OMSetBlendState(attachmentWrites(permissions), output.blendFactor, output.sampleMask);
					ctx->OMSetRenderTargets(1, &dst, nullptr);
					ctx->PSSetShaderResources(3, 1, tile.extra[i].srv.GetAddressOf());
					screen(nullptr, pass.attachment.Get());
				}
			}
			ID3D11ShaderResourceView* empty[4]{};
			ctx->PSSetShaderResources(1, 4, empty);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
		}
		// Publish only the visible surface before the host builds its screen
		// shadows. Do not touch its colour, stencil, velocity or shadow map.
		void drawDepth(const StrandFrame& frame, const sbh::Graphics& g, int requestedSamples,
			const HairMaterial& material)
		{
			const auto desc = description(g.depth);
			check(desc.SampleDesc.Count == 1, "Unsupported camera depth");
			area = { int(desc.Width), int(desc.Height) };
			tile.ensure(*this, area, requestedSamples, tile.extraMask);
			W = tile.W;
			H = tile.H;
			S = tile.samples;
			auto* closer = g.reversedDepth ? depthRev.Get() : depth.Get();
			const F4 settings{ g.reversedDepth ? 1.f : 0.f, 0, 0, 0 };
			ctx->UpdateSubresource(passCB.Get(), 0, nullptr, &settings, 0, 0);
			ctx->ClearDepthStencilView(tile.depth.dsv.Get(), D3D11_CLEAR_DEPTH, g.reversedDepth ? 0.f : 1.f, 0);
			strandPass.run(*this, frame, {}, material, false, tile, closer, material.output, true);
			fullViewport();
			ctx->OMSetRenderTargets(0, nullptr, g.depth);
			ctx->OMSetDepthStencilState(closer, 0);
			ctx->PSSetShaderResources(2, 1, tile.depth.srv.GetAddressOf());
			screen(nullptr, shaders->samples.at(S).prepass.Get());
			ID3D11ShaderResourceView* empty = nullptr;
			ctx->PSSetShaderResources(2, 1, &empty);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
		}
		bool draw(const StrandFrame& frame, const StrandHistory& previous, const sbh::Graphics& g,
			int requestedSamples, const HairMaterial& material, bool prefilled = false)
		{
			const auto& output = material.output;
			const auto pass = output.plan(g, requestedSamples, prefilled);
			area = pass.area;
			tile.ensure(*this, area, pass.samples, output.attachments());
			W = tile.W;
			H = tile.H;
			S = tile.samples;
			auto* closer = g.reversedDepth ? depthRev.Get() : depth.Get();
			const F4 settings{ g.reversedDepth ? 1.f : 0.f, (output.deferred || prefilled) ? 1.f : 0.f, 0, 0 };
			ctx->UpdateSubresource(passCB.Get(), 0, nullptr, &settings, 0, 0);
			constexpr float clearMotion[4]{};
			if (prefilled || output.deferred) {
				// Measure only strand coverage. A scene depth copied into empty
				// taps would count as hair. Test the resolved surface against
				// the host DSV, with equality when the prepass already wrote it.
				ctx->ClearDepthStencilView(tile.depth.dsv.Get(), D3D11_CLEAR_DEPTH, g.reversedDepth ? 0.f : 1.f, 0);
				ctx->ClearRenderTargetView(tile.rgba.rtv.Get(), clearMotion);
			} else {
				SRV other;
				auto* sceneZ = compatibleDepth(g, other);
				ctx->OMSetRenderTargets(1, tile.rgba.rtv.GetAddressOf(), tile.depth.dsv.Get());
				fullViewport();
				ctx->OMSetDepthStencilState(always.Get(), 0);
				ctx->OMSetBlendState(nullptr, nullptr, ~0u);
				screen(sceneZ, shaders->seed.Get());
			}
			ctx->ClearRenderTargetView(tile.motion.rtv.Get(), clearMotion);
			strandPass.run(*this, frame, previous, material, pass.temporal, tile, closer, output);
			resolve(output, g, pass.temporal, prefilled, closer);
			if (!reported || lastRequest != requestedSamples || lastSamples != S || lastTemporal != pass.temporal || lastAttached != output.motionBound || lastMask != output.mask || lastReverse != g.reversedDepth) {
				note("Native HairTint PS | %s targets 0x%02X | %dx%d %dx | viewport %.0fx%.0f | depth=%s | tangent t73=%d | motion=%s | game b5=%u b12=%u | requested %dx.",
					output.deferred ? "deferred" : "forward", output.mask, W, H, S,
					material.viewport.Width, material.viewport.Height, g.reversedDepth ? "reversed" : "standard",
					material.views[73] != nullptr, pass.temporal ? (output.motionBound ? "geometry" : "geometry-separate") : "absent",
					HairMaterial::bytes(material.cb[5]), HairMaterial::bytes(material.cb[12]), requestedSamples);
				lastRequest = requestedSamples;
				lastSamples = S;
				reported = true;
				lastTemporal = pass.temporal;
				lastAttached = output.motionBound;
				lastMask = output.mask;
				lastReverse = g.reversedDepth;
			}
			return pass.temporal;
		}
		bool lastTemporal = false, lastAttached = false, lastReverse = false;
		int lastRequest = 0, lastSamples = 0;
		unsigned lastMask = 0;
	};
}
