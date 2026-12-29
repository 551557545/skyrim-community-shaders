#pragma once
#include "bridge.h"
struct ID3D11PixelShader;

// Internal to CS. Only the source interface in bridge.h is exported by SKSE.
namespace sbh_cs
{
	void enterWorld(const Source*) noexcept;
	void leaveWorld() noexcept;
	bool hasBatch() noexcept;
	bool matchesCap(const void*) noexcept;
	// These views belong to CS. They never cross the SKSE interface.
	struct SceneInputs
	{
		ID3D11ShaderResourceView *depth{}, *diffuse{}, *normal{}, *motion{};
	};
	struct SceneCamera
	{
		ID3D11PixelShader* surface{};
		ID3D11Buffer *frame{}, *shared{}, *features{};
		float width{}, height{};
		void (*error)(const char*) noexcept {};
	};
	struct StrandLighting
	{
		ID3D11Buffer* source{};
		ID3D11PixelShader* shader{};
		ID3D11ShaderResourceView *shadow{}, *cascades{};
		// Copy of the first 64 bytes of CS PerShader (b4); later features append after it.
		U32 constants[16]{};
		ID3D11ShaderResourceView *ao{}, *y{}, *coCg{}, *specular{};
	};
	// Only the indirect-light calculation sees this combined scene. The actual
	// skin surface, its motion, and all of its scattering data remain untouched.
	bool prepareGI(SceneInputs&, const View&, const SceneCamera&) noexcept;
	enum class Indirect
	{
		None,
		Occlusion,
		Bounce,
		Unconfirmed,
		Unchanged
	};
	Indirect lightingChange(const void* cap) noexcept;
	bool paintCap(const void*, const View&, bool auxiliary, const StrandLighting&) noexcept;
	void shutdown() noexcept;
}
