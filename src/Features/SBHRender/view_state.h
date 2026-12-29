#pragma once
#include "graphics.h"

namespace hair
{
	// Reuse the view's coverage equation for each permitted set of RGB channels.
	// Alpha and the separate velocity target keep their own write masks.
	struct ColourWrites
	{
		ComPtr<ID3D11BlendState> states[8];
		void select(GPU& view, UINT8 channels)
		{
			if (!states[7])
				states[7] = view.alphaBlend;
			auto& selected = states[channels];
			if (!selected) {
				D3D11_BLEND_DESC desc{};
				states[7]->GetDesc(&desc);
				desc.RenderTarget[0].RenderTargetWriteMask = channels;
				dx(view.dev->CreateBlendState(&desc, &selected), "Hair colour channels");
			}
			view.alphaBlend = selected;
		}
	};

	// Finished hair uses premultiplied colour. Debug lines carry straight alpha.
	// Both paths can start independently and leave the host alpha channel intact.
	inline void initView(GPU& view, const GPU& source, D3D11_BLEND sourceBlend)
	{
		view.dev = source.dev;
		view.ctx = source.ctx;
		D3D11_RASTERIZER_DESC rs{};
		rs.FillMode = D3D11_FILL_SOLID;
		rs.CullMode = D3D11_CULL_NONE;
		rs.MultisampleEnable = TRUE;
		rs.DepthClipEnable = TRUE;
		rs.ScissorEnable = FALSE;
		dx(view.dev->CreateRasterizerState(&rs, &view.twoSide), "Hair rasterizer");
		D3D11_BLEND_DESC blend{};
		auto& t = blend.RenderTarget[0];
		t.BlendEnable = TRUE;
		t.SrcBlend = sourceBlend;
		t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		t.BlendOp = D3D11_BLEND_OP_ADD;
		t.SrcBlendAlpha = D3D11_BLEND_ZERO;
		t.DestBlendAlpha = D3D11_BLEND_ONE;
		t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		if (sourceBlend == D3D11_BLEND_ONE) {
			// Slot 2 belongs to our private single-sample visibility index.
			blend.IndependentBlendEnable = TRUE;
			blend.RenderTarget[1].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN;
			blend.RenderTarget[2].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
		}
		dx(view.dev->CreateBlendState(&blend, &view.alphaBlend), "Coverage mix");
	}
}
