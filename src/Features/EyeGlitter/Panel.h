#pragma once

#include "Storage.h"
#include "I18n/I18n.h"
#include "Utils/UI.h"
#include <imgui_stdlib.h>

#define I18N_KEY_PREFIX "feature.ms_eye_glitter.preset."

namespace GlitterPresets
{
	inline const char* Status(Notice result)
	{
		switch (result) {
		case Notice::Saved: return T(TKEY("saved"), "Saved.");
		case Notice::Loaded: return T(TKEY("loaded"), "Preset applied.");
		case Notice::AppliedOne: return T(TKEY("applied_one"), "Applied to this texture only.");
		case Notice::Reverted: return T(TKEY("reverted"), "Restored the settings from before loading.");
		case Notice::BadName: return T(TKEY("bad_name"), "Use a short name without leading or trailing spaces or ##.");
		case Notice::Duplicate: return T(TKEY("duplicate"), "Name already in use. Choose a different name or update the selected preset.");
		case Notice::Invalid: return T(TKEY("invalid"), "Invalid or incompatible preset. No settings changed.");
		case Notice::WriteFailed: return T(TKEY("failed"), "Could not save. Check free space and the MO2 output folder.");
		case Notice::Removed: return T(TKEY("removed"), "Preset deleted. Current settings are unchanged.");
		default: return "";
		}
	}

	inline void Manage(Bank& bank, const auto& capture)
	{
		if (!ImGui::TreeNode(T(TKEY("manage"), "Save and manage presets")))
			return;
		ImGui::BeginDisabled(bank.badLibrary);
		const char* add = T(TKEY("add"), "Save as");
		const auto& style = ImGui::GetStyle();
		ImGui::SetNextItemWidth(-ImGui::CalcTextSize(add).x - 2 * style.FramePadding.x - style.ItemSpacing.x);
		ImGui::InputTextWithHint("##name", T(TKEY("name"), "New name (blank for a number)"), &bank.draft);
		ImGui::SameLine();
		if (Util::Button(add)) {
			auto name = bank.draft;
			if (name.empty()) {
				unsigned next = 1;
				do {
					name = std::to_string(next++);
				} while (bank.named.contains(name));
			}
			const auto values = capture();
			if (bank.Commit(name, &values, false))
				bank.draft.clear();
		}
		if (!bank.selected.empty()) {
			if (!bank.confirmDelete && !bank.confirmUpdate) {
				if (Util::Button(T(TKEY("update"), "Update selected")))
					bank.confirmUpdate = true;
				ImGui::SameLine();
				if (Util::Button(T(TKEY("delete"), "Delete selected")))
					bank.confirmDelete = true;
			} else {
				ImGui::TextWrapped("%s", bank.selected.c_str());
				if (Util::Button(bank.confirmUpdate ? T(TKEY("replace"), "Confirm update") : T(TKEY("remove"), "Confirm deletion"))) {
					const auto values = capture();
					bank.Commit(bank.selected, bank.confirmUpdate ? &values : nullptr, true);
					bank.confirmUpdate = bank.confirmDelete = false;
				}
				ImGui::SameLine();
				if (Util::Button(T(TKEY("cancel"), "Cancel")))
					bank.confirmUpdate = bank.confirmDelete = false;
			}
		}
		ImGui::EndDisabled();
		ImGui::TextWrapped("%s", T(TKEY("glitter_help"), "A set stores the global reflection and all tuned textures. Single-texture load needs a matching entry. RaceMenu slots, opacity and makeup are left intact."));
		ImGui::TreePop();
	}

	// Explicit reads only. Pointer-free snapshots keep the controls independent
	// of both the savegame and per-character material or RaceMenu overrides.
	inline bool Draw(Bank& bank, const auto& capture, const auto& apply, std::string_view paintKey = {})
	{
		bank.Open();
		ImGui::PushID(bank.Id());
		ImGui::SeparatorText(T(TKEY("glitter"), "Glitter presets"));
		const char* recent = T(TKEY("recent"), "Last manual edit");
		const char* action = T(TKEY("read_set"), "Load set");
		const char* empty = T(TKEY("empty"), "No saved preset");
		const char* preview = !bank.selected.empty() ? bank.selected.c_str() : bank.recent.is_object() ? recent : empty;
		const auto& style = ImGui::GetStyle();
		const auto one = T(TKEY("only_one"), "This texture only");
		const auto width = [&](const char* text) {
			return ImGui::CalcTextSize(text).x + 2 * style.FramePadding.x + style.ItemSpacing.x;
		};
		const float buttons = width(action) + (paintKey.empty() ? 0.f : width(one));
		const bool compact = ImGui::GetContentRegionAvail().x < buttons + 7.f * ImGui::GetFontSize();
		ImGui::SetNextItemWidth(compact ? -1.0f : -buttons);
		if (ImGui::BeginCombo("##list", preview)) {
			if (bank.recent.is_object() && ImGui::Selectable(recent, bank.selected.empty()))
				bank.Select({});
			for (const auto& entry : bank.named) {
				ImGui::PushID(entry.first.c_str());
				if (ImGui::Selectable(entry.first.c_str(), bank.selected == entry.first))
					bank.Select(entry.first);
				ImGui::PopID();
			}
			if (!bank.Value())
				ImGui::TextDisabled("%s", empty);
			ImGui::EndCombo();
		}
		bool changed = false;
		const auto* value = bank.Value();
		const auto read = [&](bool single) {
			if (!value)
				return;
			auto before = capture();
			if (!apply(*value, single)) {
				bank.notice = Notice::Invalid;
				return;
			}
			if (before != capture())
				bank.undo = std::move(before);
			bank.notice = single ? Notice::AppliedOne : Notice::Loaded;
			changed = true;
		};
		if (!compact)
			ImGui::SameLine();
		ImGui::BeginDisabled(!value);
		if (Util::Button(action))
			read(false);
		ImGui::EndDisabled();
		if (!paintKey.empty()) {
			bool available = false;
			if (value && value->contains("Paints") && value->at("Paints").is_array()) {
				for (const auto& paint : value->at("Paints"))
					if (paint.is_object() && paint.contains("Texture") && paint.at("Texture").is_string() &&
						paint.at("Texture").get_ref<const std::string&>() == paintKey) {
						available = true;
						break;
					}
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(!available);
			if (Util::Button(one))
				read(true);
			ImGui::EndDisabled();
		}
		if (bank.undo.is_object() && Util::Button(T(TKEY("undo"), "Undo load"))) {
			if (apply(bank.undo, false)) {
				bank.undo = nullptr;
				bank.notice = Notice::Reverted;
				changed = true;
			}
		}
		Manage(bank, capture);
		if (bank.badLibrary || bank.badRecent)
			ImGui::TextWrapped("%s", T(TKEY("locked"), "An unreadable preset file was protected from changes. Check PortraitPresets and restart after repairing the file."));
		else if (bank.autoFailed) {
			ImGui::TextWrapped("%s", Status(Notice::WriteFailed));
			if (Util::Button(T(TKEY("retry"), "Retry auto-save")))
				bank.Flush(true);
		} else if (bank.notice != Notice::None) {
			ImGui::TextWrapped("%s", Status(bank.notice));
		} else {
			ImGui::TextWrapped("%s", bank.pending ? T(TKEY("pending"), "Remembering changes…") :
				T(TKEY("tip"), "Edits are remembered automatically. Named presets change only when you save them."));
		}
		ImGui::PopID();
		return changed;
	}
}

#undef I18N_KEY_PREFIX
