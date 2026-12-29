#pragma once
#include "graphics.h"
#include "bridge.h"

namespace hair
{
	using StrandFrame = sbh_cs::Draw;

	// Core alternates two complete position buffers per actor. Retain only the
	// last accepted view. All other frame pointers expire at Source::end.
	class StrandHistory
	{
		struct Previous
		{
			Buffer topology;
			SRV positions;
		};
		vector<Previous> layers;
		float basis[16]{};
		u32 reset{}, frozen{};

	public:
		void invalidate() noexcept { layers.clear(); }
		bool matches(const StrandFrame& frame) const
		{
			if (layers.size() != frame.layerCount || frame.reset != reset || frame.frozen != frozen)
				return false;
			for (u32 i = 0; i < frame.layerCount; ++i)
				if (layers[i].topology.Get() != frame.layers[i].indices)
					return false;
			return true;
		}
		const float* transform() const { return basis; }
		ID3D11ShaderResourceView* previous(u32 i) const { return layers[i].positions.Get(); }
		void save(const StrandFrame& frame)
		{
			layers.resize(frame.layerCount);
			for (u32 i = 0; i < frame.layerCount; ++i) {
				layers[i].topology = frame.layers[i].indices;
				layers[i].positions = frame.layers[i].positions;
			}
			memcpy(basis, frame.basis, sizeof(basis));
			reset = frame.reset;
			frozen = frame.frozen;
		}
	};
}
