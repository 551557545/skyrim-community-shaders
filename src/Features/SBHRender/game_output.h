#pragma once
#include "target.h"
#include <atomic>

namespace hair
{
	inline bool skipHairPass(unsigned id, const char* why) noexcept
	{
		static std::atomic<unsigned> printed{};
		if (!(printed.fetch_or(1u << id) & (1u << id)))
			note("HairTint pass skipped: %s.", why);
		return false;
	}

	// One captured main-scene draw. The views are local to the current material
	// callback. No actor, solver or previous-frame state belongs to this object.
	struct GameOutput
	{
		struct Plan
		{
			Window area;
			int samples;    // requested private samples; SurfaceSet checks support
			bool temporal;  // resolve the front surface's depth and velocity together
		};
		unsigned countRT = 0, mask = 0;
		D3D11_RENDER_TARGET_BLEND_DESC channels[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		FLOAT blendFactor[4]{};
		UINT sampleMask = ~0u;
		bool deferred = false, motionBound = false;
		GameOutput() = default;
		GameOutput(const GameOutput&) = delete;
		GameOutput& operator=(const GameOutput&) = delete;

		bool capture(const sbh::Graphics& g) noexcept
		{
			if (!g.context || !g.device || !g.color || !g.depth || g.context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
				return skipHairPass(0, "no immediate context or scene");
			ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			g.context->OMGetRenderTargets(UINT(std::size(views)), views, depthView.ReleaseAndGetAddressOf());
			countRT = mask = 0;
			for (unsigned i = 0; i < std::size(views); ++i) {
				targets[i].Attach(views[i]);
				if (views[i]) {
					countRT = i + 1;
					mask |= 1u << i;
				}
			}
			if (!same(targets[0].Get(), g.color) || !same(depthView.Get(), g.depth))
				return skipHairPass(1, "non-main colour or depth view");
			// A forward shader can write slot 7 with 3..6 empty. Slot 6 is
			// the material-mask attachment of a contiguous deferred G-buffer.
			deferred = targets[6] != nullptr;
			motionBound = same(targets[1].Get(), g.motion);
			if (deferred) {
				if (!motionBound)
					return skipHairPass(6, "unexpected deferred motion view");
				for (unsigned i = 2; i <= 6; ++i)
					if (!targets[i])
						return skipHairPass(2, "incomplete G-buffer");
			}
			// Normal, reflection and mask alpha channels contain material data.
			// Keep the channel permissions even when blending is shared.
			ComPtr<ID3D11BlendState> blend;
			g.context->OMGetBlendState(&blend, blendFactor, &sampleMask);
			D3D11_BLEND_DESC policy{};
			if (blend)
				blend->GetDesc(&policy);
			else
				policy.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			for (unsigned i = 0; i < countRT; ++i)
				channels[i] = policy.RenderTarget[policy.IndependentBlendEnable ? i : 0];
			// A depth-only or fully masked callback must not consume the real
			// colour submission. The main scene is single-sampled (bit zero).
			if (!colourMask() || !(sampleMask & 1u))
				return skipHairPass(7, "no writable scene colour");
			return true;
		}
		UINT8 colourMask() const noexcept
		{
			return channels[0].RenderTargetWriteMask &
			       (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE);
		}
		unsigned attachments() const noexcept { return mask & ~3u; }
		ID3D11RenderTargetView* target(unsigned i) const noexcept { return targets[i].Get(); }
		Plan plan(const sbh::Graphics& g, int requested, bool prefilled = false) const
		{
			const auto colour = description(g.color), depth = description(g.depth);
			check(colour.Width == depth.Width && colour.Height == depth.Height &&
					  colour.SampleDesc.Count == 1 && depth.SampleDesc.Count == 1,
				"Incompatible main scene views");
			// Forward materials can bind a temporary mask in slot 1. Resolve
			// only to the named main velocity buffer, never to that mask.
			// A matching prepass already wrote Z. Its material draw only
			// tests equality, so a read-only DSV can still carry motion.
			bool temporal = writableMotion(g, colour, prefilled && motionBound);
			if (temporal && !motionBound) {
				for (unsigned i = 0; i < countRT; ++i)
					if (i != 1 && same(targets[i].Get(), g.motion))
						temporal = false;
			}
			return { { int(colour.Width), int(colour.Height) }, requested, temporal };
		}
		void bind(ID3D11DeviceContext* ctx, const SurfaceSet& tile) const noexcept
		{
			// Slot 1 accepts the game's signature but has its write mask disabled.
			// Only the geometry pass may modify our measured velocity.
			ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{
				tile.rgba.rtv.Get(), tile.motion.rtv.Get()
			};
			// An undeclared output must remain distinguishable from a deliberate
			// write of zero. The resolve rejects nonfinite material values.
			constexpr float unused = std::numeric_limits<float>::infinity();
			constexpr float empty[]{ unused, unused, unused, unused };
			for (unsigned i = 2; i < countRT; ++i)
				if (targets[i]) {
					views[i] = tile.extra[i].rtv.Get();
					ctx->ClearRenderTargetView(views[i], empty);
				}
			ctx->OMSetRenderTargets(max(countRT, 2u), views, tile.depth.dsv.Get());
		}

	private:
		RTV targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		DSV depthView;
		static bool same(ID3D11View* a, ID3D11View* b) noexcept
		{
			if (!a || !b)
				return false;
			if (a == b)
				return true;
			ComPtr<ID3D11Resource> x, y;
			a->GetResource(&x);
			b->GetResource(&y);
			return x && x.Get() == y.Get();
		}
		bool writableMotion(const sbh::Graphics& g, const D3D11_TEXTURE2D_DESC& scene, bool depthReady) const
		{
			if (!g.motion)
				return false;
			if (!depthReady) {
				D3D11_DEPTH_STENCIL_VIEW_DESC z{};
				g.depth->GetDesc(&z);
				if (z.Flags & D3D11_DSV_READ_ONLY_DEPTH)
					return false;
				depthView->GetDesc(&z);
				if (z.Flags & D3D11_DSV_READ_ONLY_DEPTH)
					return false;
			}
			const auto m = description(g.motion);
			D3D11_RENDER_TARGET_VIEW_DESC v{};
			g.motion->GetDesc(&v);
			return m.Width == scene.Width && m.Height == scene.Height && m.SampleDesc.Count == 1 &&
			       (v.Format == DXGI_FORMAT_R16G16_FLOAT || v.Format == DXGI_FORMAT_R32G32_FLOAT ||
					   v.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || v.Format == DXGI_FORMAT_R16G16_SNORM);
		}
	};
}
