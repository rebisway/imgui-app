// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - window, OpenGL context, fonts, main loop and scripted test driver for Dear ImGui applications.
// Windows, Linux and macOS (GLFW + OpenGL 3). Nothing here depends on the application.

#pragma once
#ifndef _IMGUI_APP_H
#define _IMGUI_APP_H

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <imgui.h>
#include "imgui_app_scene.h"
#include "imgui_app_buffer.h"

struct GLFWwindow;

namespace imgui_app
{
	// A font to load. It is merged with `merge_file` (glyphs missing from `file`) and with the system CJK fonts when Config::cjk is set.
	struct Font
	{
		std::string name;						// key for Window::font()
		std::string file;						// TTF/OTF path
		float size = 16.0f;						// pixels
		std::string merge_file;					// optional second file merged behind the first
		float merge_scale = 0.95f;				// size of the merged font relative to `size`
	};

	// The look of the interface: a dark theme with one accent colour. Colours are RGBA; hover and active states are given explicitly.
	// The defaults are the dark, rounded, roomy look; copy and change what you need.
	struct Theme
	{
		ImVec4 window_bg = ImVec4(0.105f, 0.112f, 0.130f, 1.0f), child_bg = ImVec4(0.125f, 0.133f, 0.153f, 1.0f);
		ImVec4 popup_bg = ImVec4(0.130f, 0.138f, 0.160f, 0.98f), menu_bg = ImVec4(0.090f, 0.097f, 0.113f, 1.0f);
		ImVec4 border = ImVec4(0.22f, 0.24f, 0.28f, 1.0f);
		ImVec4 frame = ImVec4(0.170f, 0.185f, 0.215f, 1.0f), frame_hovered = ImVec4(0.215f, 0.235f, 0.275f, 1.0f), frame_active = ImVec4(0.250f, 0.275f, 0.320f, 1.0f);
		ImVec4 accent = ImVec4(0.200f, 0.300f, 0.470f, 0.80f), accent_hovered = ImVec4(0.250f, 0.380f, 0.590f, 1.0f), accent_active = ImVec4(0.300f, 0.450f, 0.700f, 1.0f);
		ImVec4 header = ImVec4(0.200f, 0.300f, 0.470f, 0.75f), header_hovered = ImVec4(0.250f, 0.380f, 0.590f, 0.85f), header_active = ImVec4(0.270f, 0.410f, 0.640f, 1.0f);
		ImVec4 tab = ImVec4(0.150f, 0.165f, 0.195f, 1.0f), tab_selected = ImVec4(0.215f, 0.330f, 0.530f, 1.0f);
		ImVec4 check_mark = ImVec4(0.470f, 0.700f, 1.0f, 1.0f), slider_grab = ImVec4(0.360f, 0.560f, 0.900f, 1.0f);
		float rounding = 4.0f, scrollbar_rounding = 6.0f;
		ImVec2 frame_padding = ImVec2(8.0f, 4.0f), item_spacing = ImVec2(8.0f, 6.0f);
		float scrollbar_size = 14.0f;
		bool light = false;						// the colours the theme does not name (text...) come from ImGui's light style
		// A light theme with the same accent
		static Theme light_theme();
	};

	// Applies the theme to the current ImGui style (starts from ImGui's dark style). run() calls it with Config::theme; call it again
	// to change the theme while running.
	void apply_theme(const Theme& theme);

	// The graphics API of the window. Auto: Vulkan when the system has it, else OpenGL. A choice that does not start (no driver,
	// no card) falls back to the other API.
	enum class Renderer { Auto, OpenGL, Vulkan };

	struct Config
	{
		Renderer renderer = Renderer::Auto;		// also --renderer auto|opengl|vulkan, or the environment variable IMGUI_APP_RENDERER
		std::string graphics_card;				// Vulkan: one of render::device_names(); empty or absent: the most capable one
		Theme theme;
		bool scene = false;						// the application draws a scene (Application::scene()): only the graphics APIs which can are tried
		std::string title = "imgui-app";
		int width = 1280, height = 800;
		std::string ini_file;					// ImGui layout file; empty = none
		std::vector<Font> fonts;				// the first one that loads is the default; empty = ImGui's built-in font
		const ImWchar* glyph_ranges = nullptr;	// null = Latin, Latin Extended, punctuation, arrows, math, box drawing, symbols
		bool cjk = true;						// merge the system Chinese/Japanese/Korean fonts behind each font
		float clear_color[4] = { 0.1f, 0.1f, 0.12f, 1.0f };
		std::string script;						// test script to play (see docs/api.md); empty = interactive
		std::function<void(const std::string&)> log;	// diagnostics (missing font...); null = stderr
	};

	// Fills `config` from --script FILE, --width N, --height N, --renderer NAME; the other arguments go to `rest` in order.
	void parse_args(int argc, char** argv, Config& config, std::vector<std::string>& rest);

	// The running window, given to the application factory.
	class Window
	{
	public:
		GLFWwindow* handle() const { return _handle; }
		ImFont* font(const std::string& name) const;			// null when not loaded
		bool screenshot(const std::string& png_path) const;		// current framebuffer to a PNG
		// Builds, draws and shows one frame at once, outside the loop (a start screen while the application loads). `build` runs between
		// NewFrame and Render; the picture is cleared with `clear`. The events are not read.
		void draw_now(const std::function<void()>& build, const float clear[4]);
	private:
		friend int run(const Config&, const std::function<std::unique_ptr<class Application>(Window&)>&);
		GLFWwindow* _handle = nullptr;
		bool _scene = false;
		std::vector<std::pair<std::string, ImFont*>> _fonts;
	};

	// A second window, for example a presenter screen on another monitor. It has its own ImGui context, which shares the fonts of
	// the main one, and its own OpenGL context, which shares the textures of the main window. The application draws it from its
	// frame(): frame() runs `build` between NewFrame and Render of this window, then shows the result.
	// Its inputs (mouse, keys) are those of this window; the application reads them inside `build`.
	class SecondWindow
	{
	public:
		~SecondWindow() { close(); }
		// monitor >= 0: the window is moved to this monitor and maximized; -1 = beside the main window. False if it cannot be created.
		bool open(const Window& main, const std::string& title, int monitor = -1, int width = 1280, int height = 720);
		void close();
		bool is_open() const { return _handle != nullptr; }
		bool close_requested() const;					// the user closed it: the application calls close()
		void frame(const std::function<void()>& build);
		bool screenshot(const std::string& png_path);	// taken at the next frame(), before the image is shown
		void set_style(const ImGuiStyle& style);		// e.g. after apply_theme() in the main window; applied at the next frame()
		GLFWwindow* handle() const { return _handle; }
		static int monitor_count();
	private:
		GLFWwindow* _handle = nullptr;
		ImGuiContext* _context = nullptr;
		std::string _shot;
		std::unique_ptr<ImGuiStyle> _style;
	};

	// The application: one object living for the whole loop.
	class Application
	{
	public:
		virtual ~Application() = default;
		virtual void frame() = 0;										// builds the interface, called between NewFrame and Render
		// Draws the scene behind the interface (Config::scene): called after frame(), the picture is cleared with Config::clear_color and
		// the depth is cleared; the commands are valid during the call
		virtual void scene(scene::Context& context) { (void)context; }
		// The events of the window, given after Dear ImGui has seen them (so io.WantCaptureMouse is already up to date)
		virtual void on_framebuffer_size(int width, int height) { (void)width; (void)height; }
		virtual void on_cursor_pos(double x, double y) { (void)x; (void)y; }
		virtual void on_mouse_button(int button, int action, int mods) { (void)button; (void)action; (void)mods; }
		virtual void on_scroll(double dx, double dy) { (void)dx; (void)dy; }
		virtual void on_cursor_enter(bool entered) { (void)entered; }
		virtual void on_key(int key, int scancode, int action, int mods) { (void)key; (void)scancode; (void)action; (void)mods; }
		virtual void on_char(unsigned int codepoint) { (void)codepoint; }
		virtual void on_drop(const std::vector<std::string>& paths) { (void)paths; }
		// The window is asked to close: false keeps it open
		virtual bool close_requested() { return true; }
		// Work done after each frame and, while it returns true, every millisecond until the next frame (the loop then does not wait
		// for the vertical blank). False when there is nothing to do.
		virtual bool background() { return false; }
		// Each frame: after the events are read and before the interface frame begins / once the frame is drawn and not yet shown
		// (the picture can be read back here)
		virtual void before_frame() {}
		virtual void after_draw() {}
		// The loop is over, the window and the context still exist
		virtual void closing() {}
		// A command of a test script that the library does not know; false when the application does not know it either.
		virtual bool command(const std::vector<std::string>& args) { (void)args; return false; }
		// True when the last command waits for something: the test script runs it again at the next frame
		virtual bool command_pending() const { return false; }
		// Why the last command failed, empty when it did not; reading it clears it
		virtual std::string command_error() { return {}; }
	};

	using Factory = std::function<std::unique_ptr<Application>(Window&)>;

	// Creates the window and the ImGui context, builds the application with `factory`, runs the loop until the window closes
	// (or the script quits), then releases everything. Returns the exit code of the process.
	int run(const Config& config, const Factory& factory);
}

#endif
