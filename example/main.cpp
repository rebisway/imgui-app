// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app example: a window with a counter, drivable by a script (imgui_app_example --script example/demo.txt)

#include "imgui_app.h"
#include <cstdlib>

// The interface: a button and a counter
class Demo : public imgui_app::Application
{
public:
	void frame() override
	{
		ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
		ImGui::Begin("imgui-app");
		if (ImGui::Button("Count"))
			_count++;
		ImGui::Text("Clicked %d times", _count);
		ImGui::End();
	}

	// Script command: set N
	bool command(const std::vector<std::string>& args) override
	{
		if (args[0] == "set" && args.size() > 1)
			return _count = std::atoi(args[1].c_str()), true;
		return false;
	}

private:
	int _count = 0;
};

// Standard start: configuration, options of the command line, loop
int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app example";
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Demo>(); });
}
