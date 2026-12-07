#include "MaterialEditorPanel.h"

#include <algorithm>
#include <filesystem>
#include <IconFontCppHeaders/IconsLucide.h>

#include "Core/UI.h"
#include "Asset/EditorAssetManager.h"
#include "Project/Project.h"
#include "Renderer/Renderer.h"

namespace Flameberry {

	MaterialEditorPanel::MaterialEditorPanel() {}

	void MaterialEditorPanel::OnUIRender() {
		if (m_Open) {
			m_IsMaterialEdited = false;
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 0));
			ImGui::Begin("Material Editor", &m_Open);
			ImGui::PopStyleVar();

			if (UI::BeginKeyValueTable("MaterialAttributeTable")) {
				UI::ScopedStyleVariable frameBorderSize(ImGuiStyleVar_FrameBorderSize, 1);

				UI::TableKeyElement("Name");

				// The name fills the row, except for the button on its right that opens the material selection widget
				const ImGuiStyle& style = ImGui::GetStyle();
				const float selectButtonWidth = ImGui::CalcTextSize(ICON_LC_FOLDER_SEARCH).x + 2.0f * style.FramePadding.x;
				const float nameWidth = ImGui::GetContentRegionAvail().x - selectButtonWidth - style.ItemSpacing.x;

				if (m_EditingContext && m_ShouldRename) {
					strcpy(m_RenameBuffer, m_EditingContext->GetName().c_str());
					ImGui::SetKeyboardFocusHere();

					UI::ScopedStyleVariable framePadding(ImGuiStyleVar_FramePadding, ImVec2{ 2.0f, 2.5f });

					ImGui::PushItemWidth(nameWidth);
					if (ImGui::InputText(
							"###RenameMaterial", m_RenameBuffer, 256,
							ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue
						)) {
						m_EditingContext->SetName(std::string(m_RenameBuffer).c_str());
						m_ShouldRename = false;
						m_IsMaterialEdited = true;
					}
					ImGui::PopItemWidth();
				} else {
					ImGui::Button(m_EditingContext ? m_EditingContext->GetName().c_str() : "Null", ImVec2(nameWidth, 0.0f));
					if (m_EditingContext && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered())
						m_ShouldRename = true;
				}

				if (ImGui::BeginDragDropTarget()) {
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("FBY_CONTENT_BROWSER_ITEM")) {
						const char* path = (const char*)payload->Data;
						std::filesystem::path fpath{ path };
						const std::string& ext = fpath.extension().string();

						FBY_INFO("Payload recieved: {}, with extension {}", path, ext);

						bool shouldImport = Utils::GetAssetTypeFromFileExtension(ext) == AssetType::Material
						    && std::filesystem::exists(fpath) && std::filesystem::is_regular_file(fpath);

						if (shouldImport) {
							AssetHandle handle = AssetManager::As<EditorAssetManager>()->ImportAsset(fpath);
							m_EditingContext = AssetManager::GetAsset<MaterialAsset>(handle);
						} else
							FBY_WARN("Bad File given as Material!");
					}
					ImGui::EndDragDropTarget();
				}

				ImGui::SameLine();
				if (UI::IconButton(ICON_LC_FOLDER_SEARCH)) {
					RefreshMaterialFilePaths();
					UI::OpenSelectionWidget("##MaterialEditorSelectionWidget");
				}
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Select a material to edit");

				UI_MaterialSelectionWidget();

				if (m_EditingContext) {
					const auto& metadata =
						AssetManager::As<EditorAssetManager>()->GetAssetMetadata(m_EditingContext->Handle);

					if (!metadata.IsMemoryAsset)
						FBY_UI_TABLE_ELEMENT("FilePath", ImGui::TextWrapped("%s", metadata.FilePath.c_str()));

					MaterialStructGPURepresentation& uniformDataRef = m_EditingContext->GetMaterialDataRef();

					// This part of the UI causes vulkan validation errors whenever any map is updated
					// Because this leads to updating the DescriptorSet which is to be used by the current frame
					// This didn't happen before with the old `Material` class, which used to update the same descriptor
					// in this part of the code only
					AssetHandle mapHandle;
					mapHandle = m_EditingContext->m_AlbedoMap;
					if (DrawMapControls("Texture Map", (bool&)uniformDataRef.UseAlbedoMap, mapHandle))
						m_EditingContext->SetAlbedoMap(mapHandle);

					mapHandle = m_EditingContext->m_NormalMap;
					if (DrawMapControls("Normal Map", (bool&)uniformDataRef.UseNormalMap, mapHandle))
						m_EditingContext->SetNormalMap(mapHandle);

					mapHandle = m_EditingContext->m_RoughnessMap;
					if (DrawMapControls("Roughness Map", (bool&)uniformDataRef.UseRoughnessMap, mapHandle))
						m_EditingContext->SetRoughnessMap(mapHandle);

					mapHandle = m_EditingContext->m_AmbientMap;
					if (DrawMapControls("Ambient Map", (bool&)uniformDataRef.UseAmbientMap, mapHandle))
						m_EditingContext->SetAmbientMap(mapHandle);

					mapHandle = m_EditingContext->m_MetallicMap;
					if (DrawMapControls("Metallic Map", (bool&)uniformDataRef.UseMetallicMap, mapHandle))
						m_EditingContext->SetMetallicMap(mapHandle);

					mapHandle = m_EditingContext->m_DisplacementMap;
					if (DrawMapControls("Displacement Map", (bool&)uniformDataRef.UseDisplacementMap, mapHandle))
						m_EditingContext->SetDisplacementMap(mapHandle);

					// Parallax mapping is one way of using the displacement map
					if (uniformDataRef.UseDisplacementMap) {
						UI::TableKeyElement("Parallax Mapping");
						ImGui::Checkbox("##ParallaxMapping", (bool*)&uniformDataRef.EnableParallaxMapping);
						m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
							ImGui::SetTooltip("Fakes depth using the displacement map. Suits tiled textures, but not the "
							                  "texture atlases of scanned meshes, where it smears across unrelated parts");

						if (uniformDataRef.EnableParallaxMapping) {
							FBY_UI_TABLE_ELEMENT_WIDTH_MAX(
								"Parallax Scale",
								ImGui::DragFloat(
									"##ParallaxHeightScale", &uniformDataRef.ParallaxHeightScale, 0.001f, 0.0f, 0.2f, "%.3f"
								)
							);
							m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();
						}
					}

					ImGui::PushItemWidth(-1.0f);

					glm::vec3 displayAlbedo = glm::pow(uniformDataRef.Albedo, glm::vec3(1.0f / 2.2f));
					UI::TableKeyElement("Albedo");
					if (ImGui::ColorEdit3("##Albedo", glm::value_ptr(displayAlbedo)))
						uniformDataRef.Albedo = glm::pow(displayAlbedo, glm::vec3(2.2f));
					m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();

					FBY_UI_TABLE_ELEMENT(
						"Roughness", ImGui::DragFloat("##Roughness", &uniformDataRef.Roughness, 0.01f, 0.0f, 1.0f)
					);
					m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();

					FBY_UI_TABLE_ELEMENT(
						"Metallic", ImGui::DragFloat("##Metallic", &uniformDataRef.Metallic, 0.005f, 0.0f, 1.0f)
					);
					m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();

					FBY_UI_TABLE_ELEMENT(
						"Emissive", ImGui::DragFloat("##Emissive", &uniformDataRef.EmissiveFactor, 0.025f, 0.0f)
					);
					m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();

					ImGui::PopItemWidth();

					// Serialize the material automatically when changed
					if (m_IsMaterialEdited && !metadata.IsMemoryAsset)
						MaterialAssetSerializer::Serialize(m_EditingContext, metadata.FilePath);
				}
				UI::EndKeyValueTable();
			}
			ImGui::End();
		}
	}

	void MaterialEditorPanel::RefreshMaterialFilePaths() {
		m_MaterialFilePaths.clear();

		std::error_code error;
		const auto& assetDirectory = Project::GetActiveProject()->GetConfig().AssetDirectory;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(assetDirectory, error)) {
			if (entry.is_regular_file()
			    && Utils::GetAssetTypeFromFileExtension(entry.path().extension().string()) == AssetType::Material)
				m_MaterialFilePaths.emplace_back(entry.path());
		}

		// Listed alphabetically by the name they are displayed with
		std::sort(m_MaterialFilePaths.begin(), m_MaterialFilePaths.end(), [](const auto& a, const auto& b) {
			return a.stem() < b.stem();
		});
	}

	void MaterialEditorPanel::UI_MaterialSelectionWidget() {
		if (!UI::BeginSelectionWidget("##MaterialEditorSelectionWidget", "Select Material", &m_SearchInputBuffer)) return;

		const auto assetManager = AssetManager::As<EditorAssetManager>();

		auto selectMaterial = [this](const Ref<MaterialAsset>& material) {
			m_EditingContext = material;
			m_ShouldRename = false;
		};

		// Used to highlight the material being edited, unless it's one that only exists in memory
		std::string editingFilePath;
		if (m_EditingContext) {
			const auto& registry = assetManager->GetAssetRegistry();
			if (const auto it = registry.find(m_EditingContext->Handle); it != registry.end() && !it->second.IsMemoryAsset)
				editingFilePath = it->second.FilePath;
		}

		// The material files in the project, which are imported when picked
		for (const auto& filePath : m_MaterialFilePaths) {
			const std::string filePathStr = filePath.string(), name = filePath.stem().string();

			// Material files in different folders can have the same name
			ImGui::PushID(filePathStr.c_str());
			if (UI::SelectionWidgetElement(name.c_str(), filePathStr == editingFilePath, ICON_LC_PALETTE)) {
				const AssetHandle handle = assetManager->ImportAsset(filePath);
				if (const Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(handle))
					selectMaterial(material);
				else
					FBY_WARN("Failed to load material: {}", filePathStr);
			}
			ImGui::PopID();
		}

		// The materials that only exist in memory, like the ones that come with imported meshes
		for (const auto& [handle, asset] : assetManager->GetMemoryOnlyAssets()) {
			if (asset->GetAssetType() != AssetType::Material) continue;

			const Ref<MaterialAsset> material = std::static_pointer_cast<MaterialAsset>(asset);
			ImGui::PushID(material.get());
			if (UI::SelectionWidgetElement(material->GetName().c_str(), m_EditingContext == material, ICON_LC_BOX))
				selectMaterial(material);
			ImGui::PopID();
		}

		UI::EndSelectionWidget();
	}

	bool MaterialEditorPanel::DrawMapControls(const char* label, bool& mapEnabledVar, AssetHandle& mapHandle) {
		UI::TableKeyElement(label);

		auto labelStr = "##" + std::string(label);
		ImGui::Checkbox(labelStr.c_str(), &mapEnabledVar);

		m_IsMaterialEdited = m_IsMaterialEdited || ImGui::IsItemDeactivatedAfterEdit();

		bool isMapUpdated = false;
		if (mapEnabledVar) {
			Ref<Texture2D> previewMap = AssetManager::IsAssetHandleValid(mapHandle)
				? AssetManager::GetAsset<Texture2D>(mapHandle)
				: Renderer::GetCheckerboardTexture();

			ImGui::SameLine();
			ImGui::Image(reinterpret_cast<ImTextureID>(previewMap->CreateOrGetImGuiDescriptorSet()), ImVec2{ 70, 70 });

			if (ImGui::BeginDragDropTarget()) {
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("FBY_CONTENT_BROWSER_ITEM")) {
					std::filesystem::path path = (const char*)payload->Data;
					const auto& ext = path.extension().string();
					FBY_INFO("Payload recieved: {}, with extension {}", path, ext);

					bool shouldImport = Utils::GetAssetTypeFromFileExtension(ext) == AssetType::Texture2D
					    && std::filesystem::exists(path) && std::filesystem::is_regular_file(path);

					if (shouldImport) {
						mapHandle = AssetManager::As<EditorAssetManager>()->ImportAsset(path);
						isMapUpdated = true;
						m_IsMaterialEdited = true;
					} else
						FBY_WARN("Bad File given as {}!", label);
				}
				ImGui::EndDragDropTarget();
			}
		}
		return isMapUpdated;
	}

}
