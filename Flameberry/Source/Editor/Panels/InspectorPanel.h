#pragma once

#include <IconFontCppHeaders/IconsLucide.h>

#include "Core/EditorContext.h"
#include "Core/UI.h"
#include "Flameberry.h"
#include "MaterialEditorPanel.h"
#include "imgui.h"
#include "ImGui/ImGuiLayer.h"

namespace Flameberry {

	class InspectorPanel {
	public:
		InspectorPanel();
		InspectorPanel(const Ref<Scene>& context);
		~InspectorPanel() = default;

		void SetContext(const Ref<Scene>& context) { m_Context = context; }
		void OnUIRender();

		bool IsOpen() const { return m_Open; }
		void SetOpen(bool open) { m_Open = open; }

	private:
		static constexpr ImGuiTableFlags s_TableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersInnerH
		    | ImGuiTableFlags_NoKeepColumnsVisible | ImGuiTableFlags_PadOuterX;
		static constexpr float s_LabelWidth = 100.0f;

		Ref<MaterialEditorPanel> m_MaterialEditorPanel;

		Ref<Scene> m_Context;

		Ref<Texture2D> m_SettingsIcon;

		std::string m_AddComponentSearchBuffer, m_SearchInputBuffer2;
		bool m_Open = true;

	private:
		template <typename ComponentType> void DrawAddComponentEntry(const char* icon, const char* name);

		template <typename ComponentType, typename Fn> void DrawComponent(const char* name, Fn&& fn, bool removable = true);
	};

	template <typename ComponentType> void InspectorPanel::DrawAddComponentEntry(const char* icon, const char* name) {
		if (!m_Context->GetRegistry()->HasComponent<ComponentType>(EditorContext::Get()->SelectedEntity)) {
			if (UI::SelectionWidgetElement(name, false, icon))
				m_Context->GetRegistry()->EmplaceComponent<ComponentType>(EditorContext::Get()->SelectedEntity);
		}
	}

	template <typename ComponentType, typename Fn>
	void InspectorPanel::DrawComponent(const char* name, Fn&& fn, bool removable) {
		static_assert(std::is_invocable_v<Fn>);

		if (m_Context->GetRegistry()->HasComponent<ComponentType>(EditorContext::Get()->SelectedEntity)) {
			ImGui::PushID(name);

			const ImVec2 contentRegionAvail = ImGui::GetContentRegionAvail();

			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 6));

			auto& style = ImGui::GetStyle();
			const float lineHeight = ImGui::GetTextLineHeight() + 2.0f * style.FramePadding.y;

			constexpr ImGuiTreeNodeFlags headerFlags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth
			    | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_AllowOverlap;

			ImGui::PushFont(ImGuiLayer::GetSemiBoldFont(), 0.0f);
			const bool open = ImGui::CollapsingHeader(name, headerFlags);
			ImGui::PopFont();
			ImGui::PopStyleVar();

			ImGui::SameLine(contentRegionAvail.x - lineHeight);
			UI::IconButton(ICON_LC_SETTINGS, ImVec2(lineHeight, lineHeight));
			ImGui::PopStyleVar();

			bool shouldRemoveComp = false;
			if (ImGui::BeginPopupContextItem(
					"ComponentSettings", ImGuiPopupFlags_NoOpenOverExistingPopup | ImGuiPopupFlags_MouseButtonLeft
				)) {
				ImGui::BeginDisabled(!removable);
				if (ImGui::MenuItem(ICON_LC_DELETE "\tRemove Component")) shouldRemoveComp = true;
				ImGui::EndDisabled();

				ImGui::EndPopup();
			}

			if (open) fn();

			ImGui::PopID();
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() - style.ItemSpacing.y);

			if (shouldRemoveComp)
				m_Context->GetRegistry()->EraseComponent<ComponentType>(EditorContext::Get()->SelectedEntity);
		}
	}

}
