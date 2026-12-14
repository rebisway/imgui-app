// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - window, context, fonts, main loop

#include "imgui_app.h"
#include "bridge.h"
#include "imgui_app_platform.h"
#include "gl.h"
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <cstdio>
#include <cstdlib>
#include <utility>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC							// private copy: the application may compile its own
#include "stb/stb_image_write.h"

namespace imgui_app
{
	// Existence of a file; UTF-8 path, no exception (an unreadable folder counts as absent)
	using platform::exists;

	Theme Theme::light_theme()
	{
		Theme t;
		t.light = true;
		t.window_bg = ImVec4(0.955f, 0.958f, 0.965f, 1.0f);
		t.child_bg = ImVec4(0.925f, 0.930f, 0.940f, 1.0f);
		t.popup_bg = ImVec4(0.985f, 0.987f, 0.990f, 0.98f);
		t.menu_bg = ImVec4(0.900f, 0.908f, 0.925f, 1.0f);
		t.border = ImVec4(0.74f, 0.76f, 0.80f, 1.0f);
		t.frame = ImVec4(0.875f, 0.885f, 0.910f, 1.0f);
		t.frame_hovered = ImVec4(0.820f, 0.845f, 0.895f, 1.0f);
		t.frame_active = ImVec4(0.760f, 0.800f, 0.875f, 1.0f);
		t.accent = ImVec4(0.640f, 0.750f, 0.930f, 1.0f);
		t.accent_hovered = ImVec4(0.540f, 0.680f, 0.920f, 1.0f);
		t.accent_active = ImVec4(0.440f, 0.600f, 0.900f, 1.0f);
		t.header = ImVec4(0.700f, 0.790f, 0.940f, 0.80f);
		t.header_hovered = ImVec4(0.620f, 0.730f, 0.930f, 0.90f);
		t.header_active = ImVec4(0.540f, 0.680f, 0.920f, 1.0f);
		t.tab = ImVec4(0.850f, 0.865f, 0.895f, 1.0f);
		t.tab_selected = ImVec4(0.640f, 0.750f, 0.930f, 1.0f);
		t.check_mark = ImVec4(0.180f, 0.380f, 0.780f, 1.0f);
		t.slider_grab = ImVec4(0.300f, 0.500f, 0.850f, 1.0f);
		return t;
	}

	void apply_theme(const Theme& t)
	{
		if (t.light)
			ImGui::StyleColorsLight();						// the colours the theme does not name
		else
			ImGui::StyleColorsDark();
		ImGuiStyle& st = ImGui::GetStyle();
		st.WindowRounding = st.ChildRounding = st.FrameRounding = st.PopupRounding = st.GrabRounding = st.TabRounding = t.rounding;
		st.ScrollbarRounding = t.scrollbar_rounding;
		st.FramePadding = t.frame_padding;
		st.ItemSpacing = t.item_spacing;
		st.ScrollbarSize = t.scrollbar_size;
		st.WindowBorderSize = 0.0f;
		st.ChildBorderSize = 1.0f;

		ImVec4* c = st.Colors;
		c[ImGuiCol_WindowBg] = t.window_bg;
		c[ImGuiCol_ChildBg] = t.child_bg;
		c[ImGuiCol_PopupBg] = t.popup_bg;
		c[ImGuiCol_MenuBarBg] = t.menu_bg;
		c[ImGuiCol_Border] = c[ImGuiCol_Separator] = t.border;
		c[ImGuiCol_FrameBg] = t.frame;
		c[ImGuiCol_FrameBgHovered] = t.frame_hovered;
		c[ImGuiCol_FrameBgActive] = t.frame_active;
		c[ImGuiCol_Button] = t.accent;
		c[ImGuiCol_ButtonHovered] = c[ImGuiCol_TabHovered] = t.accent_hovered;
		c[ImGuiCol_ButtonActive] = t.accent_active;
		c[ImGuiCol_Header] = t.header;
		c[ImGuiCol_HeaderHovered] = t.header_hovered;
		c[ImGuiCol_HeaderActive] = t.header_active;
		c[ImGuiCol_Tab] = t.tab;
		c[ImGuiCol_TabSelected] = t.tab_selected;
		c[ImGuiCol_CheckMark] = t.check_mark;
		c[ImGuiCol_SliderGrab] = t.slider_grab;
		c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);		// the scrollbar floats on the content
	}

	// System fonts for Chinese, Japanese and Korean, merged behind the others. The atlas is dynamic: a glyph is built when first drawn.
	static std::vector<std::string> cjk_fonts()
	{
		static const char* const candidates[] = {
#ifdef _WIN32
			"C:/Windows/Fonts/YuGothR.ttc", "C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/malgun.ttf", "C:/Windows/Fonts/simsun.ttc",
#elif defined(__APPLE__)
			"/System/Library/Fonts/PingFang.ttc", "/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/AppleSDGothicNeo.ttc",
			"/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
#else
			"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
			"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
			"/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
#endif
			nullptr };
		std::vector<std::string> files;
		for (const char* const* c = candidates; *c; c++)
			if (exists(*c))
				files.push_back(*c);
		return files;
	}

	// Glyphs baked into each font: Latin, Latin Extended-A, general punctuation (no-break spaces), euro, numero, arrows, math, technical,
	// box drawing, blocks, geometric shapes, miscellaneous symbols, dingbats. Anything else is built on demand by the dynamic atlas.
	static const ImWchar default_ranges[] = { 0x0020, 0x00FF, 0x0100, 0x017F, 0x2000, 0x206F, 0x20AC, 0x20AC, 0x2116, 0x2116, 0x2190, 0x21FF, 0x2200, 0x22FF,
		0x2300, 0x23FF, 0x2500, 0x257F, 0x2580, 0x259F, 0x25A0, 0x25FF, 0x2600, 0x26FF, 0x2700, 0x27BF, 0 };

	// Loads the fonts of the configuration into the atlas. For each: the file, then its merge file, then the system CJK fonts, all merged
	// into one ImFont so that a missing glyph falls through to the next file. Missing files are logged and skipped.
	static void load_fonts(const Config& config, Window& window, std::vector<std::pair<std::string, ImFont*>>& loaded,
		const std::function<void(const std::string&)>& log)
	{
		if (config.fonts.empty())
			return;							// keep the built-in font of ImGui
		ImGuiIO& io = ImGui::GetIO();
		io.Fonts->Clear();
		const ImWchar* ranges = config.glyph_ranges ? config.glyph_ranges : default_ranges;
		const std::vector<std::string> cjk = config.cjk ? cjk_fonts() : std::vector<std::string>();
		for (const Font& f : config.fonts)
		{
			if (!exists(f.file))
			{
				log("Cannot load font: " + f.file);
				continue;
			}
			ImFontConfig base;
			base.OversampleH = 2;			// horizontal oversampling: smoother text at small sizes
			ImFont* font = io.Fonts->AddFontFromFileTTF(f.file.c_str(), f.size, &base, ranges);
			if (!font)
				continue;
			if (!f.merge_file.empty() && f.merge_file != f.file && exists(f.merge_file))
			{
				ImFontConfig merge;
				merge.MergeMode = true;
				merge.OversampleH = 2;
				io.Fonts->AddFontFromFileTTF(f.merge_file.c_str(), f.size * f.merge_scale, &merge, ranges);
			}
			for (const std::string& file : cjk)
			{
				ImFontConfig merge;
				merge.MergeMode = true;
				io.Fonts->AddFontFromFileTTF(file.c_str(), f.size, &merge);
			}
			loaded.emplace_back(f.name, font);
		}
		// The first font that loaded is the default of the interface
		if (!loaded.empty())
			io.FontDefault = loaded.front().second;
		io.Fonts->Build();
		(void)window;
	}

	// Font by name; null if the name is unknown or the file did not load
	ImFont* Window::font(const std::string& name) const
	{
		for (const auto& f : _fonts)
			if (f.first == name)
				return f.second;
		return nullptr;
	}

	// GLSL version of the shaders of the renderer backend, chosen with the OpenGL version in run()
	static const char* g_glsl_version = "#version 130";

	// Back buffer of the window whose OpenGL context is current
	static bool save_back_buffer(GLFWwindow* window, const std::string& png_path)
	{
		int w, h;
		glfwGetFramebufferSize(window, &w, &h);
		std::vector<unsigned char> pixels((size_t)w * h * 4);
		glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		stbi_flip_vertically_on_write(1);
		return stbi_write_png(png_path.c_str(), w, h, 4, pixels.data(), w * 4) != 0;
	}

	// Reads the back buffer (the frame just drawn, before the swap). OpenGL rows start at the bottom, hence the flip.
	bool Window::screenshot(const std::string& png_path) const
	{
		return save_back_buffer(_handle, png_path);
	}

	int SecondWindow::monitor_count()
	{
		int count = 0;
		glfwGetMonitors(&count);
		return count;
	}

	bool SecondWindow::open(const Window& main, const std::string& title, int monitor, int width, int height)
	{
		if (_handle)
			return true;
		ImGuiContext* main_context = ImGui::GetCurrentContext();
		GLFWwindow* main_gl = glfwGetCurrentContext();
		ImFontAtlas* atlas = ImGui::GetIO().Fonts;
		ImFont* default_font = ImGui::GetIO().FontDefault;
		const ImGuiStyle style = ImGui::GetStyle();
		// the hints of run() still hold: same OpenGL version and profile; shared objects with the main context
		glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
		_handle = glfwCreateWindow(width, height, title.c_str(), nullptr, main.handle());
		glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
		if (!_handle)
			return false;
		int count = 0;
		GLFWmonitor** monitors = glfwGetMonitors(&count);
		if (monitor >= 0 && monitor < count)
		{
			int x, y, w, h;
			glfwGetMonitorWorkarea(monitors[monitor], &x, &y, &w, &h);
			glfwSetWindowPos(_handle, x + 40, y + 40);
		}
		else
		{
			int x, y;
			glfwGetWindowPos(main.handle(), &x, &y);
			glfwSetWindowPos(_handle, x + 60, y + 60);
		}
		glfwShowWindow(_handle);
		if (monitor >= 0 && monitor < count)
			glfwMaximizeWindow(_handle);

		// ImGui context sharing the font atlas: the main context owns it and keeps updating its texture
		_context = ImGui::CreateContext(atlas);
		ImGui::SetCurrentContext(_context);
		ImGuiIO& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.FontDefault = default_font;
		ImGui::GetStyle() = style;
		glfwMakeContextCurrent(_handle);
		glfwSwapInterval(0);									// the main window waits for the vertical blank, not this one too
		ImGui_ImplGlfw_InitForOpenGL(_handle, true);
		ImGui_ImplOpenGL3_Init(g_glsl_version);
		glfwMakeContextCurrent(main_gl);
		ImGui::SetCurrentContext(main_context);
		return true;
	}

	void SecondWindow::close()
	{
		if (!_handle)
			return;
		ImGuiContext* main_context = ImGui::GetCurrentContext();
		GLFWwindow* main_gl = glfwGetCurrentContext();
		ImGui::SetCurrentContext(_context);
		glfwMakeContextCurrent(_handle);
		ImGui_ImplOpenGL3_Shutdown();							// the textures shared with the main context stay
		ImGui_ImplGlfw_Shutdown();
		ImGui::DestroyContext(_context);
		glfwMakeContextCurrent(main_gl);
		ImGui::SetCurrentContext(main_context == _context ? nullptr : main_context);
		glfwDestroyWindow(_handle);
		_handle = nullptr;
		_context = nullptr;
	}

	bool SecondWindow::close_requested() const
	{
		return _handle && glfwWindowShouldClose(_handle);
	}

	bool SecondWindow::screenshot(const std::string& png_path)
	{
		if (!_handle)
			return false;
		_shot = png_path;
		return true;
	}

	void SecondWindow::set_style(const ImGuiStyle& style)
	{
		_style = std::make_unique<ImGuiStyle>(style);
	}

	void SecondWindow::frame(const std::function<void()>& build)
	{
		if (!_handle)
			return;
		ImGuiContext* main_context = ImGui::GetCurrentContext();
		GLFWwindow* main_gl = glfwGetCurrentContext();
		ImGui::SetCurrentContext(_context);
		if (_style)
		{
			ImGui::GetStyle() = *_style;
			_style.reset();
		}
		glfwMakeContextCurrent(_handle);
		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplGlfw_NewFrame();
		ImGui::NewFrame();
		build();
		ImGui::Render();
		int fb_w, fb_h;
		glfwGetFramebufferSize(_handle, &fb_w, &fb_h);
		glViewport(0, 0, fb_w, fb_h);
		const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		glClearColor(bg.x, bg.y, bg.z, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
		if (!_shot.empty())
		{
			save_back_buffer(_handle, _shot);
			_shot.clear();
		}
		glfwSwapBuffers(_handle);
		glfwMakeContextCurrent(main_gl);
		ImGui::SetCurrentContext(main_context);
	}

	// Options of the driver; everything else is left to the application (for example a file to open)
	void parse_args(int argc, char** argv, Config& config, std::vector<std::string>& rest)
	{
		for (int n = 1; n < argc; n++)
		{
			const std::string a = argv[n];
			if (a == "--script" && n + 1 < argc) config.script = argv[++n];
			else if (a == "--width" && n + 1 < argc) config.width = std::atoi(argv[++n]);
			else if (a == "--height" && n + 1 < argc) config.height = std::atoi(argv[++n]);
			else rest.push_back(a);
		}
	}

	// Lifetime: GLFW, window, ImGui context and backends are created in this order and released in the reverse order at the end of run().
	// The application is destroyed first because its destructor may delete GL textures.
	int run(const Config& config, const Factory& factory)
	{
		// Diagnostics go to the callback of the configuration, else to stderr
		const auto log = [&config](const std::string& m) {
			if (config.log) config.log(m); else std::fprintf(stderr, "%s\n", m.c_str());
		};
		if (!glfwInit())
			return 1;
#ifdef __APPLE__
		// macOS only gives a core profile of OpenGL when it is asked 3.2 with the forward compatibility
		glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
		glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
		const char* const glsl_version = "#version 150";
		g_glsl_version = glsl_version;
#else
		glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
		const char* const glsl_version = "#version 130";
		g_glsl_version = glsl_version;
#endif
		glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
		GLFWwindow* handle = glfwCreateWindow(config.width, config.height, config.title.c_str(), nullptr, nullptr);
		if (!handle)
		{
			glfwTerminate();
			return 1;
		}
		glfwMakeContextCurrent(handle);
		glfwSwapInterval(1);										// wait for the vertical blank: no busy drawing

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		const std::string ini = config.ini_file;				// ImGui keeps the pointer until the context is destroyed
		io.IniFilename = ini.empty() ? nullptr : ini.c_str();
		apply_theme(config.theme);
		ImGui_ImplGlfw_InitForOpenGL(handle, true);
		ImGui_ImplOpenGL3_Init(glsl_version);

		int code = 0;
		{
			Window window;
			window._handle = handle;
			load_fonts(config, window, window._fonts, log);
			std::unique_ptr<Application> app = factory(window);
			Bridge bridge;											// the test driver; only used with a script
			const bool scripted = !config.script.empty();
			if (!app)
				code = 1;
			else if (scripted)
			{
				bridge.screenshot = [&window](const std::string& p) { window.screenshot(p); };
				bridge.application = [&app](const std::vector<std::string>& a) { return app->command(a); };
				if (!bridge.load(config.script))
				{
					log("script not found: " + config.script);
					code = 1;
				}
			}

			// One iteration = one frame: events, the script action of this frame, the interface, drawing, then the swap.
			// With a script the loop ends when the actions are used up or on `quit`.
			while (code == 0 && !glfwWindowShouldClose(handle) && !(scripted && bridge.quit_requested()))
			{
				glfwPollEvents();
				ImGui_ImplOpenGL3_NewFrame();
				ImGui_ImplGlfw_NewFrame();
				if (scripted)
					bridge.pre_frame(io);							// after the backend read the real mouse: the script overrides it
				ImGui::NewFrame();
				app->frame();
				ImGui::Render();
				int fb_w, fb_h;
				glfwGetFramebufferSize(handle, &fb_w, &fb_h);
				glViewport(0, 0, fb_w, fb_h);
				glClearColor(config.clear_color[0], config.clear_color[1], config.clear_color[2], config.clear_color[3]);
				glClear(GL_COLOR_BUFFER_BIT);
				ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
				if (scripted)
				{
					bridge.post_frame();							// screenshots are taken here: the frame is drawn, not yet swapped
					if (bridge.finished())
						break;
				}
				glfwSwapBuffers(handle);
			}
			app.reset();										// before the context goes: the application may own textures
		}

		ImGui_ImplOpenGL3_Shutdown();
		ImGui_ImplGlfw_Shutdown();
		ImGui::DestroyContext();
		glfwDestroyWindow(handle);
		glfwTerminate();
		return code;
	}
}
