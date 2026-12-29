// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// Theme, fonts, dialogs and dropped files: imgui_app_interface [FONT.ttf] [--script example/interface.txt]

#include "imgui_app.h"
#include "imgui_app_platform.h"

class Interface : public imgui_app::Application
{
public:
	explicit Interface(imgui_app::Window& window) : _title(window.font("title")) {}

	void frame() override
	{
		const ImGuiViewport* view = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(view->WorkPos);
		ImGui::SetNextWindowSize(view->WorkSize);
		ImGui::Begin("files", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
		if (_title)
			ImGui::PushFont(_title);
		ImGui::Text("Files");
		if (_title)
			ImGui::PopFont();
		if (ImGui::Checkbox("Light theme", &_light))
			imgui_app::apply_theme(_light ? imgui_app::Theme::light_theme() : imgui_app::Theme());
		ImGui::SameLine();
		if (ImGui::Button("Open..."))
			if (const std::string path = imgui_app::platform::open_file_dialog("Text\0*.txt;*.md\0All files\0*.*\0"); !path.empty())
				_files.push_back(path);
		ImGui::Separator();
		if (_files.empty())
			ImGui::TextDisabled("Drop files on the window");
		for (const std::string& path : _files)
			if (std::string text; imgui_app::platform::read_text(path, text))
				ImGui::BulletText("%s: %d lines", imgui_app::platform::file_name(path).c_str(), (int)imgui_app::platform::split_lines(text).size());
		ImGui::End();
	}

	void on_drop(const std::vector<std::string>& paths) override { _files.insert(_files.end(), paths.begin(), paths.end()); }

	// Script command: open FILE, as if it were dropped
	bool command(const std::vector<std::string>& args) override
	{
		if (args[0] != "open" || args.size() < 2)
			return false;
		on_drop({ args[1] });
		return true;
	}

private:
	ImFont* _title;
	bool _light = false;
	std::vector<std::string> _files;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app interface";
	config.width = 640;
	config.height = 360;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	if (!rest.empty())
		config.fonts = { { "text", rest[0], 18.0f }, { "title", rest[0], 34.0f } };
	return imgui_app::run(config, [](imgui_app::Window& window) { return std::make_unique<Interface>(window); });
}
