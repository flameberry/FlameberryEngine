#pragma once

#include <vulkan/vulkan.h>
#include <vector>

#include "Core/Layer.h"

struct ImFont;

namespace Flameberry {

	class ImGuiLayer : public Layer {
	public:
		ImGuiLayer();
		~ImGuiLayer() override = default;

		void OnCreate() override;
		void OnUpdate(float delta) override {};
		void OnUIRender() override {};
		void OnEvent(Event& e) override;
		void OnDestroy() override;

		void Begin();
		void End();

		void BlockEvents(bool block) { m_BlockEvents = block; }
		// Restores the default layout. It happens at the start of the next frame, as ImGui can't load settings mid-frame.
		void ResetLayout() { m_ShouldResetLayout = true; }
		void InvalidateResources();

		// The icon font by itself, which the regular font also contains, merged in to line up with text
		static ImFont* GetIconFont() { return s_IconFont; }
		// The default font's SemiBold weight, for headers and titles. Push it with a size of 0 to keep the current size.
		static ImFont* GetSemiBoldFont() { return s_SemiBoldFont; }

	private:
		void SetupImGuiStyle();
		void CreateResources();

	private:
		inline static ImFont* s_IconFont = nullptr;
		inline static ImFont* s_SemiBoldFont = nullptr;

		bool m_BlockEvents = false, m_ShouldResetLayout = false;
		VkRenderPass m_ImGuiLayerRenderPass;
		std::vector<VkFramebuffer> m_ImGuiFramebuffers;
		std::vector<VkImageView> m_ImGuiImageViews;
	};

}