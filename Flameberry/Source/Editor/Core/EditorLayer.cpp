#include "EditorLayer.h"

#include <fstream>
#include <optional>

#include <fmt/format.h>

#include <imgui.h>
#include <IconFontCppHeaders/IconsLucide.h>
#include <glm/gtc/type_ptr.hpp>

#include "Core/Application.h"
#include "Core/Assert.h"
#include "Core/EditorContext.h"
#include "ECS/ecs.hpp"
#include "ImGuizmo/src/ImGuizmo.h"
#include "Renderer/Framebuffer.h"
#include "Core/UI.h"
#include "Core/YamlUtils.h"
#include "ImGui/ImGuiLayer.h"

#include "Physics/Physics.h"
#include "Renderer/ShaderLibrary.h"

namespace Flameberry {

	// Saved on exit and ignored by git, like the user's editor layout
	constexpr static const char* s_UserSettingsPath = FBY_PROJECT_DIR "Flameberry/Config/UserEditorSettings.yaml";

	EditorLayer::EditorLayer(const Ref<Project>& project)
		: m_Project(project)
		, m_ActiveCameraController(
			  glm::vec3(0.0f, 2.0f, 4.0f),
			  glm::vec3(0.0f, -0.3f, -1.0f),
			  GenericCameraSettings{
				  ProjectionType::Perspective, // ProjectionType
				  (float)Application::Get().GetWindow().GetSpecification().Width
					  / (float)Application::Get().GetWindow().GetSpecification().Height, // AspectRatio
				  0.1f,                                                                  // Near
				  1000.0f,                                                               // Far
				  45.0f,                                                                 // FOV
			  }
		  ) {
#ifdef FBY_PLATFORM_MACOS
		Platform::SetNewSceneCallbackMenuBar(FBY_BIND_EVENT_FN(EditorLayer::NewScene));
		Platform::SetSaveSceneCallbackMenuBar(FBY_BIND_EVENT_FN(EditorLayer::SaveScene));
		Platform::SetSaveSceneAsCallbackMenuBar(FBY_BIND_EVENT_FN(EditorLayer::SaveSceneAs));
		Platform::SetOpenSceneCallbackMenuBar(FBY_BIND_EVENT_FN(EditorLayer::OpenScene));
		Platform::CreateMenuBar();
#endif
	}

	void EditorLayer::OnCreate() {
		// Only used by UI_Toolbar(), as the viewport overlays use icons from the icon font
		m_PlayAndStopIcon =
			Texture2D::TryGetOrLoadTexture(FBY_PROJECT_DIR "Flameberry/Assets/Icons/PlayAndStopButtonIcon.png");
		m_FlameberryIcon = Texture2D::TryGetOrLoadTexture(FBY_PROJECT_DIR "Flameberry/Assets/Icons/FlameberryIcon.png");

		Project::SetActive(m_Project);
		std::filesystem::current_path(m_Project->GetProjectDirectory());

		PhysicsManager::Init();
		m_ActiveScene = CreateRef<Scene>();
		m_SceneHierarchyPanel = CreateRef<SceneHierarchyPanel>(m_ActiveScene);
		m_ContentBrowserPanel = CreateRef<ContentBrowserPanel>();
		m_LogPanel = CreateRef<LogPanel>();
		m_AssetRegistryPanel = CreateRef<AssetRegistryPanel>();

		LoadUserSettings();

		EditorContext::Create();

		// Open the start scene
		if (AssetManager::IsAssetHandleValid(m_Project->GetConfig().StartScene))
			OpenScene(m_Project->GetConfig().StartScene);

		PrepareMousePickingPass();

		m_SceneRenderer = std::make_unique<SceneRenderer>(m_RenderViewportSize);

		auto swapchain = VulkanContext::GetCurrentWindow()->GetSwapChain();
		uint32_t imageCount = swapchain->GetSwapChainImageCount();

		m_ViewportDescriptorSets.resize(imageCount);
		for (int i = 0; i < imageCount; i++) {
			m_ViewportDescriptorSets[i] = ImGui_ImplVulkan_AddTexture(
				m_SceneRenderer->GetGeometryPassOutputImageView(i), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			);
		}
	}

	void EditorLayer::OnUpdate(float delta) {
		FBY_PROFILE_SCOPE("EditorLayer::OnUpdate");
		if (m_HasViewportSizeChanged) {
			m_ActiveCameraController.OnResize(m_ViewportSize.x / m_ViewportSize.y);
			m_ActiveScene->OnViewportResize(m_ViewportSize);
			m_HasViewportSizeChanged = false;
		}

		if ((m_IsCameraMoving || m_IsViewportHovered) && m_EditorState != EditorState::Play)
			m_IsCameraMoving = m_ActiveCameraController.OnUpdate(delta);
		Application::Get().BlockAllEvents(m_IsCameraMoving);

		// Updating Scene ----------------------------------------------------------------------------------------
		switch (m_EditorState) {
			case EditorState::Edit: {
				const auto& camera = m_ActiveCameraController.GetCamera();

				m_ActiveScene->OnUpdateTransformHierarchy();

				auto* ctx = EditorContext::Get();

				// Actual Rendering (All scene related render passes)
				m_SceneRenderer->RenderScene(
					m_RenderViewportSize, m_ActiveScene, camera, m_ActiveCameraController.GetPosition(),
					EditorContext::Get()->SelectedEntity, m_EnableGrid
				);
				break;
			}
			case EditorState::Play: {
				m_ActiveScene->OnUpdateRuntime(delta);

				const auto cameraEntity = m_ActiveScene->GetPrimaryCameraEntity();
				if (cameraEntity != FEntity::Null) {
					auto [transform, cameraComp] =
						m_ActiveScene->GetRegistry()->GetComponent<TransformComponent, CameraComponent>(cameraEntity);
					auto& camera = cameraComp.Camera;
					camera.SetView(transform.Translation, transform.Rotation);
					m_SceneRenderer->RenderScene(
						m_RenderViewportSize, m_ActiveScene, camera, transform.Translation, FEntity::Null, false, false,
						false, false
					);
				} else {
					const auto& camera = m_ActiveCameraController.GetCamera();
					m_SceneRenderer->RenderScene(
						m_RenderViewportSize, m_ActiveScene, camera, m_ActiveCameraController.GetPosition(), FEntity::Null,
						false, false, false, false
					);
				}
				break;
			}
			case EditorState::Simulate: {
				m_ActiveScene->OnUpdateSimulation(delta);

				const auto& camera = m_ActiveCameraController.GetCamera();
				// Actual Rendering (All scene related render passes)
				m_SceneRenderer->RenderScene(
					m_RenderViewportSize, m_ActiveScene, camera, m_ActiveCameraController.GetPosition(),
					EditorContext::Get()->SelectedEntity, m_EnableGrid
				);
			}
		}

		// Update all image index related descriptors ------------------------------------------------------------
		Renderer::Submit([&](VkCommandBuffer cmdBuffer, uint32_t imageIndex) {
			// TODO: Update these descriptors only when there corresponding framebuffer is updated
			InvalidateViewportImGuiDescriptorSet(imageIndex);
		});

		// Retrieving the entity index from the mouse picking framebuffer
		// This is written before the rendering block...
		// to make sure that we access the buffer in the next frame after the rendering is done in the last one
		if (m_IsMousePickingBufferReady) {
			RenderCommand::WritePixelFromImageToBuffer(
				m_MousePickingBuffer->GetVulkanBuffer(),
				m_MousePickingRenderPass->GetSpecification().TargetFramebuffers[0]->GetColorAttachment(0)->GetVulkanImage(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, { m_MouseX, m_ViewportSize.y - m_MouseY - 1 }
			);

			m_MousePickingBuffer->MapMemory(sizeof(int32_t));
			int32_t* data = (int32_t*)m_MousePickingBuffer->GetMappedMemory();
			int32_t entityIndex = data[0];
			m_MousePickingBuffer->UnmapMemory();

			EditorContext::Get()->SelectedEntity =
				(entityIndex != -1) ? m_ActiveScene->GetRegistry()->GetEntityAtIndex(entityIndex) : FEntity::Null;
			// FBY_LOG("Selected Entity Index: {}", entityIndex);
			m_IsMousePickingBufferReady = false;
		}

		// bool attemptedToMoveCamera = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
		bool attemptedToSelect = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && m_DidViewportBegin && !m_IsAnyOverlayHovered
			&& m_IsViewportHovered && !m_IsCameraMoving && !m_IsGizmoActive && !m_IsGizmoHovered;

		if (attemptedToSelect) {
			auto [mx, my] = ImGui::GetMousePos();
			mx -= m_ViewportBounds[0].x;
			my -= m_ViewportBounds[0].y;
			glm::vec2 viewportSize = m_ViewportBounds[1] - m_ViewportBounds[0];
			my = viewportSize.y - my;
			m_MouseX = (int)mx;
			m_MouseY = (int)my;

			if (m_MouseX >= 0 && m_MouseY >= 0 && m_MouseX < (int)viewportSize.x && m_MouseY < (int)viewportSize.y) {
				FBY_PROFILE_SCOPE("Last Mouse Picking Pass");
				m_IsMousePickingBufferReady = true;

				auto framebuffer = m_MousePickingRenderPass->GetSpecification().TargetFramebuffers[0];
				if (framebuffer->GetSpecification().Width != m_ViewportSize.x
				    || framebuffer->GetSpecification().Height != m_ViewportSize.y)
					framebuffer->OnResize(m_ViewportSize.x, m_ViewportSize.y, m_MousePickingRenderPass->GetRenderPass());

				RenderCommand::SetViewport(0, 0, m_ViewportSize.x, m_ViewportSize.y);
				m_SceneRenderer->RenderSceneForMousePicking(
					m_ActiveScene, m_MousePickingRenderPass, m_MousePickingPipeline, m_MousePicking2DPipeline,
					glm::vec2(m_MouseX, (int)(m_ViewportSize.y - m_MouseY - 1))
				);
			}
		}

		if (m_ShouldOpenAnotherScene) {
			OpenScene(m_ScenePathToBeOpened);
			m_ShouldOpenAnotherScene = false;
			m_ScenePathToBeOpened = "";
			EditorContext::Get()->SelectedEntity = FEntity::Null;
		}
	}

	void EditorLayer::OnDestroy() {
		SaveUserSettings();

		EditorContext::Destroy();
		PhysicsManager::Shutdown();
		Renderer2D::Shutdown();

		// Set the active project as nullptr so that all it's resources like AssetManager are released
		Project::SetActive(nullptr);
	}

	void EditorLayer::OnUIRender() {
		ImGuizmo::BeginFrame();

		// The custom titlebar hosts the menus itself, otherwise they go in a regular menu bar,
		// except on macOS, where they are in the native menu bar
		if (!Application::Get().GetWindow().GetSpecification().NativeTitlebar) UI_Titlebar();
#ifndef FBY_PLATFORM_MACOS
		else
			UI_Menubar();
#endif
		auto& io = ImGui::GetIO();
		if (m_IsCameraMoving) io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
		else
			io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

		// Scrolling while flying the camera changes its speed. All events are blocked while flying, so the scroll is read
		// from ImGui, which still collects it while ignoring the mouse.
		if (m_IsCameraMoving && io.MouseWheel != 0.0f) m_ActiveCameraController.ScaleMoveSpeed(io.MouseWheel);

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
		ImGui::PushStyleVar(
			ImGuiStyleVar_WindowMinSize,
			ImVec2(8.0f * s_OverlayButtonSize.x + 4.0f * s_OverlayPadding, 2 * s_OverlayButtonSize.y)
		);
		m_DidViewportBegin = ImGui::Begin("Viewport");
		ImGui::PopStyleVar(2);

		ImVec2 viewportMinRegion = ImGui::GetWindowContentRegionMin();
		ImVec2 viewportMaxRegion = ImGui::GetWindowContentRegionMax();
		ImVec2 viewportOffset = ImGui::GetWindowPos();
		m_ViewportBounds[0] = { viewportMinRegion.x + viewportOffset.x, viewportMinRegion.y + viewportOffset.y };
		m_ViewportBounds[1] = { viewportMaxRegion.x + viewportOffset.x, viewportMaxRegion.y + viewportOffset.y };

		ImVec2 viewportPanelSize = ImGui::GetContentRegionAvail();
		if (m_ViewportSize.x != viewportPanelSize.x || m_ViewportSize.y != viewportPanelSize.y)
			m_HasViewportSizeChanged = true;

		const ImVec2 displayFramebufferScale = ImGui::GetIO().DisplayFramebufferScale;
		m_ViewportSize = { viewportPanelSize.x, viewportPanelSize.y };
		m_RenderViewportSize = { viewportPanelSize.x * displayFramebufferScale.x,
			                     viewportPanelSize.y * displayFramebufferScale.y };

		m_IsViewportHovered = ImGui::IsWindowHovered();
		// For the Camera Input if other windows are focused but the user right clicks this window then set focus for
		// the camera to continue moving without affecting other windows
		if (m_IsViewportHovered && ImGui::IsMouseDown(ImGuiMouseButton_Right)) ImGui::SetWindowFocus();
		m_IsViewportFocused = ImGui::IsWindowFocused();

		Application::Get().ImGuiLayerBlockEvents(!m_IsViewportFocused && !m_SceneHierarchyPanel->IsFocused());

		uint32_t imageIndex = VulkanContext::GetCurrentWindow()->GetImageIndex();

		ImGui::Image(
			reinterpret_cast<ImTextureID>(m_ViewportDescriptorSets[imageIndex]), ImVec2{ m_ViewportSize.x, m_ViewportSize.y }
		);

		// Scene File Drop Target
		if (ImGui::BeginDragDropTarget() && m_EditorState == EditorState::Edit) {
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("FBY_CONTENT_BROWSER_ITEM")) {
				const char* path = (const char*)payload->Data;
				std::filesystem::path filePath{ path };
				const std::string& ext = filePath.extension().string();

				FBY_LOG("Payload recieved: {}, with extension {}", path, ext);

				if (std::filesystem::exists(filePath) && std::filesystem::is_regular_file(filePath)) {
					if (Utils::GetAssetTypeFromFileExtension(ext) == AssetType::Scene) {
						m_ShouldOpenAnotherScene = true;
						m_ScenePathToBeOpened = filePath.string();
					} else if (Utils::GetAssetTypeFromFileExtension(ext) == AssetType::StaticMesh) {
						const AssetHandle handle = AssetManager::As<EditorAssetManager>()->ImportAsset(filePath);
						if (!handle) m_LogPanel->AddError("Failed to load asset: {}", filePath);

						const FEntity entity =
							m_ActiveScene->CreateEntityWithTagTransformAndParent(filePath.stem().string(), FEntity::Null);

						constexpr float distance = 5.0f;
						auto& transform = m_ActiveScene->GetRegistry()->GetComponent<TransformComponent>(entity);
						transform.Translation =
							m_ActiveCameraController.GetPosition() + m_ActiveCameraController.GetDirection() * distance;

						m_ActiveScene->GetRegistry()->EmplaceComponent<MeshComponent>(entity, handle);

						EditorContext::Get()->SelectedEntity = entity;
					} else {
						m_LogPanel->AddError(
							"Incompatible file (not a scene or mesh source) dropped onto viewport: {}", path
						);
					}
				} else {
					m_LogPanel->AddError("Bad file dropped onto viewport: {}", path);
				}
			}
			ImGui::EndDragDropTarget();
		}

		UI_GizmoControls();

		ImVec2 workPos = ImGui::GetWindowContentRegionMin();
		workPos.x += ImGui::GetWindowPos().x;
		workPos.y += ImGui::GetWindowPos().y;
		ImVec2 workSize = ImGui::GetWindowSize();
		ImGui::End();

		m_SceneHierarchyPanel->OnUIRender();

		m_IsAnyOverlayHovered = false;

		UI_GizmoModeOverlay(workPos);
		UI_ToolbarOverlay(workPos, workSize);
		UI_ViewportSettingsOverlay(workPos, workSize);
		UI_CameraSpeedOverlay();

#if 0
		UI_BottomPanel();
#else
		m_ContentBrowserPanel->OnUIRender();
		UI_RendererSettings();
		m_AssetRegistryPanel->OnUIRender();
		m_LogPanel->OnUIRender();
#endif
	}

	void EditorLayer::InvalidateViewportImGuiDescriptorSet(uint32_t index) const {
		// ImGui's Vulkan backend uses sampled images with its own sampler, so no sampler is written here
		VkDescriptorImageInfo desc_image[1] = {};
		desc_image[0].imageView = m_SceneRenderer->GetGeometryPassOutputImageView(index);
		desc_image[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkWriteDescriptorSet write_desc[1] = {};
		write_desc[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write_desc[0].dstSet = m_ViewportDescriptorSets[index];
		write_desc[0].descriptorCount = 1;
		write_desc[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		write_desc[0].pImageInfo = desc_image;
		vkUpdateDescriptorSets(VulkanContext::GetCurrentDevice()->GetVulkanDevice(), 1, write_desc, 0, nullptr);
	}

	void EditorLayer::OnEvent(Event& e) {
		switch (e.GetType()) {
			case EventType::MouseButtonPressed:
				this->OnMouseButtonPressedEvent(*(MouseButtonPressedEvent*)(&e));
				break;
			case EventType::KeyPressed:
				this->OnKeyPressedEvent(*(KeyPressedEvent*)(&e));
				break;
			case EventType::MouseScrolled:
				this->OnMouseScrolledEvent(*(MouseScrollEvent*)(&e));
				break;
			case EventType::None:
				break;
			default:
				break;
		}

		if (m_DidViewportBegin && m_IsViewportHovered) m_ActiveCameraController.OnEvent(e);
	}

	void EditorLayer::OnKeyPressedEvent(KeyPressedEvent& e) {
		bool ctrl_or_cmd = Input::IsKeyPressed(KeyCode::LeftSuper) || Input::IsKeyPressed(KeyCode::RightSuper);
		bool shift = Input::IsKeyPressed(KeyCode::LeftShift) || Input::IsKeyPressed(KeyCode::RightShift);
		switch (e.Key) {
			case KeyCode::D:
				// Duplicate Entity
				if (ctrl_or_cmd && m_EditorState == EditorState::Edit) {
					const auto selectionContext = EditorContext::Get()->SelectedEntity;
					if (selectionContext != FEntity::Null) {
						const auto duplicateEntity = m_ActiveScene->DuplicateEntity(selectionContext);
						EditorContext::Get()->SelectedEntity = duplicateEntity;
					}
				}
				break;
			case KeyCode::O:
				if (ctrl_or_cmd) {
#ifndef FBY_PLATFORM_MACOS
					// m_ShouldOpenAnotherScene = true;
					// m_ScenePathToBeOpened = platform::OpenFile("Flameberry Scene File (*.berry)\0.berry\0");
					OpenScene();
#endif
				}
				break;
			case KeyCode::S:
				if (ctrl_or_cmd) {
#ifndef FBY_PLATFORM_MACOS
					if (shift) SaveSceneAs();
					else
						SaveScene();
#endif
				}
				break;
			case KeyCode::Q:
				if (!m_IsGizmoActive) m_GizmoType = -1;
				break;
			case KeyCode::W:
				if (!m_IsGizmoActive) m_GizmoType = ImGuizmo::OPERATION::TRANSLATE;
				break;
			case KeyCode::E:
				if (!m_IsGizmoActive) m_GizmoType = ImGuizmo::OPERATION::ROTATE;
				break;
			case KeyCode::R:
				if (!m_IsGizmoActive) m_GizmoType = ImGuizmo::OPERATION::SCALE;
				break;
			case KeyCode::G:
				if (ctrl_or_cmd) m_EnableGrid = !m_EnableGrid;
				break;
			case KeyCode::F: {
				// Frame the entity, i.e., focus the editor camera on the selected entity
				const FEntity selectedEntity = EditorContext::Get()->SelectedEntity;
				if (selectedEntity != FEntity::Null) {
					// This branch is for entities that have a mesh component
					// .. they need to be focused such that the entire mesh is in view of the camera
					// i.e., the AABB of the mesh shall fit in the camera
					if (m_ActiveScene->GetRegistry()->HasComponent<MeshComponent>(selectedEntity)) {
						const auto& [transform, mesh] =
							m_ActiveScene->GetRegistry()->GetComponent<TransformComponent, MeshComponent>(selectedEntity);
						if (Ref<StaticMesh> staticMesh = AssetManager::GetAsset<StaticMesh>(mesh.MeshHandle))
							m_ActiveCameraController.FrameEntity(transform, staticMesh->GetAABB());
					}
					// This branch is for entities that don't have a mesh component, viz., camera, lights etc.
					// they can be focused in a way that the camera reaches a fixed distance away from them
					else if (m_ActiveScene->GetRegistry()->HasComponent<TransformComponent>(selectedEntity)) {
						const auto& transform =
							m_ActiveScene->GetRegistry()->GetComponent<TransformComponent>(selectedEntity);
						m_ActiveCameraController.FrameEntity(transform);
					}
				}
				break;
			}
			case KeyCode::Backspace:
				if (ctrl_or_cmd) {
					const auto entity = EditorContext::Get()->SelectedEntity;
					if (entity != FEntity::Null) {
						m_ActiveScene->DestroyEntityTree(entity);
						EditorContext::Get()->SelectedEntity = FEntity::Null;
					}
				}
				break;
			case KeyCode::Escape:
				EditorContext::Get()->SelectedEntity = FEntity::Null;
				break;
			default:
				break;
		}
	}

	void EditorLayer::OnMouseButtonPressedEvent(MouseButtonPressedEvent& e) {
		switch (e.KeyCode) {
			case GLFW_MOUSE_BUTTON_LEFT:
				break;
		}
	}

	void EditorLayer::OnMouseScrolledEvent(MouseScrollEvent& e) {}

	void EditorLayer::OpenProject() {
		std::string path = Platform::OpenFile("Flameberry Project File (*.fbproj)\0.fbproj\0");
		if (!path.empty()) OpenProject(path);
	}

	void EditorLayer::OpenProject(const std::string& path) {
		// 1. Unload Assets
		// 2. Unload App Assembly
		// 3. Load Project
		// 4. Load App Assembly
		FBY_ASSERT(0, "Not Implemented Yet!");
	}

	void EditorLayer::SaveScene() {
		if (!m_EditorScenePath.empty()) {
			SceneSerializer::SerializeSceneToFile(m_EditorScenePath.c_str(), m_ActiveScene);
			m_LogPanel->AddInfo("Saved scene");
		} else
			SaveSceneAs();
	}

	void EditorLayer::SaveSceneAs() {
		std::string savePath = Platform::SaveFile("Flameberry Scene File (*.berry)\0.berry\0");
		if (savePath != "") {
			SceneSerializer::SerializeSceneToFile(savePath.c_str(), m_ActiveScene);
			m_EditorScenePath = savePath;
			FBY_LOG("Scene saved to path: {}", savePath);
			m_LogPanel->AddInfo("Saved scene to file: {}", savePath);
			return;
		}
		FBY_ERROR("Failed to save scene!");
	}

	void EditorLayer::OpenScene(AssetHandle handle) {
		if (Ref<Scene> sceneAsset = AssetManager::GetAsset<Scene>(handle)) {
			SetActiveScene(sceneAsset);

			m_EditorScenePath = AssetManager::As<EditorAssetManager>()->GetAssetMetadata(handle).FilePath;
			m_ActiveScene->OnViewportResize(m_ViewportSize);

			FBY_INFO("Loaded Scene: {}", m_EditorScenePath);
			m_LogPanel->AddInfo("Loaded scene: {}", m_EditorScenePath);
		}
	}

	void EditorLayer::OpenScene(const std::string& path) {
		if (path.empty()) {
			FBY_ERROR("Failed to load scene: path provided is null!");
			return;
		}

		// SceneSerializer::DeserializeIntoExistingScene(path.c_str(), m_ActiveScene);
		AssetHandle sceneHandle = AssetManager::As<EditorAssetManager>()->ImportAsset(path);

		OpenScene(sceneHandle);
	}

	void EditorLayer::OpenScene() {
		std::string sceneToBeLoaded = Platform::OpenFile("Flameberry Scene File (*.berry)\0.berry\0");
		OpenScene(sceneToBeLoaded);
	}

	void EditorLayer::NewScene() {
		SetActiveScene(CreateRef<Scene>());
		m_EditorScenePath = "";

		if (m_EditorState == EditorState::Play) m_ActiveSceneBackUpCopy = nullptr;

		m_LogPanel->AddInfo("Created new scene");
	}

	void EditorLayer::SetActiveScene(const Ref<Scene>& scene) {
		m_ActiveScene = scene;
		m_SceneHierarchyPanel->SetContext(m_ActiveScene);
		EditorContext::Get()->SelectedEntity = FEntity::Null;
	}

	void EditorLayer::LoadUserSettings() {
		if (!std::filesystem::exists(s_UserSettingsPath)) return;

		YAML::Node root;
		try {
			root = YAML::LoadFile(s_UserSettingsPath);
		} catch (const YAML::Exception& e) {
			FBY_WARN("Failed to load the editor settings, using the defaults: {}", e.what());
			return;
		}

		// Every setting falls back to its default, so that settings added later don't break older files
		m_ActiveCameraController.SetMoveSpeed(root["CameraSpeed"].as<float>(m_ActiveCameraController.GetMoveSpeed()));

		if (const YAML::Node gizmo = root["Gizmo"]) {
			auto& settings = m_GizmoSettings;
			settings.WorldSpace = gizmo["WorldSpace"].as<bool>(settings.WorldSpace);
			settings.Snap = gizmo["Snap"].as<bool>(settings.Snap);
			settings.TranslateSnap = gizmo["TranslateSnap"].as<float>(settings.TranslateSnap);
			settings.RotateSnap = gizmo["RotateSnap"].as<float>(settings.RotateSnap);
			settings.ScaleSnap = gizmo["ScaleSnap"].as<float>(settings.ScaleSnap);
		}

		if (const YAML::Node panels = root["OpenPanels"]) {
			const auto loadPanel = [&panels](const char* key, auto& panel) {
				panel.SetOpen(panels[key].as<bool>(panel.IsOpen()));
			};
			loadPanel("SceneHierarchy", *m_SceneHierarchyPanel);
			loadPanel("Inspector", *m_SceneHierarchyPanel->GetInspectorPanel());
			loadPanel("ContentBrowser", *m_ContentBrowserPanel);
			m_IsRendererPanelOpen = panels["Renderer"].as<bool>(m_IsRendererPanelOpen);
			loadPanel("AssetRegistry", *m_AssetRegistryPanel);
			loadPanel("Logs", *m_LogPanel);
		}
	}

	void EditorLayer::SaveUserSettings() const {
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "CameraSpeed" << YAML::Value << m_ActiveCameraController.GetMoveSpeed();

		out << YAML::Key << "Gizmo" << YAML::Value << YAML::BeginMap;
		out << YAML::Key << "WorldSpace" << YAML::Value << m_GizmoSettings.WorldSpace;
		out << YAML::Key << "Snap" << YAML::Value << m_GizmoSettings.Snap;
		out << YAML::Key << "TranslateSnap" << YAML::Value << m_GizmoSettings.TranslateSnap;
		out << YAML::Key << "RotateSnap" << YAML::Value << m_GizmoSettings.RotateSnap;
		out << YAML::Key << "ScaleSnap" << YAML::Value << m_GizmoSettings.ScaleSnap;
		out << YAML::EndMap;

		out << YAML::Key << "OpenPanels" << YAML::Value << YAML::BeginMap;
		out << YAML::Key << "SceneHierarchy" << YAML::Value << m_SceneHierarchyPanel->IsOpen();
		out << YAML::Key << "Inspector" << YAML::Value << m_SceneHierarchyPanel->GetInspectorPanel()->IsOpen();
		out << YAML::Key << "ContentBrowser" << YAML::Value << m_ContentBrowserPanel->IsOpen();
		out << YAML::Key << "Renderer" << YAML::Value << m_IsRendererPanelOpen;
		out << YAML::Key << "AssetRegistry" << YAML::Value << m_AssetRegistryPanel->IsOpen();
		out << YAML::Key << "Logs" << YAML::Value << m_LogPanel->IsOpen();
		out << YAML::EndMap;

		out << YAML::EndMap;

		std::ofstream fout(s_UserSettingsPath);
		fout << out.c_str();
	}

	void EditorLayer::UI_Menubar() {
		// Main Menu
		if (ImGui::BeginMainMenuBar()) {
			UI_MenubarMenus();
			ImGui::EndMainMenuBar();
		}
	}

	void EditorLayer::UI_MenubarMenus() {
#ifdef FBY_PLATFORM_MACOS
	#define FBY_MENU_SHORTCUT(keys) "Cmd+" keys
#else
	#define FBY_MENU_SHORTCUT(keys) "Ctrl+" keys
#endif
		if (ImGui::BeginMenu("File")) {
			if (ImGui::MenuItem("New Scene", FBY_MENU_SHORTCUT("N"))) NewScene();
			if (ImGui::MenuItem("Open Scene...", FBY_MENU_SHORTCUT("O"))) OpenScene();
			ImGui::Separator();
			if (ImGui::MenuItem("Save Scene", FBY_MENU_SHORTCUT("S"))) SaveScene();
			if (ImGui::MenuItem("Save Scene As...", FBY_MENU_SHORTCUT("Shift+S"))) SaveSceneAs();
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Edit")) ImGui::EndMenu();
		if (ImGui::BeginMenu("View")) {
			// The viewport is always open, and the material editor opens with the material it edits
			const Ref<InspectorPanel>& inspectorPanel = m_SceneHierarchyPanel->GetInspectorPanel();
			const auto panelMenuItem = [](const char* label, auto& panel) {
				if (bool open = panel.IsOpen(); ImGui::MenuItem(label, nullptr, &open)) panel.SetOpen(open);
			};
			panelMenuItem("Scene Hierarchy", *m_SceneHierarchyPanel);
			panelMenuItem("Inspector", *inspectorPanel);
			panelMenuItem("Content Browser", *m_ContentBrowserPanel);
			ImGui::MenuItem("Renderer", nullptr, &m_IsRendererPanelOpen);
			panelMenuItem("Asset Registry", *m_AssetRegistryPanel);
			panelMenuItem("Logs", *m_LogPanel);
			ImGui::Separator();
			if (ImGui::MenuItem("Reset Layout")) {
				// The default layout has every panel
				m_SceneHierarchyPanel->SetOpen(true);
				inspectorPanel->SetOpen(true);
				m_ContentBrowserPanel->SetOpen(true);
				m_IsRendererPanelOpen = true;
				m_AssetRegistryPanel->SetOpen(true);
				m_LogPanel->SetOpen(true);
				Application::Get().ImGuiLayerResetLayout();
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Build")) ImGui::EndMenu();
		if (ImGui::BeginMenu("Runtime")) ImGui::EndMenu();
		if (ImGui::BeginMenu("Project")) ImGui::EndMenu();
		if (ImGui::BeginMenu("Help")) ImGui::EndMenu();
#undef FBY_MENU_SHORTCUT
	}

	void EditorLayer::UI_Toolbar() {
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 2));
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

		ImGui::PushStyleColor(ImGuiCol_Button, 0x0);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, Theme::WindowBg);

		ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
			| ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollWithMouse
			| ImGuiWindowFlags_NoScrollbar;

		ImGuiWindowClass windowClass;
		windowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
		ImGui::SetNextWindowClass(&windowClass);

		ImGui::Begin("##Toolbar", nullptr, windowFlags);
		float buttonSize = ImGui::GetContentRegionAvail().y - 8.0f;

		// Center the buttons
		ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x * 0.5f - 2.0f * buttonSize);
		ImGui::SetCursorPosY(4.0f);

		switch (m_EditorState) {
			case EditorState::Edit:
				ImGui::ImageButton(
					"ScenePlayButton", reinterpret_cast<ImTextureID>(m_PlayAndStopIcon->CreateOrGetImGuiDescriptorSet()),
					ImVec2(buttonSize, buttonSize), ImVec2(0, 0), ImVec2(0.5f, 1.0f)
				);
				break;
			case EditorState::Play:
				ImGui::ImageButton(
					"ScenePlayButton", reinterpret_cast<ImTextureID>(m_PlayAndStopIcon->CreateOrGetImGuiDescriptorSet()),
					ImVec2(buttonSize, buttonSize), ImVec2(0, 0), ImVec2(0.5f, 1.0f), ImVec4(0, 0, 0, 0), Theme::AccentColor
				);
				break;
			default:
				FBY_UNREACHABLE();
		}

		if (ImGui::IsItemClicked() && m_EditorState == EditorState::Edit) OnScenePlay();

		ImGui::SameLine();

		switch (m_EditorState) {
			case EditorState::Edit:
				ImGui::ImageButton(
					"SceneStopButton", reinterpret_cast<ImTextureID>(m_PlayAndStopIcon->CreateOrGetImGuiDescriptorSet()),
					ImVec2(buttonSize, buttonSize), ImVec2(0.5f, 0.0f), ImVec2(1.0f, 1.0f)
				);
				break;
			case EditorState::Play:
				ImGui::ImageButton(
					"SceneStopButton", reinterpret_cast<ImTextureID>(m_PlayAndStopIcon->CreateOrGetImGuiDescriptorSet()),
					ImVec2(buttonSize, buttonSize), ImVec2(0.5f, 0.0f), ImVec2(1.0f, 1.0f), ImVec4(0, 0, 0, 0),
					ImVec4(1, 0, 0, 1)
				);
				break;
			default:
				FBY_UNREACHABLE();
		}

		if (ImGui::IsItemClicked() && m_EditorState == EditorState::Play) OnSceneEdit();

		ImGui::End();

		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(2);
	}

	void EditorLayer::UI_GizmoControls() {
		m_IsGizmoHovered = false, m_IsGizmoActive = false;
		if (const auto selectedEntity = EditorContext::Get()->SelectedEntity;
		    selectedEntity != FEntity::Null && m_GizmoType != -1 && m_EditorState == EditorState::Edit) {
			glm::mat4 projectionMatrix = m_ActiveCameraController.GetCamera().GetProjectionMatrix();
			projectionMatrix[1][1] *= -1;
			glm::mat4 viewMatrix = m_ActiveCameraController.GetCamera().GetViewMatrix();

			auto& style = ImGuizmo::GetStyle();
			style.Colors[ImGuizmo::COLOR::DIRECTION_X] = ImGui::ColorConvertU32ToFloat4(0xFF715ED8);
			style.Colors[ImGuizmo::COLOR::DIRECTION_Y] = ImGui::ColorConvertU32ToFloat4(0xFF25AA25);
			style.Colors[ImGuizmo::COLOR::DIRECTION_Z] = ImGui::ColorConvertU32ToFloat4(0xFFCC532C);
			style.Colors[ImGuizmo::COLOR::SELECTION] = ImGui::ColorConvertU32ToFloat4(0xFF20AACC);

			ImGuizmo::SetOrthographic(false);
			ImGuizmo::SetDrawlist();
			ImGuizmo::SetGizmoSizeClipSpace(0.155f);

			float windowWidth = (float)ImGui::GetWindowWidth();
			float windowHeight = (float)ImGui::GetWindowHeight();
			ImGuizmo::SetRect(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y, windowWidth, windowHeight);

			auto& transformComp = m_ActiveScene->GetRegistry()->GetComponent<TransformComponent>(selectedEntity);
			glm::mat4 globalTransform = transformComp.GlobalTransform;

			// Holding Ctrl inverts snapping for the drag
			const bool isCtrlDown = Input::IsKeyPressed(KeyCode::LeftControl) || Input::IsKeyPressed(KeyCode::RightControl);
			const bool snap = m_GizmoSettings.Snap != isCtrlDown;

			float snapValue = m_GizmoSettings.TranslateSnap;
			if (m_GizmoType == ImGuizmo::OPERATION::ROTATE) snapValue = m_GizmoSettings.RotateSnap;
			else if (m_GizmoType == ImGuizmo::OPERATION::SCALE)
				snapValue = m_GizmoSettings.ScaleSnap;

			float snapValues[3] = { snapValue, snapValue, snapValue };

			ImGuizmo::Manipulate(
				glm::value_ptr(viewMatrix), glm::value_ptr(projectionMatrix), (ImGuizmo::OPERATION)m_GizmoType,
				m_GizmoSettings.WorldSpace ? ImGuizmo::WORLD : ImGuizmo::LOCAL, glm::value_ptr(globalTransform), nullptr,
				snap ? snapValues : nullptr
			);

			m_IsGizmoHovered = ImGuizmo::IsOver();

			if ((m_IsGizmoActive = ImGuizmo::IsUsing())) {
				m_IsGizmoActive = true;

				glm::vec3 translation, rotation, scale;

				if (const FEntity parentEntity =
				        m_ActiveScene->GetRegistry()->GetComponent<RelationshipComponent>(selectedEntity).Parent;
				    auto* parentTransform =
				        m_ActiveScene->GetRegistry()->TryGetComponent<TransformComponent>(parentEntity)) {
					const glm::mat4 updatedLocalTransform = glm::inverse(parentTransform->GlobalTransform) * globalTransform;
					Math::DecomposeTransform(updatedLocalTransform, translation, rotation, scale);
				} else {
					Math::DecomposeTransform(globalTransform, translation, rotation, scale);
				}

				transformComp.Translation = translation;
				transformComp.Rotation = rotation;
				transformComp.Scale = scale;
				transformComp.DirtyFlag = true;
			}
		}
	}

	bool EditorLayer::UI_OverlayIconButton(const char* strId, const char* icon, std::optional<ImVec4> color) {
		const bool clicked = ImGui::Button(strId, s_OverlayButtonSize + ImGui::GetStyle().FramePadding * 2.0f);

		// The icon is centered on the square it's designed in, which is the same for every icon, so that they all line up.
		// With the icon font by itself, that square is the size of the icon as text. Centering on the glyph's bounds
		// instead left smaller icons high, as the bounds of these glyphs always reach down to the baseline.
		// It's drawn by hand, as a button label larger than the button's padded area isn't centered.
		ImGui::PushFont(ImGuiLayer::GetIconFont(), s_OverlayIconSize);
		const ImVec2 position = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax() - ImGui::CalcTextSize(icon)) * 0.5f;
		// Through GetColorU32(), the icon fades along with the button when disabled
		const ImU32 iconColor = ImGui::GetColorU32(color.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text)));
		ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), position, iconColor, icon);
		ImGui::PopFont();

		return clicked;
	}

	void EditorLayer::UI_GizmoModeOverlay(const ImVec2& workPos) {
		ImVec2 window_pos;
		window_pos.x = workPos.x + s_OverlayPadding;
		window_pos.y = workPos.y + s_OverlayPadding;

		UI_Overlay("##GizmoOverlay", window_pos, [=, this]() {
			const auto gizmoModeButton = [this](const char* strId, const char* icon, int gizmoType) {
				const auto color = m_GizmoType == gizmoType ? std::optional(Theme::AccentColor) : std::nullopt;
				if (UI_OverlayIconButton(strId, icon, color)) {
					m_GizmoType = gizmoType;
					ImGui::SetWindowFocus("Viewport");
				}
			};
			gizmoModeButton("##SelectModeButton", ICON_LC_MOUSE_POINTER_2, -1);
			ImGui::SameLine();
			gizmoModeButton("##TranslateModeButton", ICON_LC_MOVE, ImGuizmo::OPERATION::TRANSLATE);
			ImGui::SameLine();
			gizmoModeButton("##RotateModeButton", ICON_LC_ROTATE_3D, ImGuizmo::OPERATION::ROTATE);
			ImGui::SameLine();
			gizmoModeButton("##ScaleModeButton", ICON_LC_SCALE_3D, ImGuizmo::OPERATION::SCALE);

			// A divider between the tools and the gizmo's settings, in the middle of the gap between them
			ImGui::SameLine(0.0f, s_OverlayPadding);
			{
				const ImVec2 cursor = ImGui::GetCursorScreenPos();
				const float x = IM_ROUND(cursor.x - s_OverlayPadding * 0.5f);
				const float buttonHeight = s_OverlayButtonSize.y + ImGui::GetStyle().FramePadding.y * 2.0f;
				// Faded text color, as it shows on any background the translucent overlay is over
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(x, cursor.y + buttonHeight * 0.25f), ImVec2(x, cursor.y + buttonHeight * 0.75f),
					ImGui::GetColorU32(ImGuiCol_Text, 0.3f)
				);
			}
			if (UI_OverlayIconButton("##GizmoSpace", m_GizmoSettings.WorldSpace ? ICON_LC_GLOBE : ICON_LC_BOX))
				m_GizmoSettings.WorldSpace = !m_GizmoSettings.WorldSpace;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(
					m_GizmoSettings.WorldSpace ? "World space (click for local)" : "Local space (click for world)"
				);

			ImGui::SameLine();
			const auto snapColor = m_GizmoSettings.Snap ? std::optional(Theme::AccentColor) : std::nullopt;
			if (UI_OverlayIconButton("##GizmoSnap", ICON_LC_MAGNET, snapColor)) m_GizmoSettings.Snap = !m_GizmoSettings.Snap;
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Snapping (hold Ctrl while dragging to invert it)");

			ImGui::SameLine();
			if (UI_OverlayIconButton("##GizmoSnapSettings", ICON_LC_CHEVRON_DOWN))
				ImGui::OpenPopup("##GizmoSnapSettingsPopup");
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Snap settings");

			if (ImGui::BeginPopup("##GizmoSnapSettingsPopup")) {
				{
					// The overlay removes the spacing between its buttons. This is scoped so that it's popped before
					// EndPopup(), as ImGui requires every window to pop what it pushed.
					UI::ScopedStyleVariable itemSpacing(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));

					ImGui::Checkbox("Snap", &m_GizmoSettings.Snap);
					ImGui::PushItemWidth(100.0f);
					ImGui::DragFloat("Translate", &m_GizmoSettings.TranslateSnap, 0.01f, 0.001f, 100.0f, "%.3f");
					ImGui::DragFloat("Rotate", &m_GizmoSettings.RotateSnap, 0.5f, 0.1f, 180.0f, "%.1f\u00B0");
					ImGui::DragFloat("Scale", &m_GizmoSettings.ScaleSnap, 0.01f, 0.001f, 10.0f, "%.3f");
					ImGui::PopItemWidth();
				}
				ImGui::EndPopup();
			}
		});
	}

	void EditorLayer::UI_ToolbarOverlay(const ImVec2& workPos, const ImVec2& workSize) {
		ImVec2 window_pos;
		window_pos.y = workPos.y + s_OverlayPadding;
		switch (m_EditorState) {
			case EditorState::Edit:
				window_pos.x = workPos.x + workSize.x / 2.0f - 3.0f * s_OverlayButtonSize.x;
				break;
			default:
				window_pos.x = workPos.x + workSize.x / 2.0f - 2.5f * s_OverlayButtonSize.x;
				break;
		}

		UI_Overlay("##ToolbarOverlay", window_pos, [=, this]() {
			switch (m_EditorState) {
				case EditorState::Edit: {
					if (UI_OverlayIconButton("##ScenePlayButton", ICON_LC_PLAY)) OnScenePlay();
					ImGui::SameLine();
					if (UI_OverlayIconButton("##SceneSimulateButton", ICON_LC_ATOM)) OnSceneSimulate();
					break;
				}
				case EditorState::Play:
				case EditorState::Simulate: {
					// Pauses the scene while it runs, and resumes it while it's paused
					const bool isPaused = m_ActiveScene->IsRuntimePaused();
					const char* resumeIcon = m_EditorState == EditorState::Play ? ICON_LC_PLAY : ICON_LC_ATOM;
					if (UI_OverlayIconButton(
							"##ScenePauseButton", isPaused ? resumeIcon : ICON_LC_PAUSE, Theme::AccentColor
						))
						m_ActiveScene->SetRuntimePaused(!isPaused);
					break;
				}
			}

			ImGui::SameLine();

			ImGui::BeginDisabled(!m_ActiveScene->IsRuntimePaused());
			if (UI_OverlayIconButton("##SceneStepButton", ICON_LC_STEP_FORWARD)) {
				m_ActiveScene->Step(1);
				FBY_LOG("Stepped 1 frame");
			}
			ImGui::EndDisabled();

			ImGui::SameLine();

			// Stopping is only possible while the scene runs
			const bool isRunning = m_EditorState != EditorState::Edit;
			ImGui::BeginDisabled(!isRunning);
			const auto stopColor = isRunning ? std::optional(ImVec4(1, 0, 0, 1)) : std::nullopt;
			if (UI_OverlayIconButton("##SceneStopButton", ICON_LC_SQUARE, stopColor)) OnSceneEdit();
			ImGui::EndDisabled();
		});
	}

	void EditorLayer::UI_ViewportSettingsOverlay(const ImVec2& workPos, const ImVec2& workSize) {
		// Anchored by its top right corner, so that it stays against the right edge whatever its width
		const ImVec2 topRight(workPos.x + workSize.x - s_OverlayPadding, workPos.y + s_OverlayPadding);

		UI_Overlay(
			"##ViewportSettingsOverlay", topRight,
			[=, this]() {
				const auto gridColor = m_EnableGrid ? std::optional(Theme::AccentColor) : std::nullopt;
				if (UI_OverlayIconButton("##DisplayGridButton", ICON_LC_GRID_3X3, gridColor)) m_EnableGrid = !m_EnableGrid;
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("Display grid (Cmd+G)");

				ImGui::SameLine();
				if (UI_OverlayIconButton("##ViewportSettingsButton", ICON_LC_SETTINGS))
					ImGui::OpenPopup("##ViewportSettingsPopup");

				if (ImGui::BeginPopup("##ViewportSettingsPopup")) {
					{
						// The overlay removes the spacing between its buttons. This is scoped so that it's popped before
						// EndPopup(), as ImGui requires every window to pop what it pushed.
						UI::ScopedStyleVariable itemSpacing(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));

						float cameraSpeed = m_ActiveCameraController.GetMoveSpeed();
						ImGui::SetNextItemWidth(100.0f);
						if (ImGui::DragFloat(
								"Camera Speed", &cameraSpeed, 0.01f, EditorCameraController::MinMoveSpeed,
								EditorCameraController::MaxMoveSpeed, "%.2f", ImGuiSliderFlags_Logarithmic
							))
							m_ActiveCameraController.SetMoveSpeed(cameraSpeed);
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also changed by scrolling while flying the camera");
					}
					ImGui::EndPopup();
				}
			},
			ImVec2(1.0f, 0.0f)
		);
	}

	void EditorLayer::UI_CameraSpeedOverlay() {
		// Shown only while flying the camera, as that's when the speed is changed by scrolling
		if (!m_IsCameraMoving || !Input::IsMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT)) return;

		const ImVec2 bottomLeft(m_ViewportBounds[0].x + s_OverlayPadding, m_ViewportBounds[1].y - s_OverlayPadding);
		UI_Overlay(
			"##CameraSpeedOverlay", bottomLeft,
			[this]() {
				ImGui::Text(ICON_LC_GAUGE "  Camera Speed: %.2f", m_ActiveCameraController.GetMoveSpeed());
			},
			ImVec2(0.0f, 1.0f)
		);
	}

	void EditorLayer::UI_Titlebar() {
		const int titlebarHeight = Application::Get().GetWindow().GetSpecification().TitlebarHeight;
		const glm::vec4& color = Application::Get().GetWindow().GetSpecification().TitlebarGradientColor;
		// The titlebar is a menu bar, so widgets are laid out horizontally and are already vertically centered
		if (UI::BeginTitlebar(titlebarHeight, ImVec4(color.r, color.g, color.b, color.a))) {
			// Logo, drawn directly so that it can be centered vertically without moving the cursor,
			// which the rest of the widgets on the same line would otherwise follow
			constexpr float logoSize = 28.0f;
			const ImVec2 logoPos = { ImGui::GetCursorScreenPos().x,
				                     ImGui::GetWindowPos().y + (titlebarHeight - logoSize) * 0.5f };
			ImGui::GetWindowDrawList()->AddImage(
				m_FlameberryIcon->CreateOrGetImGuiDescriptorSet(), logoPos, logoPos + ImVec2(logoSize, logoSize)
			);
			ImGui::Dummy({ logoSize, 0.0f });

			UI_MenubarMenus();

			// Project name, aligned to the right end of the titlebar, unless the window is too narrow to fit it
			const auto& secondaryTitle = Application::Get().GetWindow().GetSpecification().SecondaryTitle;
			const float secondaryTitleX = ImGui::GetWindowWidth() - ImGui::CalcTextSize(secondaryTitle.c_str()).x - 12;
			if (secondaryTitleX > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(secondaryTitleX);
			ImGui::Text("%s", secondaryTitle.c_str());
		}
		UI::EndTitlebar();
	}

	void EditorLayer::UI_BottomPanel() {
		static bool toggleContentBrowser = true, toggleRendererSettings = true, toggleAssetRegistry = false;
		ImGuiViewportP* viewport = (ImGuiViewportP*)(void*)ImGui::GetMainViewport();

		ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollWithMouse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoScrollbar;

		float height = 2.5f * ImGui::GetFontSize();
		float paddingY = (height - ImGui::GetFontSize()) / 2.0f;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, paddingY));
		ImGui::PushStyleColor(ImGuiCol_MenuBarBg, Theme::WindowBg);
		bool begin = ImGui::BeginViewportSideBar("##MainStatusBar", viewport, ImGuiDir_Down, height, windowFlags);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(2);

		if (begin) {
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, paddingY));
			begin = ImGui::BeginMenuBar();
			ImGui::PopStyleVar();

			if (begin) {
				ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
				ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, -1.0f));

				ImGui::PushStyleColor(ImGuiCol_Button, Theme::DarkThemeColor);
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::DarkThemeColor);

				ImGui::SetCursorPosX(0.0f);

				if (ImGui::Button(ICON_LC_FOLDER_TREE "  Content Browser", ImVec2(0.0f, -1.0f)))
					toggleContentBrowser = !toggleContentBrowser;

				ImGui::SameLine();

				if (ImGui::Button(ICON_LC_SETTINGS "  Renderer Settings", ImVec2(0.0f, -1.0f)))
					toggleRendererSettings = !toggleRendererSettings;

				ImGui::SameLine();

				if (ImGui::Button(ICON_LC_NOTEBOOK_TEXT "  Asset Registry", ImVec2(0.0f, -1.0f)))
					toggleAssetRegistry = !toggleAssetRegistry;

				ImGui::PopStyleColor(2);
				ImGui::EndMenuBar();
			}
			ImGui::PopStyleVar(4);
		}
		ImGui::End();

		if (toggleContentBrowser) m_ContentBrowserPanel->OnUIRender();
		if (toggleRendererSettings) UI_RendererSettings();
		if (toggleAssetRegistry) m_AssetRegistryPanel->OnUIRender();

		m_LogPanel->OnUIRender();
	}

	void EditorLayer::UI_RendererSettings() {
		if (!m_IsRendererPanelOpen) return;

		ImGui::Begin("Renderer", &m_IsRendererPanelOpen);

		ImGui::PushStyleVar(ImGuiStyleVar_TabBarBorderSize, 1);
		ImGuiTabBarFlags tabBarFlags = ImGuiTabBarFlags_None;
		if (ImGui::BeginTabBar("Scene Renderer", tabBarFlags)) {
			UI::ScopedStyleVariable tabBorder(ImGuiStyleVar_TabBarBorderSize, 1);
			UI::ScopedStyleColor tabBg(ImGuiCol_Tab, ImVec4(0, 0, 0, 0));
			UI::ScopedStyleColor tabSelected(ImGuiCol_TabSelected, Theme::HeaderBg);
			UI::ScopedStyleColor tabDimmedSelected(ImGuiCol_TabDimmedSelected, Theme::HeaderBg);

			if (ImGui::BeginTabItem("Settings")) {
				constexpr ImGuiTreeNodeFlags collapsingHeaderFlags =
					ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_Framed;
				ImGui::PushFont(ImGuiLayer::GetSemiBoldFont(), 0.0f);
				const bool isSceneRendererOpen = ImGui::CollapsingHeader("Scene Renderer", collapsingHeaderFlags);
				ImGui::PopFont();
				if (isSceneRendererOpen) {
					if (UI::BeginKeyValueTable("##RendererSettings_Attributes", 0, 140.0f)) {
						auto& settings = m_SceneRenderer->GetRendererSettingsRef();

						FBY_UI_TABLE_ELEMENT(
							"Frustum Culling", ImGui::Checkbox("##Frustum_Culling", &settings.FrustumCulling)
						);
						FBY_UI_TABLE_ELEMENT(
							"Show Bounding Boxes", ImGui::Checkbox("##Show_Bounding_Boxes", &settings.ShowBoundingBoxes)
						);
						FBY_UI_TABLE_ELEMENT("Enable Shadows", ImGui::Checkbox("##Enable_Shadows", &settings.EnableShadows));
						FBY_UI_TABLE_ELEMENT("Show Cascades", ImGui::Checkbox("##Show_Cascades", &settings.ShowCascades));
						FBY_UI_TABLE_ELEMENT("Soft Shadows", ImGui::Checkbox("##SoftShadows", &settings.SoftShadows));
						FBY_UI_TABLE_ELEMENT(
							"Lambda Split",
							FBY_PUSH_WIDTH_MAX(
								ImGui::DragFloat("##Lambda_Split", &settings.CascadeLambdaSplit, 0.001f, 0.0f, 1.0f)
							)
						);
						FBY_UI_TABLE_ELEMENT(
							"Sky Reflections", ImGui::Checkbox("##Sky_Reflections", &settings.SkyReflections)
						);
						FBY_UI_TABLE_ELEMENT(
							"Gamma Correction",
							FBY_PUSH_WIDTH_MAX(
								ImGui::DragFloat(
									"##Gamma_Correction_Factor", &settings.GammaCorrectionFactor, 0.001f, 0.0f, 10.0f
								)
							)
						);
						FBY_UI_TABLE_ELEMENT(
							"Exposure", FBY_PUSH_WIDTH_MAX(ImGui::DragFloat("##Exposure", &settings.Exposure, 0.01f, 0.0f))
						);
						FBY_UI_TABLE_ELEMENT("Enable Bloom", ImGui::Checkbox("##EnableBloom", &settings.EnableBloom));
						FBY_UI_TABLE_ELEMENT(
							"Bloom Threshold",
							FBY_PUSH_WIDTH_MAX(
								ImGui::DragFloat("##BloomThreshold", &settings.BloomThreshold, 0.01f, 0.0f, 100.0f)
							)
						);
						FBY_UI_TABLE_ELEMENT(
							"Bloom Spread Scale",
							FBY_PUSH_WIDTH_MAX(
								ImGui::DragFloat("##BloomSpreadScale", &settings.BloomSpreadScale, 0.01f, 0.0f, 1000.0f)
							)
						);
						FBY_UI_TABLE_ELEMENT(
							"Bloom Knee",
							FBY_PUSH_WIDTH_MAX(ImGui::DragFloat("##BloomKnee", &settings.BloomKnee, 0.01f, 0.0f, 100.0f))
						);
						FBY_UI_TABLE_ELEMENT(
							"Grid Fading", FBY_PUSH_WIDTH_MAX(ImGui::Checkbox("##Grid_Fading", &settings.GridFading))
						);
						FBY_UI_TABLE_ELEMENT(
							"Grid Near",
							FBY_PUSH_WIDTH_MAX(
								ImGui::DragFloat("##Grid_Near", &settings.GridNear, 0.01f, 0.0f, settings.GridFar)
							)
						);
						FBY_UI_TABLE_ELEMENT(
							"Grid Far",
							FBY_PUSH_WIDTH_MAX(ImGui::DragFloat("##Grid_Far", &settings.GridFar, 0.01f, settings.GridNear))
						);

						UI::EndKeyValueTable();
					}
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Frame")) {
				ImGui::TextWrapped(
					"Application average %.3f ms/frame (%.1f FPS)", 1000.0f / ImGui::GetIO().Framerate,
					ImGui::GetIO().Framerate
				);
				FBY_DISPLAY_SCOPE_DETAILS_IMGUI();

				const auto& rendererFrameStats = Renderer::GetRendererFrameStats();
				// ImGui::Text("Mesh Count: %u", rendererFrameStats.MeshCount);
				// ImGui::Text("SubMesh Count: %u", rendererFrameStats.SubMeshCount);
				ImGui::Text("Bound Materials: %u", rendererFrameStats.BoundMaterials);
				ImGui::Text(
					"Vertex and IndexBuffer State Switches: %u", rendererFrameStats.VertexAndIndexBufferStateSwitches
				);
				// ImGui::Text("Mesh Draw Calls: %u", rendererFrameStats.DrawCallCount);
				// ImGui::Text("Indices: %u", rendererFrameStats.IndexCount);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::PopStyleVar();
		ImGui::End();
	}

	void EditorLayer::OnSceneEdit() {
		FBY_ASSERT(m_EditorState != EditorState::Edit);

		// Set the titlebar color based on scene state
		Application::Get().GetWindow().SetTitlebarGradient(
			{ Theme::TitlebarGreenColor.x, Theme::TitlebarGreenColor.y, Theme::TitlebarGreenColor.z,
		      Theme::TitlebarGreenColor.w }
		);

		switch (m_EditorState) {
			case EditorState::Play:
				m_ActiveScene->OnStopRuntime();
				m_LogPanel->AddInfo("Stopped playing scene.");
				break;
			case EditorState::Simulate:
				m_ActiveScene->OnStopSimulation();
				m_LogPanel->AddInfo("Stopped simulation.");
				break;
			default:
				FBY_UNREACHABLE();
		}

		// Delete the m_RuntimeScene
		std::swap(m_ActiveScene, m_ActiveSceneBackUpCopy);
		m_SceneHierarchyPanel->SetContext(m_ActiveScene);
		m_ActiveSceneBackUpCopy = nullptr;

		m_EditorState = EditorState::Edit;
	}

	void EditorLayer::OnScenePlay() {
		// Set the titlebar color based on scene state
		Application::Get().GetWindow().SetTitlebarGradient(
			{ Theme::TitlebarRedColor.x, Theme::TitlebarRedColor.y, Theme::TitlebarRedColor.z, Theme::TitlebarRedColor.w }
		);

		std::swap(m_ActiveScene, m_ActiveSceneBackUpCopy);
		// Copy m_ActiveSceneBackUpCopy to m_ActiveScene
		m_ActiveScene = CreateRef<Scene>(m_ActiveSceneBackUpCopy);
		m_SceneHierarchyPanel->SetContext(m_ActiveScene);

		// This fixes any aspect ratio bugs that happen when viewport is resized during EditorState::Play
		m_ActiveScene->OnViewportResize(m_ViewportSize);
		m_ActiveScene->OnStartRuntime();

		m_EditorState = EditorState::Play;
		m_LogPanel->AddInfo("Playing scene...");
	}

	void EditorLayer::OnSceneSimulate() {
		// Set the titlebar color based on scene state
		Application::Get().GetWindow().SetTitlebarGradient(
			{ Theme::TitlebarOrangeColor.x, Theme::TitlebarOrangeColor.y, Theme::TitlebarOrangeColor.z,
		      Theme::TitlebarOrangeColor.w }
		);

		std::swap(m_ActiveScene, m_ActiveSceneBackUpCopy);
		// Copy m_ActiveSceneBackUpCopy to m_ActiveScene
		m_ActiveScene = CreateRef<Scene>(m_ActiveSceneBackUpCopy);
		m_SceneHierarchyPanel->SetContext(m_ActiveScene);

		// This fixes any aspect ratio bugs that happen when viewport is resized during EditorState::Play
		m_ActiveScene->OnViewportResize(m_ViewportSize);
		m_ActiveScene->OnStartSimulation();

		m_EditorState = EditorState::Simulate;
		m_LogPanel->AddInfo("Simulating scene...");
	}

	void EditorLayer::PrepareMousePickingPass() {
		BufferSpecification mousePickingBufferSpec;
		mousePickingBufferSpec.InstanceCount = 1;
		mousePickingBufferSpec.InstanceSize = sizeof(int32_t);
		mousePickingBufferSpec.Usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		mousePickingBufferSpec.MemoryProperties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

		m_MousePickingBuffer = std::make_unique<Buffer>(mousePickingBufferSpec);

		FramebufferSpecification mousePickingFramebufferSpec;
		mousePickingFramebufferSpec.Width = m_ViewportSize.x;
		mousePickingFramebufferSpec.Height = m_ViewportSize.y;
		mousePickingFramebufferSpec.Samples = 1;
		mousePickingFramebufferSpec.Attachments = { VK_FORMAT_R32_SINT, VK_FORMAT_D32_SFLOAT };
		mousePickingFramebufferSpec.ClearColorValue.int32[0] = -1;
		mousePickingFramebufferSpec.DepthStencilClearValue = { 1.0f, 0 };

		RenderPassSpecification mousePickingRenderPassSpec;
		mousePickingRenderPassSpec.TargetFramebuffers = { CreateRef<Framebuffer>(mousePickingFramebufferSpec) };

		m_MousePickingRenderPass = CreateRef<RenderPass>(mousePickingRenderPassSpec);

		// Creating Descriptors
		DescriptorSetLayoutSpecification mousePickingDescSetLayoutSpec;
		mousePickingDescSetLayoutSpec.Bindings.emplace_back();
		mousePickingDescSetLayoutSpec.Bindings[0].binding = 0;
		mousePickingDescSetLayoutSpec.Bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		mousePickingDescSetLayoutSpec.Bindings[0].descriptorCount = 1;
		mousePickingDescSetLayoutSpec.Bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
		mousePickingDescSetLayoutSpec.Bindings[0].pImmutableSamplers = nullptr;

		m_MousePickingDescriptorSetLayout = DescriptorSetLayout::CreateOrGetCached(mousePickingDescSetLayoutSpec);

		{
			// Pipeline Creation
			PipelineSpecification pipelineSpec{};
			pipelineSpec.Shader = ShaderLibrary::Get("MousePicking");
			pipelineSpec.RenderPass = m_MousePickingRenderPass;

			pipelineSpec.VertexLayout = {
				ShaderDataType::Float3,  // a_Position
				ShaderDataType::Dummy12, // Normal (Unnecessary)
				ShaderDataType::Dummy8,  // TextureCoords (Unnecessary)
				ShaderDataType::Dummy12, // Tangent (Unnecessary)
				ShaderDataType::Dummy12  // BiTangent (Unnecessary)
			};

			m_MousePickingPipeline = CreateRef<Pipeline>(pipelineSpec);
		}

		{
			// Pipeline Creation
			PipelineSpecification pipelineSpec{};
			pipelineSpec.Shader = ShaderLibrary::Get("MousePicking2D");
			pipelineSpec.RenderPass = m_MousePickingRenderPass;

			pipelineSpec.VertexLayout = {
				ShaderDataType::Float3,  // a_Position
				ShaderDataType::Dummy12, // Color (Unnecessary)
				ShaderDataType::Dummy8,  // TextureCoords (Unnecessary)
				ShaderDataType::Int      // a_EntityIndex
			};
			pipelineSpec.CullMode = VK_CULL_MODE_NONE;

			m_MousePicking2DPipeline = CreateRef<Pipeline>(pipelineSpec);
		}
	}

}
