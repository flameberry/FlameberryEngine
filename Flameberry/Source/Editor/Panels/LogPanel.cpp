#include "LogPanel.h"

#include <IconFontCppHeaders/IconsLucide.h>
#include <fmt/chrono.h>
#include <imgui.h>

#include "Core/Algorithm.h"
#include "Core/UI.h"
#include "ImGui/Theme.h"
#include "Renderer/Texture2D.h"
#include "ImGui/ImGuiLayer.h"

namespace Flameberry {

	namespace Utils {

		inline ImVec4 LogLevelToColor(EditorLogLevel logLevel) {
			switch (logLevel) {
				case EditorLogLevel::Info:
					return Theme::InfoColor;
				case EditorLogLevel::Warn:
					return Theme::WarningColor;
				case EditorLogLevel::Error:
					return Theme::ErrorColor;
			}
		}

		inline const char* LogLevelToString(EditorLogLevel logLevel) {
			switch (logLevel) {
				case EditorLogLevel::Info:
					return "Info";
				case EditorLogLevel::Warn:
					return "Warning";
				case EditorLogLevel::Error:
					return "Error";
			}
		}

	}

	LogPanel::LogPanel() = default;

	void LogPanel::OnUIRender() {
		if (!m_Open) return;

		ImGui::Begin("Logs", &m_Open);

		DisplayToolbar();

		if (ImGui::BeginChild("ScrollingRegion", ImVec2(0, -1), ImGuiChildFlags_NavFlattened)) {
			constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoKeepColumnsVisible
			    | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_HighlightHoveredColumn
			    | ImGuiTableFlags_ScrollY;

			if (ImGui::BeginTable("##LogTable", 3, tableFlags)) {
				ImGui::TableSetupScrollFreeze(3, 1);
				ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 80);
				ImGui::TableSetupColumn("Timestamp", ImGuiTableColumnFlags_WidthFixed, 80);
				ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
				ImGui::PushFont(ImGuiLayer::GetSemiBoldFont(), 0.0f);
				ImGui::TableHeadersRow();
				ImGui::PopFont();

				{
					UI::ScopedStyleVariable padding(
						ImGuiStyleVar_CellPadding, ImVec2(0, ImGui::GetStyle().CellPadding.y * 0.75f)
					);
					for (const auto& log : m_Logs) {
						if (!m_FilterInfo && log.LogLevel == EditorLogLevel::Info) continue;
						if (!m_FilterWarning && log.LogLevel == EditorLogLevel::Warn) continue;
						if (!m_FilterError && log.LogLevel == EditorLogLevel::Error) continue;

						if (m_SearchInputBuffer[0] != '\0') {
							const int index = Algorithm::KmpSearch(log.Message.c_str(), m_SearchInputBuffer.c_str(), true);
							if (index == -1) continue;
						}

						DisplayLogEntry(log);
					}
				}

				// Keep up at the bottom of the scroll region if we were already at the bottom at the beginning of the
				// frame. Using a scrollbar or mouse-wheel will take away from the bottom edge.
				if (m_ScrollToBottom || (m_AutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()))
					ImGui::SetScrollHereY(1.0f);
				m_ScrollToBottom = false;
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
		ImGui::End();
	}

	void LogPanel::DisplayToolbar() {
		if (ImGui::Button("Clear")) ClearLog();

		ImGui::SameLine();

		if (UI::IconButton(ICON_LC_SETTINGS)) ImGui::OpenPopup("Options");

		ImGui::SameLine();

		m_IsSearchBoxFocused = UI::InputBox(
			"##ContentBrowserSearchBar", 150.0f, &m_SearchInputBuffer, ICON_LC_SEARCH " Search...", m_IsSearchBoxFocused
		);

		ImGui::SameLine();

		// A toggle for each level, showing how many logs there are of it, aligned to the right end of the toolbar
		size_t counts[3] = {};
		for (const EditorLogEntry& log : m_Logs) counts[(int)log.LogLevel - 1]++;

		struct LevelFilter {
			const char* Id;
			const char* Icon;
			ImVec4 Color;
			const char* Name;
			bool* Shown;
		};
		const LevelFilter filters[] = {
			{ "##InfoFilter", ICON_LC_INFO, Theme::InfoColor, "info", &m_FilterInfo },
			{ "##WarningFilter", ICON_LC_TRIANGLE_ALERT, Theme::WarningColor, "warning", &m_FilterWarning },
			{ "##ErrorFilter", ICON_LC_CIRCLE_X, Theme::ErrorColor, "error", &m_FilterError },
		};

		const ImGuiStyle& style = ImGui::GetStyle();
		constexpr float iconGap = 5.0f;
		std::string countLabels[3];
		float widths[3], totalWidth = style.ItemSpacing.x * 2.0f;
		for (int i = 0; i < 3; i++) {
			countLabels[i] = std::to_string(counts[i]);
			widths[i] = ImGui::CalcTextSize(filters[i].Icon).x + iconGap + ImGui::CalcTextSize(countLabels[i].c_str()).x
			    + style.FramePadding.x * 2.0f;
			totalWidth += widths[i];
		}
		const float rightAlignX = ImGui::GetContentRegionAvail().x - totalWidth;
		if (rightAlignX > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightAlignX);

		for (int i = 0; i < 3; i++) {
			const LevelFilter& filter = filters[i];
			const bool shown = *filter.Shown;
			{
				// Shown pressed in while the level's logs are shown
				UI::ScopedStyleColor button(ImGuiCol_Button, shown ? Theme::ButtonBg : ImVec4(0, 0, 0, 0));
				if (ImGui::Button(filter.Id, ImVec2(widths[i], 0.0f))) *filter.Shown = !shown;
			}
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s %s logs", shown ? "Hide" : "Show", filter.Name);

			// The icon in its level's color and the count, both faded while the level's logs are hidden
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 textPos = ImGui::GetItemRectMin() + style.FramePadding;
			drawList->AddText(textPos, ImGui::GetColorU32(shown ? filter.Color : Theme::TextDisabled), filter.Icon);
			drawList->AddText(
				textPos + ImVec2(ImGui::CalcTextSize(filter.Icon).x + iconGap, 0.0f),
				ImGui::GetColorU32(shown ? Theme::TextColor : Theme::TextDisabled), countLabels[i].c_str()
			);

			if (i < 2) ImGui::SameLine();
		}

		ImGui::Separator();

		if (ImGui::BeginPopup("Options")) {
			ImGui::Checkbox("Auto-scroll", &m_AutoScroll);
			ImGui::EndPopup();
		}
	}

	void LogPanel::DisplayLogEntry(const EditorLogEntry& logEntry) {
		constexpr float width = 4.0f;
		ImGui::TableNextRow();

		// Column 0: colored vertical bar
		ImGui::TableNextColumn();

		// Get position for the colored box
		ImVec2 min = ImGui::GetCursorScreenPos();
		ImVec2 max = ImVec2(min.x + width, min.y + ImGui::GetTextLineHeightWithSpacing());
		ImU32 color = ImGui::ColorConvertFloat4ToU32(Utils::LogLevelToColor(logEntry.LogLevel));

		// Draw the filled vertical color box
		ImGui::GetWindowDrawList()->AddRectFilled(min, max, color);

		// Add dummy item to keep row height consistent
		ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeightWithSpacing()));
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::Text("%s", Utils::LogLevelToString(logEntry.LogLevel));

		// Timestamp
		ImGui::TableNextColumn();
		const time_t in_time_t = std::chrono::system_clock::to_time_t(logEntry.Timestamp);
		const std::string timestamp = fmt::format("{:%H:%M:%S}", *std::localtime(&in_time_t));
		ImGui::Text("%s", timestamp.c_str());

		// Column 1: log message text
		ImGui::TableNextColumn();
		ImGui::Text("%s", logEntry.Message.c_str());
		ImGui::SetItemTooltip("%s", logEntry.Message.c_str());
	}

	void LogPanel::ClearLog() {
		m_Logs.clear();
	}

}
