#pragma once

#include <chrono>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <format>
#include <stdexcept>
#include <winrt/base.h>
#include <sl.h>
#include <sl_dlss_d.h>
#include "RRProtocol.h"

namespace RayReconstruction
{
	struct Runtime
	{
		PFun_slDLSSDSetOptions* options{};
		PFun_slSetConstants* constants{};
		PFun_slEvaluateFeature* evaluate{};
		PFun_slFreeResources* release{};
		explicit operator bool() const { return options && constants && evaluate && release; }
	};

	struct Backend
	{
		static constexpr UINT Count = RayReconstruction::Count;
		static constexpr UINT Output = RayReconstruction::Output;
		static constexpr UINT slots = 2;
		// Allow normal frame pacing, then let SR carry the scene until the queue drains.
		static constexpr DWORD timeoutMs = 50;
		enum class Progress { Ready, Pending, Failed };
		Config cfg{};
		Runtime runtime{};
		sl::ViewportHandle viewport{ 2 };
		winrt::com_ptr<ID3D11Texture2D> textures[Count];
		winrt::com_ptr<ID3D11UnorderedAccessView> uav[Count];
		winrt::com_ptr<ID3D12Resource> shared[Count];
		winrt::com_ptr<ID3D11Fence> inputFence, outputFence;
		winrt::com_ptr<ID3D12Fence> input12, output12;
		winrt::com_ptr<ID3D11DeviceContext4> context;
		winrt::com_ptr<ID3D12CommandQueue> queue;
		winrt::com_ptr<ID3D12CommandAllocator> allocators[slots];
		winrt::com_ptr<ID3D12GraphicsCommandList> list;
		winrt::com_ptr<ID3D12QueryHeap> timestamps;
		winrt::com_ptr<ID3D12Resource> readback;
		winrt::handle completed;
		uint64_t frequency{}, serial{}, idleSince{};
		bool singleFrame{}, evaluated{}, unsignaled{}, pending{}, retiring{};
		bool colorHDR{ true };
		double hostMs{}, gpuMs{}, throttleMs{};
		unsigned samples{}, timed{};

		static void Check(sl::Result result, const char* stage)
		{
			if (result != sl::Result::eOk)
				throw std::runtime_error(std::format("RR {}: Streamline result {}", stage, static_cast<int>(result)));
		}

		void InitTimers(ID3D12Device* device)
		{
			D3D12_QUERY_HEAP_DESC desc{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * slots, 0 };
			D3D12_HEAP_PROPERTIES props{ D3D12_HEAP_TYPE_READBACK };
			D3D12_RESOURCE_DESC buffer{};
			buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			buffer.Width = 2 * slots * sizeof(UINT64);
			buffer.Height = buffer.SampleDesc.Count = 1;
			buffer.DepthOrArraySize = buffer.MipLevels = 1;
			buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			if (SUCCEEDED(queue->GetTimestampFrequency(&frequency)) && frequency &&
				SUCCEEDED(device->CreateQueryHeap(&desc, IID_PPV_ARGS(timestamps.put()))) &&
				SUCCEEDED(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(readback.put())))) {
				timestamps->SetName(L"RR::Timestamps");
				readback->SetName(L"RR::TimingReadback");
			}
		}

		/** @brief Borrow the live swap-chain queue and bind a private Streamline viewport for RR. */
		void Init(ID3D11Device* source, ID3D11DeviceContext* ctx, Config config,
			ID3D12Device* device, ID3D12CommandQueue* directQueue, Runtime api)
		{
			if (!device || !directQueue || !api || directQueue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
				throw std::runtime_error("No DX12 swap chain or DLSS-RR runtime");
			cfg = config;
			runtime = api;
			queue.copy_from(directQueue);
			winrt::com_ptr<ID3D11Device5> source5;
			winrt::check_hresult(source->QueryInterface(IID_PPV_ARGS(source5.put())));
			winrt::check_hresult(ctx->QueryInterface(IID_PPV_ARGS(context.put())));
			auto share = [&](winrt::com_ptr<ID3D11Fence>& f11, winrt::com_ptr<ID3D12Fence>& f12, const wchar_t* name) {
				winrt::check_hresult(source5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(f11.put())));
				winrt::handle handle;
				winrt::check_hresult(f11->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, handle.put()));
				winrt::check_hresult(device->OpenSharedHandle(handle.get(), IID_PPV_ARGS(f12.put())));
				f12->SetName(name);
			};
			share(inputFence, input12, L"RR::InputReady");
			share(outputFence, output12, L"RR::OutputReady");
			completed.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
			if (!completed)
				winrt::throw_last_error();
			for (UINT i = 0; i < slots; ++i) {
				winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocators[i].put())));
				allocators[i]->SetName(std::format(L"RR::Allocator{}", i).c_str());
			}
			winrt::check_hresult(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].get(), nullptr, IID_PPV_ARGS(list.put())));
			list->SetName(L"RR::List");
			winrt::check_hresult(list->Close());
			InitTimers(device);

			constexpr DXGI_FORMAT rgba = DXGI_FORMAT_R16G16B16A16_FLOAT;
			constexpr DXGI_FORMAT formats[]{ rgba, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT, rgba, rgba, rgba, DXGI_FORMAT_R16_FLOAT, rgba };
			for (UINT i = 0; i < Count; ++i) {
				D3D11_TEXTURE2D_DESC t{};
				t.Width = i == Output ? cfg.outWidth : cfg.width;
				t.Height = i == Output ? cfg.outHeight : cfg.height;
				t.MipLevels = t.ArraySize = t.SampleDesc.Count = 1;
				t.Format = formats[i];
				t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
				t.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
				winrt::check_hresult(source->CreateTexture2D(&t, nullptr, textures[i].put()));
				winrt::check_hresult(source->CreateUnorderedAccessView(textures[i].get(), nullptr, uav[i].put()));
				winrt::handle handle;
				winrt::check_hresult(textures[i].as<IDXGIResource1>()->CreateSharedHandle(nullptr,
					DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, handle.put()));
				winrt::check_hresult(device->OpenSharedHandle(handle.get(), IID_PPV_ARGS(shared[i].put())));
				shared[i]->SetName(std::format(L"RR::Surface{}", i).c_str());
			}
		}

		static Progress Classify(UINT64 input, UINT64 output, UINT64 target)
		{
			if (input == UINT64_MAX || output == UINT64_MAX)
				return Progress::Failed;
			return output >= target ? Progress::Ready : Progress::Pending;
		}

		// A timeout does not imply device removal. After it, poll the last submission
		// without registering more events, touching shared surfaces or reusing allocators.
		Progress Acquire(bool drain = false)
		{
			if (unsignaled)
				return Progress::Failed;
			if (!serial)
				return Progress::Ready;
			const UINT64 target = drain || pending || singleFrame ? serial : serial - 1;
			auto progress = [&] {
				return Classify(input12->GetCompletedValue(), output12->GetCompletedValue(), target);
			};
			auto state = progress();
			if (state == Progress::Pending && !pending) {
				const auto start = std::chrono::steady_clock::now();
				// A previous timed-out registration may have signalled this event.
				// Only the fence value authorizes access, never a wakeup by itself.
				if (!ResetEvent(completed.get()) || FAILED(output12->SetEventOnCompletion(target, completed.get())))
					return Progress::Failed;
				const auto result = WaitForSingleObject(completed.get(), timeoutMs);
				if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT)
					return Progress::Failed;
				state = progress();
				const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				if (state == Progress::Ready && !drain) {
					hostMs += elapsed;
					throttleMs += elapsed;
				}
			}
			pending = state == Progress::Pending;
			return state;
		}

		/** @brief Only free the RR viewport after its last command has finished. */
		Progress Retire()
		{
			retiring = true;
			const auto state = Acquire(true);
			if (state != Progress::Ready)
				return state;
			if (evaluated && runtime.release(sl::kFeatureDLSS_RR, viewport) != sl::Result::eOk)
				return Progress::Failed;
			evaluated = false;
			return Progress::Ready;
		}

		void Record(const sl::FrameToken& token, const sl::Constants& camera, const sl::float4x4& worldToView,
			const sl::float4x4& viewToWorld, float exposure)
		{
			sl::DLSSDOptions options{};
			options.mode = static_cast<sl::DLSSMode>(cfg.quality + 1);
			options.outputWidth = cfg.outWidth;
			options.outputHeight = cfg.outHeight;
			options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
			options.colorBuffersHDR = colorHDR ? sl::Boolean::eTrue : sl::Boolean::eFalse;
			options.worldToCameraView = worldToView;
			options.cameraViewToWorld = viewToWorld;
			options.preExposure = exposure;
			options.qualityPreset = options.balancedPreset = options.performancePreset =
				options.ultraPerformancePreset = sl::DLSSDPreset::ePresetF;
			Check(runtime.options(viewport, options), "options");
			Check(runtime.constants(camera, token, viewport), "constants");
			const sl::Extent input{ 0, 0, cfg.width, cfg.height }, output{ 0, 0, cfg.outWidth, cfg.outHeight };
			constexpr sl::BufferType types[]{ sl::kBufferTypeScalingInputColor, sl::kBufferTypeDepth, sl::kBufferTypeMotionVectors,
				sl::kBufferTypeAlbedo, sl::kBufferTypeSpecularAlbedo, sl::kBufferTypeNormalRoughness,
				sl::kBufferTypeSpecularHitDistance, sl::kBufferTypeScalingOutputColor };
			sl::Resource resources[Count];
			sl::ResourceTag tags[Count];
			const sl::BaseStructure* inputs[Count + 1]{ &viewport };
			for (UINT i = 0; i < Count; ++i) {
				resources[i] = { sl::ResourceType::eTex2d, shared[i].get(), D3D12_RESOURCE_STATE_COMMON };
				tags[i] = { &resources[i], types[i], sl::ResourceLifecycle::eValidUntilEvaluate, i == Output ? &output : &input };
				inputs[i + 1] = &tags[i];
			}
			evaluated = true;
			Check(runtime.evaluate(sl::kFeatureDLSS_RR, token, inputs, Count + 1, list.get()), "evaluate");
		}

		/** @brief Record on dedicated allocators and submit before the frame generation present pass. */
		void Evaluate(const sl::FrameToken& token, const sl::Constants& camera, const sl::float4x4& worldToView,
			const sl::float4x4& viewToWorld, float exposure)
		{
			using Clock = std::chrono::steady_clock;
			const auto start = Clock::now();
			const auto id = serial + 1;
			const auto slot = UINT(serial % slots);
			const auto offset = slot * 2 * sizeof(UINT64);
			// Acquire() must succeed before even the DX11 guide pass for this frame.
			if (pending || unsignaled || Classify(input12->GetCompletedValue(), output12->GetCompletedValue(),
					singleFrame || !serial ? serial : serial - 1) != Progress::Ready)
				throw std::runtime_error("RR allocator unavailable or device removed");
			if (id > slots && readback) {
				D3D12_RANGE range{ offset, offset + 2 * sizeof(UINT64) };
				void* mapped{};
				if (SUCCEEDED(readback->Map(0, &range, &mapped))) {
					const auto* pair = static_cast<const UINT64*>(mapped) + 2 * slot;
					if (pair[1] >= pair[0]) {
						gpuMs += (pair[1] - pair[0]) * 1000.0 / frequency;
						++timed;
					}
					D3D12_RANGE none{};
					readback->Unmap(0, &none);
				}
			}
			throttleMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
			winrt::check_hresult(context->Signal(inputFence.get(), id));
			context->Flush();
			winrt::check_hresult(allocators[slot]->Reset());
			winrt::check_hresult(list->Reset(allocators[slot].get(), nullptr));
			if (readback)
				list->EndQuery(timestamps.get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2);
			Record(token, camera, worldToView, viewToWorld, exposure);
			if (readback) {
				list->EndQuery(timestamps.get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2 + 1);
				list->ResolveQueryData(timestamps.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * slot, 2, readback.get(), offset);
			}
			winrt::check_hresult(list->Close());
			ID3D12CommandList* commands[]{ list.get() };
			winrt::check_hresult(queue->Wait(input12.get(), id));
			unsignaled = true;
			queue->ExecuteCommandLists(1, commands);
			winrt::check_hresult(queue->Signal(output12.get(), id));
			serial = id;
			unsignaled = false;
			winrt::check_hresult(context->Wait(outputFence.get(), id));
			hostMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
			++samples;
		}
	};
}
