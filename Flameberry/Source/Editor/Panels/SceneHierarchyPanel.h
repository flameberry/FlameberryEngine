#pragma once

#include "InspectorPanel.h"

namespace Flameberry {

	class SceneHierarchyPanel {
	public:
		SceneHierarchyPanel(const Ref<Scene>& context);
		~SceneHierarchyPanel();

		void OnUIRender();

		bool IsOpen() const { return m_Open; }
		void SetOpen(bool open) { m_Open = open; }
		const Ref<InspectorPanel>& GetInspectorPanel() const { return m_InspectorPanel; }

		void RenameNode(std::string& tag);
		void SetContext(const Ref<Scene>& context);

		bool IsFocused() const { return m_IsFocused && !m_IsSearchBarFocused && m_RenamedEntity == FEntity::Null; }

		void DisplayEntityTree(FEntity entity);
		void DisplayCreateEntityMenu(FEntity parent = FEntity::Null);

	private:
		/**
		 * This function is present in `SceneHierarchyPanel` and not in `Scene` as the usage of CollectionComponent is
		 * meant for Editor Only
		 */
		FEntity CreateCollectionEntity(const std::string& name, FEntity parent);

	private:
		FEntity m_RenamedEntity = {};

		Ref<Scene> m_Context;
		Ref<InspectorPanel> m_InspectorPanel;

		static constexpr ImGuiPopupFlags m_PopupFlags =
			ImGuiPopupFlags_NoOpenOverItems | ImGuiPopupFlags_NoOpenOverExistingPopup | ImGuiPopupFlags_MouseButtonRight;
		std::string m_RenameBuffer, m_SearchInputBuffer;

		bool m_Open = true;
		bool m_IsSelectedNodeDisplayed = false;
		bool m_IsFocused = false;
		bool m_IsSearchBarFocused = false;
	};

}
