// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the functions of imgui_app_render.h, forwarded to the backend of run().

#include "backend.h"

namespace imgui_app
{
	static Backend* g_backend = nullptr;
	static GLFWwindow* g_main = nullptr;

	Backend* backend() { return g_backend; }

	void set_backend(Backend* backend, GLFWwindow* main_window)
	{
		g_backend = backend;
		g_main = main_window;
	}

	namespace render
	{
		const char* api_name() { return g_backend ? g_backend->name() : ""; }
		std::string device_name() { return g_backend ? g_backend->device_name() : std::string(); }
		void set_vsync(bool on) { if (g_backend) g_backend->set_vsync(on); }

		ImTextureID create_texture(int width, int height, Format format, bool mipmaps, bool opaque, const void* pixels, int stride)
		{
			return g_backend ? g_backend->create_texture(width, height, format, mipmaps, opaque, pixels, stride) : 0;
		}

		void update_texture(ImTextureID texture, int width, int height, Format format, const void* pixels, int stride)
		{
			if (g_backend)
				g_backend->update_texture(texture, width, height, format, pixels, stride);
		}

		void destroy_texture(ImTextureID texture)
		{
			if (g_backend)
				g_backend->destroy_texture(texture);
		}

		std::unique_ptr<Target> create_target(int width, int height)
		{
			return g_backend ? g_backend->create_target(width, height) : nullptr;
		}

		bool read_window(std::vector<uint8_t>& rgba, int& width, int& height)
		{
			return g_backend && g_main && g_backend->read_window(g_main, rgba, width, height);
		}
	}
}
