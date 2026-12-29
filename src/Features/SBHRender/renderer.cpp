// Only the visual pass is instantiated here. The solver belongs to the producer.
#include "world.h"
#include <chrono>
#include "gi_scene.h"

namespace sbh
{
	void log(const char* text) noexcept
	{
		OutputDebugStringA(text);
		OutputDebugStringA("\n");
	}
}
namespace sbh_cs
{
	namespace
	{
		using hair::check;
		using hair::ComPtr;
		using hair::dx;
		using hair::GPU;
		using hair::StrandHistory;

		// The engine can finish an auxiliary view before or after the main view.
		// The previous scene's positions must remain intact until all views finish.
		struct Instance
		{
			Id asset{};
			StrandHistory previous;
			const Draw* main{};
			bool captured = false, drawn = false;
			Indirect received{}, reported = Indirect::Unchanged;
			void finish()
			{
				if (main)
					previous.save(*main);
				else
					previous.invalidate();
				main = nullptr;
				captured = drawn = false;
			}
		};

		enum class Pass
		{
			Capture,
			Primary,
			Auxiliary
		};

		struct Session
		{
			StrandRenderer visual;
			bool ready = false;
			Id lastFrame{};
			ComPtr<ID3D11DeviceContext> immediate;
			std::map<Id, Instance> actors;
			explicit Session(const View& d) : immediate(d.context)
			{
				GPU source;
				source.dev = d.device;
				dx(source.dev->CreateDeferredContext(0, &source.ctx), "CS hair command context");
				visual.init(source);
			}
			void execute()
			{
				ComPtr<ID3D11CommandList> commands;
				dx(visual.ctx->FinishCommandList(FALSE, &commands), "CS hair draw");
				immediate->ExecuteCommandList(commands.Get(), TRUE);
			}
			bool submit(const Draw& d, const sbh::Graphics& g, hair::HairMaterial& material,
				Pass pass, const StrandLighting& light)
			{
				const bool primary = pass == Pass::Primary;
				const bool capture = pass == Pass::Capture;
				auto it = actors.find(d.actor);
				if (it != actors.end() && it->second.asset != d.asset)
					actors.erase(it);
				auto& actor = actors[d.actor];
				actor.asset = d.asset;
				if ((primary && actor.drawn) || (capture && (ready || actor.captured || actor.drawn)))
					return false;
				for (U32 i = 0; i < d.layerCount; ++i) {
					const auto& layer = d.layers[i];
					check(layer.indices && layer.vertices && layer.blocks && layer.positions &&
						layer.diffuse && layer.normal && layer.indexCount && layer.instanceCount,
						"Incomplete strand mesh");
				}
				// The indirect-light pass borrows the exact same frame. It never
				// draws on the game target and cannot advance the actor's history.
				if (capture) {
					visual.capture(d, actor.previous, g, material);
					actor.captured = true;
					return true;
				}
				const auto received = visual.bindLighting(material, light, primary && ready && actor.captured);
				const bool temporal = visual.draw(d, actor.previous, g, int(d.samples), material);
				execute();
				if (primary) {
					actor.drawn = true;
					actor.received = received != Indirect::None && light.shader != material.pixel.Get() ?
					                     Indirect::Unconfirmed :
					                     received;
					// SSGI also consumes motion on frames with read-only camera depth.
					if (temporal || actor.captured)
						actor.main = &d;
				}
				return true;
			}
		};
		struct Scope
		{
			const Source* source{};
			Batch batch{};
			unsigned depth{};
			bool busy = false;
			Item* find(const void* cap) const noexcept
			{
				if (depth != 1 || busy || !cap || !source || !batch.count)
					return nullptr;
				// Only a confirmed cap pays for the cross-module validity check.
				for (U32 i = 0; i < batch.count; ++i)
					if (batch.items[i].cap == cap)
						return source->valid() ? batch.items + i : nullptr;
				return nullptr;
			}
		};
		// No static destructor may touch D3D under the Windows loader lock. A real
		// world, not an arbitrary callback thread, owns this session and its objects.
		thread_local Session* state{};
		thread_local Scope scope;
		void clear() noexcept
		{
			auto* old = state;
			state = nullptr;
			delete old;
		}
		void commit()
		{
			if (!state)
				return;
			state->ready = false;
			state->lastFrame = scope.batch.frame;
			for (auto& [_, entry] : state->actors) entry.finish();
			for (auto it = state->actors.begin(); it != state->actors.end();) {
				const auto id = (it++)->first;
				bool active = false;
				for (U32 i = 0; i < scope.batch.count; ++i) {
					const auto& item = scope.batch.items[i];
					if (!item.inspect && item.data.actor == id) {
						active = true;
						break;
					}
				}
				if (!active)
					state->actors.erase(id);
			}
		}
	}
	void enterWorld(const Source* source) noexcept
	{
		if (++scope.depth != 1)
			return;
		scope.busy = true;
		if (state)
			state->ready = false;
		if (!source || !source->begin || !source->valid || !source->end) {
			clear();
		} else if (source->begin(&scope.batch)) {
			scope.source = source;
			if (!scope.batch.items)
				scope.batch.count = 0;
			if (!scope.batch.count)
				clear();
			// Motion references only the immediately preceding game camera.
			// A missed world invalidates that history, never the live physics.
			if (state && state->lastFrame && scope.batch.frame && U32(scope.batch.frame - state->lastFrame) > 1)
				for (auto& [_, actor] : state->actors) actor.previous.invalidate();
		}
		scope.busy = false;
	}
	bool hasBatch() noexcept { return scope.depth == 1 && !scope.busy && scope.batch.count != 0; }
	bool matchesCap(const void* cap) noexcept { return scope.find(cap) != nullptr; }
	static Session& session(const View& view)
	{
		if (!state || state->visual.dev.Get() != view.device || state->immediate.Get() != view.context) {
			clear();
			state = new Session(view);
		}
		auto shaders = getResources(view.device);
		check(bool(shaders), "Strand-based Hair Render resources unavailable for this device");
		state->visual.shaders = std::move(shaders);
		return *state;
	}
	bool paintCap(const void* cap, const View& view, bool auxiliary, const StrandLighting& light) noexcept
	{
		const auto pass = auxiliary ? Pass::Auxiliary : Pass::Primary;
		auto* item = scope.find(cap);
		if (!item || (!auxiliary && item->result == Drawn) || !view.device || !view.context ||
			!view.depth || !view.color)
			return false;
		scope.busy = true;
		struct Exit
		{
			~Exit() { scope.busy = false; }
		} exit;
		if (item->inspect) {
			const bool painted = item->inspect(item->inspector, view, auxiliary);
			if (painted && !auxiliary)
				item->result = Drawn;
			return painted;
		}
		const auto& data = item->data;
		if (!data.actor || !data.asset || !data.layers || !data.layerCount)
			return false;
		const auto start = std::chrono::steady_clock::now();
		const bool timed = pass == Pass::Primary && !item->measured && item->span && item->first && item->last;
		bool painted = false;
		try {
			sbh::Graphics g{};
			g.device = view.device;
			g.context = view.context;
			g.color = view.color;
			g.depth = view.depth;
			g.depthSRV = view.depthView;
			g.motion = view.motion;
			g.reversedDepth = view.reversed != 0;
			hair::HairMaterial material;
			if (!material.acquire(g) || material.output.deferred)
				return false;
			auto& camera = session(view);
			if (timed) {
				view.context->Begin(item->span);
				view.context->End(item->first);
				item->measured = 1;
			}
			painted = camera.submit(data, g, material, pass, light);
		} catch (const std::exception& e) {
			sbh::log(e.what());
			clear();
		} catch (...) {
			clear();
		}
		if (timed && item->measured) {
			view.context->End(item->last);
			view.context->End(item->span);
			item->elapsedMS = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		}
		if (pass == Pass::Primary)
			item->result = painted ? Drawn : Failed;
		return painted;
	}
	Indirect lightingChange(const void* cap) noexcept
	{
		const auto* item = scope.find(cap);
		if (!state || !item || item->inspect || item->result != Drawn)
			return Indirect::Unchanged;
		const auto it = state->actors.find(item->data.actor);
		if (it == state->actors.end())
			return Indirect::Unchanged;
		auto& actor = it->second;
		if (actor.received == actor.reported)
			return Indirect::Unchanged;
		return actor.reported = actor.received;
	}
	bool prepareGI(SceneInputs& scene, const View& view, const SceneCamera& camera) noexcept
	{
		if (!hasBatch() || !scope.source || !scope.source->valid() || !view.device || !view.context ||
			(state && state->ready))
			return false;
		scope.busy = true;
		struct Exit
		{
			~Exit() { scope.busy = false; }
		} exit;
		try {
			sbh::Graphics g{};
			g.device = view.device;
			g.context = view.context;
			g.reversedDepth = view.reversed != 0;
			hair::HairMaterial material;
			Session* active = nullptr;
			bool captured = false;
			for (U32 i = 0; i < scope.batch.count; ++i) {
				const auto& item = scope.batch.items[i];
				const auto& data = item.data;
				if (item.inspect || item.result == Drawn || !item.cap || !data.actor || !data.asset ||
					!data.layers || !data.layerCount)
					continue;
				if (!active) {
					active = &session(view);
					active->visual.beginScene(scene, camera, material);
				}
				captured |= active->submit(data, g, material, Pass::Capture, {});
			}
			if (!active)
				return false;
			active->execute();
			if (!captured)
				return false;
			scene = active->visual.inputs();
			active->ready = true;
			return true;
		} catch (const std::exception& e) {
			if (camera.error)
				camera.error(e.what());
			clear();
		} catch (...) {
			clear();
		}
		return false;
	}
	void leaveWorld() noexcept
	{
		if (scope.depth == 0 || --scope.depth != 0)
			return;
		scope.busy = true;
		if (auto* source = scope.source) {
			// Copy history before returning any borrowed frame resources.
			try {
				if (source->valid())
					commit();
				else
					clear();
			} catch (const std::exception& e) {
				sbh::log(e.what());
				clear();
			} catch (...) {
				clear();
			}
			scope.source = nullptr;
			scope.batch = {};
			source->end();
		}
		scope = {};
	}
	void shutdown() noexcept { clear(); }
}
