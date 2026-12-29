#pragma once

#include "resources.h"
#include <DirectXMath.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace hair
{
	using Microsoft::WRL::ComPtr;
	using std::max;
	using std::min;
	using std::vector;
	using u32 = std::uint32_t;
	using F4 = DirectX::XMFLOAT4;
	using Tex = ComPtr<ID3D11Texture2D>;
	using Buffer = ComPtr<ID3D11Buffer>;
	using SRV = ComPtr<ID3D11ShaderResourceView>;
	using RTV = ComPtr<ID3D11RenderTargetView>;
	using DSV = ComPtr<ID3D11DepthStencilView>;
	using PS = ComPtr<ID3D11PixelShader>;

	inline void check(bool ok, const char* reason)
	{
		if (!ok)
			throw std::runtime_error(reason);
	}

	inline void dx(HRESULT hr, const char* where)
	{
		if (FAILED(hr)) {
			char code[24];
			std::snprintf(code, sizeof code, " (0x%08X)", unsigned(hr));
			throw std::runtime_error(std::string(where) + code);
		}
	}

	struct Target
	{
		Tex tex;
		SRV srv;
		RTV rtv;
		DSV dsv;
	};

	// The game owns the device. Each render session records private drawing
	// commands on its deferred context without changing the active game pass.
	struct GPU
	{
		ComPtr<ID3D11Device> dev;
		ComPtr<ID3D11DeviceContext> ctx;
		std::shared_ptr<const sbh_cs::Resources> shaders;
		ComPtr<ID3D11RasterizerState> twoSide;
		ComPtr<ID3D11DepthStencilState> off, depth, readDepth, depthRev;
		ComPtr<ID3D11BlendState> alphaBlend;
		ComPtr<ID3D11SamplerState> clamp;
		static constexpr auto HDR = DXGI_FORMAT_R16G16B16A16_FLOAT;
		static constexpr auto Z = DXGI_FORMAT_R32_TYPELESS;
		static constexpr auto R = DXGI_FORMAT_R32_FLOAT;

		Buffer buffer(const void* data, u32 n, u32 bind, u32 stride = 0)
		{
			D3D11_BUFFER_DESC d{};
			d.ByteWidth = n;
			d.BindFlags = bind;
			d.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
			if (stride) {
				d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
				d.StructureByteStride = stride;
			}
			D3D11_SUBRESOURCE_DATA src{ data };
			Buffer b;
			dx(dev->CreateBuffer(&d, data ? &src : nullptr, &b), "Buffer");
			return b;
		}
		Buffer cb(int n) { return buffer(nullptr, n * 16, D3D11_BIND_CONSTANT_BUFFER); }
		Target target(int w, int h, DXGI_FORMAT fmt, int ms = 1)
		{
			Target out;
			D3D11_TEXTURE2D_DESC d{};
			d.Width = w;
			d.Height = h;
			d.ArraySize = d.MipLevels = 1;
			d.SampleDesc.Count = ms;
			d.Format = fmt;
			d.Usage = D3D11_USAGE_DEFAULT;
			d.BindFlags = (fmt == Z ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE;
			dx(dev->CreateTexture2D(&d, nullptr, &out.tex), "Render target");
			if (fmt == Z) {
				D3D11_DEPTH_STENCIL_VIEW_DESC z{};
				z.Format = DXGI_FORMAT_D32_FLOAT;
				z.ViewDimension = ms > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
				dx(dev->CreateDepthStencilView(out.tex.Get(), &z, &out.dsv), "DSV");
				D3D11_SHADER_RESOURCE_VIEW_DESC s{};
				s.Format = R;
				s.ViewDimension = ms > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
				s.Texture2D.MipLevels = ms > 1 ? 0 : 1;
				dx(dev->CreateShaderResourceView(out.tex.Get(), &s, &out.srv), "Depth SRV");
			} else {
				dx(dev->CreateRenderTargetView(out.tex.Get(), nullptr, &out.rtv), "RTV");
				dx(dev->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv), "RT SRV");
			}
			return out;
		}
		bool supports(int ms)
		{
			for (auto fmt : { HDR, DXGI_FORMAT_D32_FLOAT }) {
				u32 q = 0;
				if (FAILED(dev->CheckMultisampleQualityLevels(fmt, ms, &q)) || !q)
					return false;
			}
			return true;
		}
	};
}
