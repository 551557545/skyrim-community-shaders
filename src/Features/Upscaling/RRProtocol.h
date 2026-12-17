#pragma once
#include <windows.h>
#include <cstdint>

namespace RayReconstruction
{
	struct Config
	{
		UINT width{}, height{}, outWidth{}, outHeight{}, quality{};
		bool inverted{};
		bool operator==(const Config&) const = default;
	};

	enum Slot : UINT { Color, Depth, Motion, Albedo, Specular, Normal, Distance, Output, Count };
}
