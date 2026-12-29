#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstring>

// CS packs its settings into one per-thread feature buffer. Borrow that exact
// snapshot until it is replaced. Copy only on the first registered cap that
// uses it. No GPU readback, no edits to CS's shared settings or normal maps.
class CapLighting final
{
public:
    void Snapshot(const unsigned char* data, std::size_t size,
                  std::size_t direct, std::size_t indirect) noexcept
    {
        data_ = data;
        size_ = size;
        direct_ = direct;
        indirect_ = indirect;
        dirty_ = true;
    }

    bool Bind(ID3D11DeviceContext* ctx, ID3D11Buffer* expected) noexcept
    {
        if (!data_ || !ctx || !expected || saved_ || size_ < sizeof(float) ||
            direct_ > size_ - sizeof(float) || indirect_ > size_ - sizeof(float))
            return false;

        Microsoft::WRL::ComPtr<ID3D11Buffer> active;
        ctx->PSGetConstantBuffers(slot, 1, active.GetAddressOf());
        if (active.Get() != expected)
            return false;
        if (!matte_ || size_ != allocated_) {
            D3D11_BUFFER_DESC desc{};
            expected->GetDesc(&desc);
            // CS rounds the allocation up to a 64-byte boundary.
            if (desc.ByteWidth < size_ || !(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER))
                return false;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            Microsoft::WRL::ComPtr<ID3D11Device> device;
            ctx->GetDevice(device.GetAddressOf());
            if (FAILED(device->CreateBuffer(&desc, nullptr, matte_.ReleaseAndGetAddressOf())))
                return false;
            allocated_ = size_;
            padding_ = desc.ByteWidth - size_;
            dirty_ = true;
        }
        if (dirty_) {
            D3D11_MAPPED_SUBRESOURCE map{};
            if (FAILED(ctx->Map(matte_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
                return false;
            auto* out = static_cast<unsigned char*>(map.pData);
            std::memcpy(out, data_, size_);
            std::memset(out + size_, 0, padding_);
            std::memset(out + direct_, 0, sizeof(float));
            std::memset(out + indirect_, 0, sizeof(float));
            ctx->Unmap(matte_.Get(), 0);
            dirty_ = false;
        }
        saved_.Swap(active);
        context_ = ctx;
        ctx->PSSetConstantBuffers(slot, 1, matte_.GetAddressOf());
        return true;
    }

    void Restore() noexcept
    {
        if (!saved_)
            return;
        // Another pass may already have replaced this binding.
        Microsoft::WRL::ComPtr<ID3D11Buffer> current;
        context_->PSGetConstantBuffers(slot, 1, current.GetAddressOf());
        if (current.Get() == matte_.Get())
            context_->PSSetConstantBuffers(slot, 1, saved_.GetAddressOf());
        saved_.Reset();
        context_.Reset();
    }

    void Reset() noexcept
    {
        Restore();
        matte_.Reset();
        data_ = nullptr;
        allocated_ = 0;
    }

private:
    static constexpr UINT slot = 6;  // SharedData.hlsli, FeatureData
    const unsigned char* data_{};
    std::size_t size_{}, direct_{}, indirect_{}, allocated_{}, padding_{};
    bool dirty_{};
    Microsoft::WRL::ComPtr<ID3D11Buffer> matte_, saved_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
};
