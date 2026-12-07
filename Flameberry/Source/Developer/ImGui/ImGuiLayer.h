#pragma once

#include <vulkan/vulkan.h>
#include <vector>

#include "Core/Layer.h"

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

	private:
		void SetupImGuiStyle();
		void CreateResources();

	private:
		bool m_BlockEvents = false, m_ShouldResetLayout = false;
		VkRenderPass m_ImGuiLayerRenderPass;
		std::vector<VkFramebuffer> m_ImGuiFramebuffers;
		std::vector<VkImageView> m_ImGuiImageViews;
	};

}