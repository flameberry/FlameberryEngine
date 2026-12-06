#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "Flameberry.h"

namespace Flameberry {

	class MaterialEditorPanel {
	public:
		MaterialEditorPanel();

		void OnUIRender();
		bool DrawMapControls(const char* label, bool& mapEnabledVar, AssetHandle& mapHandle);

		inline void DisplayMaterial(const Ref<MaterialAsset>& material) {
			m_Open = true;
			m_EditingContext = material;
		}

	private:
		void RefreshMaterialFilePaths();
		void UI_MaterialSelectionWidget();

	private:
		Ref<MaterialAsset> m_EditingContext;
		bool m_IsMaterialEdited = false, m_ShouldRename = false, m_Open = false;
		char m_RenameBuffer[256] = { '\0' };

		// The material files in the project, gathered when the material selection widget is opened
		std::vector<std::filesystem::path> m_MaterialFilePaths;
		std::string m_SearchInputBuffer;
	};

}
