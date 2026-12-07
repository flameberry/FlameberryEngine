#pragma once

#include <string>
#include <functional>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

namespace Flameberry {

	namespace Platform {

		class TitlebarNative {
		public:
			static void CreateForGLFWwindow(GLFWwindow* window, float titleBarHeight);
			static void InvalidateFrameAndContentFrameRect(GLFWwindow* window, float titleBarHeight);
			static void SetPrimaryTitle(const std::string& title);
			static void SetSecondaryTitle(const std::string& secondaryTitle);
			static void SetGradient(const glm::vec4& color);
			// Whether the mouse is over the custom titlebar's empty space, which moves the window like a native
			// titlebar, while its widgets are left to the UI. Set every frame by the UI drawing the titlebar.
			static void SetDragAreaHovered(bool hovered);
		};

		void CreateMenuBar();
		void SetNewSceneCallbackMenuBar(const std::function<void()>& callback);
		void SetSaveSceneCallbackMenuBar(const std::function<void()>& callback);
		void SetSaveSceneAsCallbackMenuBar(const std::function<void()>& callback);
		void SetOpenSceneCallbackMenuBar(const std::function<void()>& callback);

		void OpenInExplorerOrFinder(const char* path);

		// Currently filter only works for windows
		std::string OpenFile(const char* filter);
		std::string OpenFolder();
		std::string SaveFile(const char* filter);

	}

}
