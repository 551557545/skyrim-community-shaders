#pragma once
#include "gpu.h"

namespace sbh
{
	// All views are borrowed from the current CS draw or camera.
	struct Graphics
	{
		ID3D11Device* device{};
		ID3D11DeviceContext* context{};
		ID3D11RenderTargetView* color{};
		ID3D11DepthStencilView* depth{};
		ID3D11ShaderResourceView* depthSRV{};
		ID3D11RenderTargetView* motion{};
		bool reversedDepth{};
	};
	void log(const char* line) noexcept;
}

namespace hair
{
	template <typename... Args>
	void note(const char* format, Args... args) noexcept
	{
		char line[768]{};
		std::snprintf(line, sizeof line, format, args...);
		sbh::log(line);
	}
}
