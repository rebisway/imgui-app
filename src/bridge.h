// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - test bridge: drives the running application from a script, like a user (mouse, keys, screenshots)
// Script: one command per line, '#' starts a comment.
//   wait N | move X Y | click X Y [count] | rclick X Y | drag X1 Y1 X2 Y2 | type TEXT | key NAME [ctrl] [shift] [alt] | wheel DY
//   shot FILE.png | log TEXT | quit
// Any other command goes to the application (Application::command); a quoted word ("a b") keeps its spaces.

#pragma once
#ifndef _IMGUI_APP_BRIDGE_H
#define _IMGUI_APP_BRIDGE_H

#include <deque>
#include <functional>
#include <string>
#include <vector>

struct ImGuiIO;

namespace imgui_app
{
// Plays a script frame by frame. The loop calls pre_frame / post_frame around the drawing of each frame.
class Bridge
{
public:
	// Set by the loop: takes a screenshot; runs the commands the library does not know (false = unknown)
	std::function<void(const std::string&)> screenshot;
	std::function<bool(const std::vector<std::string>&)> application;

	bool load(const std::string& path);
	// Before ImGui::NewFrame, after the platform backend read the real mouse
	void pre_frame(ImGuiIO& io);
	// After the frame was drawn, before the buffers are swapped
	void post_frame();
	bool finished() const { return _actions.empty() && _started; }
	bool quit_requested() const { return _quit; }

private:
	struct Action
	{
		std::function<void(ImGuiIO&)> pre;
		std::function<void()> post;
	};
	std::deque<Action> _actions;
	Action _current;
	bool _started = false;
	bool _mouse_scripted = false;
	float _mouse_x = 0.0f, _mouse_y = 0.0f;
	bool _quit = false;
};
}

#endif
