#pragma once

#include <optional>

#include "Core/UI.h"
#include "Panels/AssetRegistryPanel.h"
#include "Panels/LogPanel.h"
#include "Panels/SceneHierarchyPanel.h"
#include "Panels/ContentBrowserPanel.h"

namespace Flameberry {

	enum class EditorState : uint8_t {
		Edit = 0,
		Play = 1,
		Simulate = 2,
	};

	struct GizmoSettings {
		bool WorldSpace = false; // Whether the gizmo is aligned to the world axes instead of the entity's
		bool Snap = false;       // Holding Ctrl while dragging inverts this
		float TranslateSnap = 0.5f, RotateSnap = 15.0f, ScaleSnap = 0.1f; // Rotation is in degrees
	};

	class EditorLayer : public Layer {
	public:
		EditorLayer(const Ref<Project>& project);
		virtual ~EditorLayer() = default;

		void OnCreate() override;
		void OnUpdate(float delta) override;
		void OnUIRender() override;
		void OnEvent(Event& e) override;
		void OnDestroy() override;

	private:
		void OnKeyPressedEvent(KeyPressedEvent& e);
		void OnMouseButtonPressedEvent(MouseButtonPressedEvent& e);
		void OnMouseScrolledEvent(MouseScrollEvent& e);

		void PrepareMousePickingPass();
		void InvalidateViewportImGuiDescriptorSet(uint32_t index) const;

		void OpenProject();
		void OpenProject(const std::string& path);
		void SaveScene();
		void SaveSceneAs();
		void OpenScene(AssetHandle handle);
		void OpenScene(const std::string& path);
		void OpenScene();
		void NewScene();
		void SetActiveScene(const Ref<Scene>& scene);

		void OnSceneEdit();
		void OnScenePlay();
		void OnSceneSimulate();

		void LoadUserSettings();
		void SaveUserSettings() const;

		void UI_Titlebar();
		void UI_Menubar();
		void UI_MenubarMenus();
		void UI_Toolbar();
		void UI_RendererSettings();
		void UI_GizmoControls();
		void UI_GizmoModeOverlay(const ImVec2& workPos);
		void UI_ToolbarOverlay(const ImVec2& workPos, const ImVec2& workSize);
		void UI_ViewportSettingsOverlay(const ImVec2& workPos, const ImVec2& workSize);
		void UI_CameraSpeedOverlay();
		bool UI_OverlayIconButton(const char* strId, const char* icon, std::optional<ImVec4> color = std::nullopt);
		void UI_BottomPanel();

		// static_assert(std::is_invocable_v<Fn>);
		// The pivot is the point of the overlay that is placed at the position, e.g. (0, 1) for its bottom left corner
		template <typename Fn>
		void UI_Overlay(const char* str_id, const ImVec2& position, Fn&& func, const ImVec2& pivot = ImVec2(0, 0));

	private:
		EditorCameraController m_ActiveCameraController;

		// Scalars
		EditorState m_EditorState = EditorState::Edit;
		int m_MouseX = 0, m_MouseY = 0;
		int m_GizmoType = -1;
		bool m_IsViewportFocused = false, m_IsViewportHovered = false, m_HasViewportSizeChanged = false;
		bool m_IsCameraMoving = false, m_IsGizmoActive = false, m_IsGizmoHovered = false;
		bool m_IsMousePickingBufferReady = false, m_DidViewportBegin = true, m_IsAnyOverlayHovered = false;
		bool m_EnableGrid = true, m_IsRendererPanelOpen = true;

		GizmoSettings m_GizmoSettings;

		// This is to store the viewport size to be rendered to for high dpi/retina displays
		glm::vec2 m_RenderViewportSize{ 1280, 720 };
		glm::vec2 m_ViewportSize{ 1280, 720 };
		glm::vec2 m_ViewportBounds[2];

		std::string m_EditorScenePath = "", m_ScenePathToBeOpened = "";
		bool m_ShouldOpenAnotherScene = false;

		// Texture Icons
		Ref<Texture2D> m_PlayAndStopIcon, m_FlameberryIcon;
		static constexpr ImVec2 s_OverlayButtonSize = ImVec2(16, 16);
		static constexpr float s_OverlayIconSize = 18.0f;
		static constexpr float s_OverlayPadding = 6.0f;

		// Renderer
		Unique<SceneRenderer> m_SceneRenderer;

		// ECS
		Ref<Scene> m_ActiveScene, m_ActiveSceneBackUpCopy;

		std::vector<VkDescriptorSet> m_ViewportDescriptorSets;

		// UI
		Ref<SceneHierarchyPanel> m_SceneHierarchyPanel;
		Ref<ContentBrowserPanel> m_ContentBrowserPanel;
		Ref<LogPanel> m_LogPanel;
		Ref<AssetRegistryPanel> m_AssetRegistryPanel;

		// Mouse Picking
		Unique<Buffer> m_MousePickingBuffer;
		Ref<RenderPass> m_MousePickingRenderPass;
		Ref<Pipeline> m_MousePickingPipeline, m_MousePicking2DPipeline;
		Ref<DescriptorSetLayout> m_MousePickingDescriptorSetLayout;

		Ref<Project> m_Project;
	};

	template <typename Fn>
	void EditorLayer::UI_Overlay(const char* str_id, const ImVec2& position, Fn&& func, const ImVec2& pivot) {
		if (m_DidViewportBegin) {
			ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
			    | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

			ImGui::SetNextWindowPos(position, ImGuiCond_Always, pivot);
			window_flags |= ImGuiWindowFlags_NoMove;

			ImGui::SetNextWindowBgAlpha(0.45f); // Transparent background

			// TODO: This seems to have no effect
			ImGuiWindowClass windowClass;
			windowClass.ViewportFlagsOverrideSet = ImGuiViewportFlags_TopMost;
			ImGui::SetNextWindowClass(&windowClass);

			{
				UI::ScopedStyleVariable windowMinSize(ImGuiStyleVar_WindowMinSize, ImVec2(20, 20));
				UI::ScopedStyleVariable windowBorderSize(ImGuiStyleVar_WindowBorderSize, 0.0f);
				UI::ScopedStyleVariable windowRounding(ImGuiStyleVar_WindowRounding, 16.0f);
				UI::ScopedStyleVariable windowPadding(ImGuiStyleVar_WindowPadding, ImVec2{ 5.0f, 3.0f });

				ImGui::Begin(str_id, nullptr, window_flags);
			}

			m_IsAnyOverlayHovered = m_IsAnyOverlayHovered || ImGui::IsWindowHovered();

			{
				UI::ScopedStyleVariable itemSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{ 0, 0 });
				UI::ScopedStyleColor button(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
				UI::ScopedStyleColor buttonActive(ImGuiCol_ButtonActive, ImVec4(0, 0, 0, 0));

				func();
			}

			ImGui::End();
		}
	}

}
