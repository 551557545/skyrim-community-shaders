#pragma once
#include "character_binding.h"
#include "strand_frame.h"

namespace hair
{
	struct StrandPass
	{
		Buffer placement, history, textureSize;
		ComPtr<ID3D11BlendState> shadingWrites;

		void init(GPU& gpu)
		{
			placement = gpu.cb(4);
			history = gpu.cb(5);
			textureSize = gpu.cb(1);
			auto* dev = gpu.dev.Get();
			D3D11_BLEND_DESC outputs{};
			outputs.IndependentBlendEnable = TRUE;
			for (unsigned i = 0; i < std::size(outputs.RenderTarget); ++i)
				outputs.RenderTarget[i].RenderTargetWriteMask = i == 1 ? 0 : D3D11_COLOR_WRITE_ENABLE_ALL;
			dx(dev->CreateBlendState(&outputs, &shadingWrites), "Protect measured strand motion");
		}
		// Both the final material and a light-transport view can use the same
		// geometry, atlas and history. The destination owns its MRT layout.
		template <class Outputs>
		void run(GPU& gpu, const StrandFrame& frame, const StrandHistory& priorFrame, const HairMaterial& material,
			bool track, SurfaceSet& tile, ID3D11DepthStencilState* closer, const Outputs& outputs, bool depthOnly = false)
		{
			const bool valid = track && priorFrame.matches(frame);
			F4 old[5]{};
			memcpy(old, valid ? priorFrame.transform() : frame.basis, sizeof(frame.basis));
			old[4] = { valid ? 1.f : 0.f, material.fog ? 1.f : 0.f, 0, 0 };
			auto* ctx = gpu.ctx.Get();
			ctx->UpdateSubresource(placement.Get(), 0, nullptr, frame.basis, 0, 0);
			ctx->UpdateSubresource(history.Get(), 0, nullptr, old, 0, 0);
			material.bindGeometry(ctx);
			ctx->VSSetConstantBuffers(0, 1, textureSize.GetAddressOf());
			ctx->VSSetConstantBuffers(4, 1, placement.GetAddressOf());
			ctx->GSSetConstantBuffers(4, 1, placement.GetAddressOf());
			ctx->VSSetConstantBuffers(10, 1, history.GetAddressOf());
			ctx->GSSetConstantBuffers(10, 1, history.GetAddressOf());
			ctx->IASetInputLayout(nullptr);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
			ctx->VSSetShader(gpu.shaders->strand.Get(), nullptr, 0);
			ctx->GSSetShader(gpu.shaders->geometry.Get(), nullptr, 0);
			ctx->RSSetState(gpu.twoSide.Get());
			ctx->RSSetViewports(1, &material.viewport);
			ctx->OMSetBlendState(nullptr, nullptr, ~0u);
			auto submit = [&](bool colour) {
				for (u32 i = 0; i < frame.layerCount; ++i) {
					const auto& layer = frame.layers[i];
					const F4 texel{ layer.texelSize[0], layer.texelSize[1], 0, 0 };
					ctx->UpdateSubresource(textureSize.Get(), 0, nullptr, &texel, 0, 0);
					ID3D11ShaderResourceView* inputs[]{ layer.vertices, layer.blocks, layer.positions,
						valid ? priorFrame.previous(i) : layer.positions };
					ctx->VSSetShaderResources(0, 4, inputs);
					if (colour) {
						ID3D11ShaderResourceView* maps[]{ layer.diffuse, layer.normal };
						ctx->PSSetShaderResources(0, 2, maps);
					}
					ctx->IASetIndexBuffer(layer.indices, DXGI_FORMAT_R32_UINT, 0);
					ctx->DrawIndexedInstanced(layer.indexCount, layer.instanceCount, 0, 0, 0);
				}
			};
			// Resolve visibility before evaluating the actual game material.
			// A covered sample gets one surface, including overlapping layers.
			ctx->OMSetRenderTargets(track ? 1 : 0, track ? tile.motion.rtv.GetAddressOf() : nullptr, tile.depth.dsv.Get());
			ctx->OMSetDepthStencilState(closer, 0);
			ctx->PSSetConstantBuffers(10, 1, history.GetAddressOf());
			ctx->PSSetShader(track ? gpu.shaders->velocity.Get() : nullptr, nullptr, 0);
			submit(false);
			if (depthOnly) {
				HairMaterial::unbind(ctx);
				return;
			}
			material.bindShading(ctx);
			ctx->OMSetBlendState(shadingWrites.Get(), nullptr, ~0u);
			outputs.bind(ctx, tile);
			ctx->OMSetDepthStencilState(gpu.readDepth.Get(), 0);
			submit(true);
			HairMaterial::unbind(ctx);
		}
	};
}
