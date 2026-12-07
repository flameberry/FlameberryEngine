#pragma once

#include <string>
#include <filesystem>

#include "Flameberry.h"

namespace Flameberry {

	class ContentBrowserPanel {
	public:
		ContentBrowserPanel();
		~ContentBrowserPanel();
		void OnUIRender();

		bool IsOpen() const { return m_Open; }
		void SetOpen(bool open) { m_Open = open; }

	private:
		void RecursivelyAddDirectoryNodes(
			const std::filesystem::directory_entry& parent,
			const std::filesystem::directory_iterator& iterator
		);
		bool IsPathInHierarchy(const std::filesystem::path& key, const std::filesystem::path& parent);

		bool DisplayContentBrowserItem(
			const std::filesystem::path& filepath,
			float size,
			const Ref<Texture2D>& thumbnail,
			ImVec2& outItemSize,
			bool keepExtension
		);
		void UI_CurrentPathBar();
		void UI_CreateMaterialPopup();

	private:
		std::filesystem::path m_CurrentDirectory;

		VkSampler m_VkTextureSampler;
		std::vector<Ref<Texture2D>> m_IconTextures;

		static constexpr ImGuiPopupFlags m_PopupFlags =
			ImGuiPopupFlags_NoOpenOverItems | ImGuiPopupFlags_NoOpenOverExistingPopup | ImGuiPopupFlags_MouseButtonRight;

		float m_FirstChildSize = 170.0f, m_SecondChildSize = 0.0f;
		uint32_t m_ThumbnailSize = 110;
		bool m_Open = true, m_IsSearchBoxFocused = false;
		std::string m_SearchInputBuffer;

		bool m_ShouldOpenCreateMaterialPopup = false, m_IsNewMaterialNameInputFocused = false;
		std::string m_NewMaterialNameBuffer;
	};

}
