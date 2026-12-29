#ifndef SBH_FRAME_BRIDGE_H
#define SBH_FRAME_BRIDGE_H
#include <cstdint>
#include <type_traits>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11DepthStencilView;
struct ID3D11ShaderResourceView;
struct ID3D11Buffer;
struct ID3D11Query;

// CS borrows the frame between begin and end, on the render thread. The
// sender owns its arrays and the strand buffers. No engine object crosses
// this boundary. A cap address is an opaque equality key, never dereferenced.
namespace sbh_cs {
using Id=std::uint64_t;
using U32=std::uint32_t;

// Each layer is an indexed line mesh. Instances reuse a vertex template.
// Core owns the final positions and textures. No simulation data is exposed.
// Vertices hold point, preceding and following indices, width and texel UV.
// Blocks hold the base point and texel origin of each instance.
struct Layer {
    ID3D11Buffer* indices;
    ID3D11ShaderResourceView *vertices,*blocks,*positions,*diffuse,*normal;
    U32 indexCount,instanceCount;
    float texelSize[2];
};
struct View {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    ID3D11RenderTargetView* color;
    ID3D11DepthStencilView* depth;
    ID3D11ShaderResourceView* depthView;
    ID3D11RenderTargetView* motion;
    U32 reversed;
};
struct Draw {
    Id actor,asset;
    const Layer* layers;
    float basis[16];
    U32 layerCount,reset,samples,frozen;
};
enum Result : U32 { Missed, Drawn, Failed };
struct Item {
    const void* cap;
    Draw data;
    // An inspector is a separate SKSE debug view, never a second colour pass.
    void* inspector;
    bool (*inspect)(void*,const View&,bool auxiliary) noexcept;
    ID3D11Query *span,*first,*last;
    // Only these values are written by CS, once for the accepted main view.
    double elapsedMS;
    Result result;
    U32 measured;
};
struct Batch {
    Id frame;
    Item* items;
    U32 count;
};
struct Source {
    bool (*begin)(Batch*) noexcept;
    bool (*valid)() noexcept;
    void (*end)() noexcept;
};
using SourceQuery=const Source* (*)() noexcept;
static_assert(std::is_standard_layout_v<Draw> && std::is_trivially_copyable_v<Draw>);
static_assert(std::is_standard_layout_v<Item> && std::is_trivially_copyable_v<Item>);
static_assert(sizeof(void*)==8 && sizeof(Layer)==64);
static_assert(sizeof(Draw)==104 && sizeof(View)==56 && sizeof(Source)==24 && sizeof(Batch)==24);
static_assert(sizeof(Item)==168);
}
#endif
