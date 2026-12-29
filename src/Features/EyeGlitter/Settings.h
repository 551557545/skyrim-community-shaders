#pragma once

#include <cstddef>
#include <cstdint>

// SharedData::FeatureData uses Enabled = 0 / 1. The per-draw tail in b4 uses
// 0 for inheritance, 1 for a local reflection, and 2 for a muted reflection.
struct alignas(16) EyeGlitterValues
{
	std::uint32_t Enabled = 1;
	float Brightness = 1.0f;
	float Sharpness = 180.0f;
	float Scatter = 1.32f;
	float Width = 1.0f;
	float Density = 1.0f;
	float Twinkle = 0.0f;
	float Speed = 1.0f;
	float Red = 1.0f;
	float Green = 1.0f;
	float Blue = 1.0f;
	float Tint = 0.0f;

	bool operator==(const EyeGlitterValues&) const = default;
};
static_assert(sizeof(EyeGlitterValues) == 48 && offsetof(EyeGlitterValues, Width) == 16 &&
              offsetof(EyeGlitterValues, Red) == 32);
