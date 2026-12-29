#pragma once

#include <DirectXTex.h>
#include <array>
#include <cstdint>
#include <cstring>

namespace EyePaint
{
	// The prefix contains the largest DDS header and exactly three BC7 blocks.
	// This probe runs in the menu only. It neither reads back the GPU nor decodes
	// a full 4K texture. Keep its thresholds in sync with MSEyeMode.
	using Prefix = std::array<uint8_t, 148 + 3 * 16>;
	enum class Marker { None, Packed, Mask };

	inline Marker Probe(Prefix& bytes, uint64_t length)
	{
		DirectX::TexMetadata meta{};
		if (length < bytes.size() ||
			FAILED(DirectX::GetMetadataFromDDSMemory(bytes.data(), bytes.size(), DirectX::DDS_FLAGS_NONE, meta)) ||
			meta.width != 4096 || meta.height != 4096 || meta.arraySize != 1 ||
			meta.dimension != DirectX::TEX_DIMENSION_TEXTURE2D)
			return Marker::None;
		const size_t offset = std::memcmp(bytes.data() + 84, "DX10", 4) == 0 ? 148u : 128u;
		size_t pitch = 0, size = 0;
		if (FAILED(DirectX::ComputePitch(meta.format, 4096, 4096, pitch, size)) || length < offset + size)
			return Marker::None;

		auto* pixels = bytes.data() + offset;
		DirectX::ScratchImage rgba;
		bool swap = false;
		switch (meta.format) {
		case DXGI_FORMAT_BC1_UNORM:
		case DXGI_FORMAT_BC1_UNORM_SRGB:
		case DXGI_FORMAT_BC2_UNORM:
		case DXGI_FORMAT_BC2_UNORM_SRGB:
		case DXGI_FORMAT_BC3_UNORM:
		case DXGI_FORMAT_BC3_UNORM_SRGB:
		case DXGI_FORMAT_BC7_UNORM:
		case DXGI_FORMAT_BC7_UNORM_SRGB: {
			if (FAILED(DirectX::ComputePitch(meta.format, 12, 4, pitch, size)) || size > bytes.size() - offset)
				return Marker::None;
			const DirectX::Image strip{ 12, 4, meta.format, pitch, size, pixels };
			if (FAILED(DirectX::Decompress(strip, DXGI_FORMAT_R8G8B8A8_UNORM, rgba)) || !rgba.GetPixels())
				return Marker::None;
			pixels = rgba.GetPixels();
			break;
		}
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			swap = true;
			break;
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			break;
		default:
			return Marker::None;
		}
		const auto match = [&](size_t x, bool r, bool g, bool b) {
			const auto* pixel = pixels + 4 * x;
			const auto fits = [](uint8_t c, bool on) { return on ? c >= 248 : c <= 7; };
			return fits(pixel[swap ? 2 : 0], r) && fits(pixel[1], g) && fits(pixel[swap ? 0 : 2], b);
		};
		if (!match(0, true, false, true) || !match(4, false, true, true))
			return Marker::None;
		if (match(8, true, true, false))
			return Marker::Mask;
		if (match(8, false, false, true) && pixels[3] <= 7 && pixels[19] <= 7 && pixels[35] <= 7)
			return Marker::Packed;
		return Marker::None;  // Ignore legacy diagnostic markers.
	}
}
