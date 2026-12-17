#pragma once
#include <algorithm>
#include <atomic>
#include <winrt/base.h>
#include "RRProtocol.h"

namespace RRSession
{
	enum class Gate { Ready, Unavailable, Failed, Native };
	inline std::atomic_bool selected{};
	inline std::atomic_bool rebuild{};
	inline std::atomic_bool prepared{};
	inline std::atomic_bool waiting{};
	inline std::atomic_bool limited{};
	inline std::atomic<float> pathMs{}, modelMs{};
	constexpr auto settingKey = "enableRayReconstruction";

	/** @brief Keep the user's preference independent of session faults and temporary SR fallback. */
	inline void Save(auto& settings)
	{
		settings[settingKey] = selected.load();
	}

	/** @brief Older presets without the RR flag retain the original opt-in behavior. */
	inline void Load(const auto& settings)
	{
		const auto it = settings.find(settingKey);
		selected.store(it != settings.end() && it->is_boolean() && it->template get<bool>());
	}

	struct LatencyGuard
	{
		enum class Action { None, Limit, Rebuild };
		static constexpr unsigned window = 8;
		static constexpr unsigned highCount = 6;
		static constexpr unsigned healthyWindows = 30;
		unsigned count{}, high{}, healthy{};
		bool singleFrame{}, rebuilt{};
		double best{}, sum{};

		void ClearWindow()
		{
			count = high = 0;
			sum = 0;
		}

		/** @brief Ignore isolated stalls and cap automatic rebuilds until a sustained recovery. */
		Action Observe(double ms, unsigned width, unsigned height)
		{
			const double floor = (std::max)(12.0, double(width) * height / 100000.0);
			const double threshold = best > 0 ? (std::max)(12.0, best * 2 + 2) : floor;
			sum += ms;
			high += ms > threshold;
			if (++count < window)
				return Action::None;
			const bool sustained = high >= highCount;
			const double mean = sum / count;
			ClearWindow();
			if (!sustained) {
				if (mean <= threshold && (!best || mean < best))
					best = mean;
				if (mean <= threshold && ++healthy >= healthyWindows) {
					rebuilt = false;
					healthy = 0;
				}
				return Action::None;
			}
			healthy = 0;
			if (!singleFrame) {
				singleFrame = true;
				return Action::Limit;
			}
			if (rebuilt)
				return Action::None;
			rebuilt = true;
			return Action::Rebuild;
		}
	};

	struct Stability
	{
		RayReconstruction::Config candidate{};
		unsigned samples{};
		bool Observe(const RayReconstruction::Config& next)
		{
			if (candidate != next) {
				candidate = next;
				samples = 0;
			}
			if (samples < 4)
				++samples;
			return samples == 4;
		}
	};
	inline Stability stable{};

	template <class Host>
	Gate Status(const Host& host)
	{
		if (!host.d3d12SwapChainActive || !host.streamline.featureRR)
			return Gate::Unavailable;
		if (host.streamline.rrFailed.load())
			return Gate::Failed;
		return host.settings.qualityMode ? Gate::Ready : Gate::Native;
	}

	template <class Host>
	bool Requested(const Host& host)
	{
		return selected.load() && Status(host) == Gate::Ready;
	}
}
