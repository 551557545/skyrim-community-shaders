#pragma once
#include "game_output.h"
#include <d3d11_1.h>

namespace hair
{
	// Borrow the matched actor's current HairTint draw, while the game
	// owns the material. No reading light tables, settings, or guessed padding.
	// A deferred D3D context does not inherit the immediate context's state,
	// so explicitly bind the same PS and every resource it can reference.
	struct HairMaterial
	{
		PS pixel;
		Buffer fog;
		ID3D11Buffer* cb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
		ID3D11SamplerState* samplers[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT]{};
		ID3D11ShaderResourceView* views[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
		D3D11_VIEWPORT viewport{};
		GameOutput output;
		UINT first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
		UINT length[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
		UINT fogFirst = 0, fogLength = 0;
		bool ranges = false;
		HairMaterial() = default;
		HairMaterial(const HairMaterial&) = delete;
		HairMaterial& operator=(const HairMaterial&) = delete;
		~HairMaterial()
		{
			for (auto* b : cb)
				if (b)
					b->Release();
			for (auto* s : samplers)
				if (s)
					s->Release();
			for (auto* v : views)
				if (v)
					v->Release();
		}
		static UINT bytes(ID3D11Buffer* b) noexcept
		{
			if (!b)
				return 0;
			D3D11_BUFFER_DESC d{};
			b->GetDesc(&d);
			return d.ByteWidth;
		}
		bool acquireViewport(const sbh::Graphics& g) noexcept
		{
			UINT count = 1;
			g.context->RSGetViewports(&count, &viewport);
			if (!count || !(viewport.Width > 0 && viewport.Height > 0))
				return skipHairPass(4, "no viewport");
			if (g.reversedDepth) {
				const float start = viewport.MinDepth;
				viewport.MinDepth = 1.f - viewport.MaxDepth;
				viewport.MaxDepth = 1.f - start;
			}
			return true;
		}
		bool hasCamera() const noexcept
		{
			return bytes(cb[12]) / 16 >= 42 && first[12] <= bytes(cb[12]) / 16 - 42 && (!length[12] || length[12] >= 42);
		}
		// During the camera Z pass the game need not bind a pixel shader.
		// Only the camera and viewport belong to this submission.
		bool acquireDepth(const sbh::Graphics& g) noexcept
		{
			auto* ctx = g.context;
			if (!ctx || !g.device || !g.depth || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
				return false;
			DSV active;
			ctx->OMGetRenderTargets(0, nullptr, &active);
			if (!active)
				return false;
			if (active.Get() != g.depth) {
				ComPtr<ID3D11Resource> a, b;
				active->GetResource(&a);
				g.depth->GetResource(&b);
				if (!a || a.Get() != b.Get())
					return false;
			}
			D3D11_DEPTH_STENCIL_VIEW_DESC d{};
			active->GetDesc(&d);
			if (d.Flags & D3D11_DSV_READ_ONLY_DEPTH)
				return false;
			g.depth->GetDesc(&d);
			if (d.Flags & D3D11_DSV_READ_ONLY_DEPTH)
				return false;
			ComPtr<ID3D11DepthStencilState> state;
			ctx->OMGetDepthStencilState(&state, nullptr);
			if (state) {
				D3D11_DEPTH_STENCIL_DESC test{};
				state->GetDesc(&test);
				if (!test.DepthEnable || test.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL)
					return false;
			}
			if (!acquireViewport(g))
				return false;
			ComPtr<ID3D11DeviceContext1> ext;
			if (SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&ext)))) {
				ext->VSGetConstantBuffers1(12, 1, cb + 12, first + 12, length + 12);
				if (!cb[12])
					ext->PSGetConstantBuffers1(12, 1, cb + 12, first + 12, length + 12);
				ranges = slice(12);
			} else {
				ctx->VSGetConstantBuffers(12, 1, cb + 12);
				if (!cb[12])
					ctx->PSGetConstantBuffers(12, 1, cb + 12);
			}
			return hasCamera() || skipHairPass(8, "no main camera in depth pass");
		}
		bool acquire(const sbh::Graphics& g) noexcept
		{
			if (!output.capture(g))
				return false;
			auto* ctx = g.context;
			ctx->PSGetShader(&pixel, nullptr, nullptr);
			if (!pixel)
				return skipHairPass(3, "no active hair pixel shader");
			if (!acquireViewport(g))
				return false;
			// Preserve D3D11.1 subranges when a draw takes its material from a
			// ring buffer. Reading the same buffer from byte zero can select a
			// different draw's material even if its allocation size is correct.
			ComPtr<ID3D11DeviceContext1> ext;
			if (SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&ext)))) {
				ext->PSGetConstantBuffers1(0, UINT(std::size(cb)), cb, first, length);
				ext->VSGetConstantBuffers1(0, 1, &fog, &fogFirst, &fogLength);
				for (unsigned i = 0; i < std::size(cb); i++)
					ranges |= cb[i] && (first[i] != 0 || (length[i] && length[i] * 16 < bytes(cb[i])));
				ranges |= fog && (fogFirst != 0 || (fogLength && fogLength * 16 < bytes(fog.Get())));
			} else {
				ctx->PSGetConstantBuffers(0, UINT(std::size(cb)), cb);
				ctx->VSGetConstantBuffers(0, 1, &fog);
			}
			// Only geometry uses this standard non-VR camera block. The light
			// buffers, including b5, pass straight through regardless of size.
			if (!hasCamera())
				return skipHairPass(5, "no current and previous camera transforms");
			if (bytes(fog.Get()) < 4 * 16)
				fog.Reset();
			ctx->PSGetSamplers(0, UINT(std::size(samplers)), samplers);
			ctx->PSGetShaderResources(0, UINT(std::size(views)), views);
			return true;
		}
		// Only the camera, fog and strand history belong to the visibility pass.
		// The game may use b10 itself, so bind its full pixel state afterwards.
		void bindGeometry(ID3D11DeviceContext* ctx) const
		{
			ctx->VSSetConstantBuffers(12, 1, cb + 12);
			ctx->GSSetConstantBuffers(12, 1, cb + 12);
			ctx->PSSetConstantBuffers(12, 1, cb + 12);
			ctx->GSSetConstantBuffers(5, 1, fog.GetAddressOf());
			if (!ranges)
				return;
			auto ext = extended(ctx);
			ID3D11Buffer* none = nullptr;
			if (slice(12)) {
				ctx->VSSetConstantBuffers(12, 1, &none);
				ctx->GSSetConstantBuffers(12, 1, &none);
				ctx->PSSetConstantBuffers(12, 1, &none);
				ext->VSSetConstantBuffers1(12, 1, cb + 12, first + 12, length + 12);
				ext->GSSetConstantBuffers1(12, 1, cb + 12, first + 12, length + 12);
				ext->PSSetConstantBuffers1(12, 1, cb + 12, first + 12, length + 12);
			}
			if (fog && fogLength && (fogFirst || fogLength * 16 < bytes(fog.Get()))) {
				ctx->GSSetConstantBuffers(5, 1, &none);
				ext->GSSetConstantBuffers1(5, 1, fog.GetAddressOf(), &fogFirst, &fogLength);
			}
		}
		void bindShading(ID3D11DeviceContext* ctx) const
		{
			ctx->PSSetShader(pixel.Get(), nullptr, 0);
			ctx->PSSetConstantBuffers(0, UINT(std::size(cb)), cb);
			ctx->PSSetSamplers(0, UINT(std::size(samplers)), samplers);
			ctx->PSSetShaderResources(2, UINT(std::size(views)) - 2, views + 2);
			if (!ranges)
				return;
			auto ext = extended(ctx);
			ID3D11Buffer* none = nullptr;
			for (unsigned i = 0; i < std::size(cb); i++)
				if (slice(i)) {
					// Force a range change on command-list emulation too.
					ctx->PSSetConstantBuffers(i, 1, &none);
					ext->PSSetConstantBuffers1(i, 1, cb + i, first + i, length + i);
				}
		}
		bool slice(unsigned i) const noexcept
		{
			return cb[i] && length[i] && (first[i] || length[i] * 16 < bytes(cb[i]));
		}
		static ComPtr<ID3D11DeviceContext1> extended(ID3D11DeviceContext* ctx)
		{
			ComPtr<ID3D11DeviceContext1> ext;
			check(SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&ext))), "Cannot preserve HairTint buffer range");
			return ext;
		}
		static void unbind(ID3D11DeviceContext* ctx)
		{
			ID3D11ShaderResourceView* empty[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
			ctx->PSSetShaderResources(0, UINT(std::size(empty)), empty);
			ctx->VSSetShaderResources(0, 4, empty);
			ctx->PSSetShader(nullptr, nullptr, 0);
		}
	};
}
