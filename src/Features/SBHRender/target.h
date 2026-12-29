#pragma once
#include "graphics.h"

namespace hair
{
	inline Tex texture(ID3D11View* v)
	{
		ComPtr<ID3D11Resource> r;
		v->GetResource(&r);
		Tex t;
		dx(r.As(&t), "Expected 2D view");
		return t;
	}
	inline D3D11_TEXTURE2D_DESC description(ID3D11View* v)
	{
		D3D11_TEXTURE2D_DESC d{};
		texture(v)->GetDesc(&d);
		return d;
	}
	inline ID3D11ShaderResourceView* compatibleDepth(const sbh::Graphics& g, SRV& alternate)
	{
		// Some load orders use a separate SRV for the main depth buffer. Only use
		// an SRV that actually views the same resource as the main scene DSV.
		const Tex actual = texture(g.depth);
		if (g.depthSRV && actual.Get() == texture(g.depthSRV).Get()) {
			D3D11_SHADER_RESOURCE_VIEW_DESC v{};
			g.depthSRV->GetDesc(&v);
			if (v.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
				return g.depthSRV;
		}
		D3D11_DEPTH_STENCIL_VIEW_DESC d{};
		g.depth->GetDesc(&d);
		D3D11_SHADER_RESOURCE_VIEW_DESC s{};
		s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		s.Texture2D.MipLevels = 1;
		switch (d.Format) {
		case DXGI_FORMAT_D24_UNORM_S8_UINT:
			s.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			break;
		case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
			s.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
			break;
		case DXGI_FORMAT_D32_FLOAT:
			s.Format = DXGI_FORMAT_R32_FLOAT;
			break;
		case DXGI_FORMAT_D16_UNORM:
			s.Format = DXGI_FORMAT_R16_UNORM;
			break;
		default:
			throw std::runtime_error("Unexpected main depth format");
		}
		dx(g.device->CreateShaderResourceView(actual.Get(), &s, &alternate), "Main depth cannot be read");
		return alternate.Get();
	}
	struct Window
	{
		int w = 0, h = 0;
	};
	struct SurfaceSet
	{
		Target rgba, depth, motion, hit;
		// Pair each host material attachment with coverage-tested private storage.
		// Even single-sample shaders can write normals for an invisible surface.
		Target extra[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
		unsigned extraMask = 0;
		int W = 0, H = 0, samples = 0, requested = 0;
		void ensure(GPU& gpu, const Window& roi, int request, unsigned mask = 0)
		{
			if (roi.w == W && roi.h == H && request == requested && samples > 0) {
				if (mask == extraMask)
					return;
				resizeAttachments(gpu, mask);
				return;
			}
			*this = {};
			W = roi.w;
			H = roi.h;
			requested = request;
			for (int n : { 8, 4, 2, 1 })
				if (n <= request && gpu.supports(n)) {
					UINT quality = 0;
					if (FAILED(gpu.dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16_FLOAT, n, &quality)) || !quality)
						continue;
					motion = gpu.target(W, H, DXGI_FORMAT_R16G16_FLOAT, n);
					rgba = gpu.target(W, H, GPU::HDR, n);
					depth = gpu.target(W, H, GPU::Z, n);
					hit = gpu.target(W, H, DXGI_FORMAT_R8_UINT);
					samples = n;
					resizeAttachments(gpu, mask);
					return;
				}
			throw std::runtime_error("Private hair targets unavailable");
		}

	private:
		void resizeAttachments(GPU& gpu, unsigned mask)
		{
			// Allocate missing attachments first. A failed allocation must not
			// leave a cached mask that claims partially-built targets are ready.
			for (unsigned i = 2; i < std::size(extra); ++i)
				if ((mask & (1u << i)) && !extra[i].rtv)
					extra[i] = gpu.target(W, H, GPU::HDR, samples);
			for (unsigned i = 2; i < std::size(extra); ++i)
				if (!(mask & (1u << i)))
					extra[i] = {};
			extraMask = mask;
		}
	};
}
