// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the functions of imgui_app_render.h, forwarded to the backend of run().

#include "backend.h"
#include <cstring>

namespace imgui_app
{
	static Backend* g_backend = nullptr;
	static GLFWwindow* g_main = nullptr;
	static std::string g_shader_cache;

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
		std::vector<std::string> device_names() { return g_backend ? g_backend->cards : std::vector<std::string>(); }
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

		static std::string samplers(bool vulkan)
		{
			std::string text;
			for (int i = 0; i < shader_images; i++)
				text += (vulkan ? "layout(set = 0, binding = " + std::to_string(i) + ") " : std::string()) + "uniform sampler2D image" + std::to_string(i) + ";\n";
			return text;
		}

		Shader create_shader(const std::string& source, std::string* error)
		{
			if (!g_backend)
				return 0;
			// one triangle larger than the target. In both APIs uv (0, 0) lands on the first row of the texture, as for the
			// textures of create_texture(): a picture drawn by a shader is read by another one the same way
			const bool vulkan = std::strcmp(g_backend->name(), "Vulkan") == 0;
			const std::string head = vulkan ? "#version 450\n" : "#version 330 core\n";
			const std::string vertex = head + (vulkan ? "layout(location = 0) out vec2 uv_;\n" : "out vec2 uv_;\n")
				+ "void main() { int i = " + (vulkan ? "gl_VertexIndex" : "gl_VertexID") + "; uv_ = vec2((i << 1) & 2, i & 2);"
				+ " gl_Position = vec4(uv_.x * 2.0 - 1.0, " + "uv_.y * 2.0 - 1.0, 0.0, 1.0); }\n";
			const std::string fragment = head
				+ (vulkan ? "layout(push_constant) uniform Params { vec4 param[8]; };\nlayout(location = 0) in vec2 uv_;\nlayout(location = 0) out vec4 color_;\n"
					: "uniform vec4 param[8];\nin vec2 uv_;\nout vec4 color_;\n")
				+ samplers(vulkan)
				+ "#line 1\n" + source + "\nvoid main() { color_ = shade(uv_); }\n";
			g_backend->shader_cache = g_shader_cache;
			return g_backend->create_shader(vertex, fragment, false, error);
		}

		Shader create_mesh_shader(const std::string& source, std::string* error)
		{
			if (!g_backend)
				return 0;
			const bool vulkan = std::strcmp(g_backend->name(), "Vulkan") == 0;
			const std::string head = std::string(vulkan ? "#version 450\n" : "#version 330 core\n")
				+ (vulkan ? "layout(push_constant) uniform Params { vec4 param[8]; };\n" : "uniform vec4 param[8];\n");
			// the values passed from the vertices to the pixels
			auto passed = [vulkan](const char* way) {
				std::string text;
				const char* const names[] = { "vec3 position_", "vec3 normal_", "vec2 uv_" };
				for (int i = 0; i < 3; i++)
					text += (vulkan ? "layout(location = " + std::to_string(i) + ") " : std::string()) + way + " " + names[i] + ";\n";
				return text;
			};
			const std::string vertex = head
				+ "layout(location = 0) in vec3 at_;\nlayout(location = 1) in vec3 way_;\nlayout(location = 2) in vec2 tex_;\n"
				+ "layout(location = 3) in vec4 place_;\nlayout(location = 4) in vec4 spin_;\n" + passed("out")
				// place_ and spin_ are those of the instance
				+ "vec3 spin(vec3 v) { return v + 2.0 * cross(spin_.xyz, cross(spin_.xyz, v) + spin_.w * v); }\n"
				+ "void main() { position_ = spin(at_ * place_.w) + place_.xyz; normal_ = spin(way_); uv_ = tex_;\n"
				+ "gl_Position = mat4(param[4], param[5], param[6], param[7]) * vec4(position_, 1.0); }\n";
			const std::string fragment = head + passed("in") + samplers(vulkan) + (vulkan ? "layout(location = 0) " : "") + "out vec4 color_;\n"
				+ "#line 1\n" + source + "\nvoid main() { color_ = shade(position_, normal_, uv_); }\n";
			g_backend->shader_cache = g_shader_cache;
			return g_backend->create_shader(vertex, fragment, true, error);
		}

		Mesh create_mesh(const Vertex* vertices, int count, const Instance* instances, int instance_count)
		{
			static const Instance alone{ { 0.0f, 0.0f, 0.0f }, 1.0f, { 0.0f, 0.0f, 0.0f, 1.0f } };
			if (!instances || instance_count <= 0)
				instances = &alone, instance_count = 1;
			return g_backend && count > 0 ? g_backend->create_mesh(vertices, count, instances, instance_count) : 0;
		}

		void destroy_mesh(Mesh mesh)
		{
			if (g_backend && mesh)
				g_backend->destroy_mesh(mesh);
		}

		bool has_instances() { return g_backend && g_backend->has_instances(); }

		Instances create_instances(int capacity) { return g_backend && capacity > 0 ? g_backend->create_instances(capacity) : 0; }

		void update_instances(Instances instances, const Instance* data, int count)
		{
			if (g_backend && instances && count > 0)
				g_backend->update_instances(instances, data, count);
		}

		void destroy_instances(Instances instances)
		{
			if (g_backend && instances)
				g_backend->destroy_instances(instances);
		}

		void set_shader_cache(const std::string& folder) { g_shader_cache = folder; }

		void destroy_shader(Shader shader)
		{
			if (g_backend && shader)
				g_backend->destroy_shader(shader);
		}

		std::unique_ptr<Target> create_target(int width, int height, bool floating)
		{
			return g_backend ? g_backend->create_target(width, height, floating) : nullptr;
		}

		bool read_window(std::vector<uint8_t>& rgba, int& width, int& height)
		{
			return g_backend && g_main && g_backend->read_window(g_main, rgba, width, height);
		}
	}
}
