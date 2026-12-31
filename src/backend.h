// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - a graphics backend: everything that depends on the graphics API. The library talks to this interface only.

#pragma once
#ifndef _IMGUI_APP_BACKEND_H
#define _IMGUI_APP_BACKEND_H

#include "imgui_app_render.h"
#include "imgui_app_scene.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct GLFWwindow;

namespace imgui_app
{
	class SceneDevice;

	class Backend
	{
	public:
		virtual ~Backend() = default;
		virtual const char* name() const = 0;
		// The graphics device in use, when the API names one
		virtual std::string device_name() const { return std::string(); }
		std::string preferred_card;				// Config::graphics_card
		std::vector<std::string> cards;			// render::device_names()
		// Diagnostics; set by run() before anything else
		std::function<void(const std::string&)> log;
		std::string shader_cache;					// see render::set_shader_cache()
		unsigned int repeated_images = 0;			// see render::repeat_images(); 0 again once they are used

		// GLFW hints to give before the creation of any window
		virtual void window_hints() = 0;
		// A window beside the main one, hidden; in OpenGL it shares the textures of `main`. Null if it cannot be created.
		virtual GLFWwindow* create_window(int width, int height, const char* title, GLFWwindow* main) = 0;

		// Prepares a window made by GLFW (the first one: also the textures); the ImGui context of the window is current
		virtual bool init_window(GLFWwindow* window, bool main_window) = 0;
		// The reverse; the ImGui context of the window is current
		virtual void shutdown_window(GLFWwindow* window) = 0;
		// Makes the window the one drawn into; returns the previous one
		virtual GLFWwindow* make_current(GLFWwindow* window) = 0;

		virtual void new_frame() = 0;
		// Clears the window to `clear` and draws `data`
		virtual void draw(GLFWwindow* window, ImDrawData* data, const float clear[4]) = 0;
		virtual void present(GLFWwindow* window) = 0;
		virtual void set_vsync(bool on) = 0;
		// What was just drawn into the window, RGBA, rows from the top
		virtual bool read_window(GLFWwindow* window, std::vector<uint8_t>& rgba, int& width, int& height) = 0;

		virtual ImTextureID create_texture(int width, int height, render::Format format, bool mipmaps, bool opaque, const void* pixels, int stride) = 0;
		virtual void update_texture(ImTextureID texture, int width, int height, render::Format format, const void* pixels, int stride) = 0;
		virtual void destroy_texture(ImTextureID texture) = 0;
		virtual std::unique_ptr<render::Target> create_target(int width, int height, bool floating) = 0;
		// `vertex` and `fragment` are complete sources in the GLSL of the API
		virtual render::Shader create_shader(const std::string& vertex, const std::string& fragment, bool mesh, std::string* error) = 0;
		virtual void destroy_shader(render::Shader shader) = 0;
		virtual render::Mesh create_mesh(const render::Vertex* vertices, int count, const render::Instance* instances, int instance_count,
			const std::uint32_t* indices, int index_count) = 0;
		virtual void destroy_mesh(render::Mesh mesh) = 0;
		// Buffers of instances: not every backend has them
		virtual int max_samples() const { return 1; }
		virtual bool has_shadows() const { return false; }
		virtual bool has_instances() const { return false; }
		virtual render::Instances create_instances(int) { return 0; }
		virtual void update_instances(render::Instances, const render::Instance*, int) {}
		virtual void destroy_instances(render::Instances) {}
		// Compute shaders: not every backend has them
		virtual bool has_compute() const { return false; }
		virtual render::Storage create_storage(std::size_t, const float*) { return 0; }
		virtual void destroy_storage(render::Storage) {}
		virtual void update_storage(render::Storage, const float*, std::size_t) {}
		virtual void request_storage(render::Storage) {}
		virtual bool read_storage(render::Storage, std::vector<float>&) { return false; }
		// `source` is complete
		virtual render::ComputeShader create_compute_shader(const std::string&, std::string*) { return 0; }
		virtual void destroy_compute_shader(render::ComputeShader) {}
		virtual bool compute(render::ComputeShader, const float*, const render::Storage*, int, int) { return false; }

		// The scene layer; null when this graphics API cannot draw a scene (Config::scene then leaves it out of the choice)
		virtual SceneDevice* scene_device() { return nullptr; }
	};

	// The backend in use, made by run(); null outside of it
	// The objects of the scene layer (imgui_app_scene.h); the same functions as there, one backend each
	class SceneDevice
	{
	public:
		virtual ~SceneDevice() = default;
		virtual scene::Program create_program(const std::string& vertex, const std::string& fragment, std::string* error) = 0;
		virtual void destroy_program(scene::Program program) = 0;
		virtual scene::Pipeline create_pipeline(const scene::PipelineDesc& desc) = 0;
		virtual void destroy_pipeline(scene::Pipeline pipeline) = 0;
		virtual scene::Buffer create_buffer(std::size_t bytes, const void* data, bool dynamic) = 0;
		virtual void update_buffer(scene::Buffer buffer, std::size_t offset, std::size_t bytes, const void* data) = 0;
		virtual void destroy_buffer(scene::Buffer buffer) = 0;
		virtual ImTextureID create_texture(int width, int height, scene::TextureFormat format, scene::Filter filter, scene::Wrap wrap, bool mipmaps, const void* data) = 0;
		virtual void update_texture(ImTextureID texture, int x, int y, int width, int height, const void* data, int row_length) = 0;
		virtual void destroy_texture(ImTextureID texture) = 0;
		// Starts the frame of the window: viewport on the whole picture, colour and depth cleared. The commands are valid until draw_ui().
		virtual scene::Context* begin(GLFWwindow* window, const float clear[4]) = 0;
		// Draws the interface over the scene
		virtual void draw_ui(GLFWwindow* window, ImDrawData* data) = 0;
	};

	Backend* backend();
	std::unique_ptr<Backend> make_opengl_backend();
	// Null when the library was built without Vulkan
	std::unique_ptr<Backend> make_vulkan_backend();
	void set_backend(Backend* backend, GLFWwindow* main_window);
}

#endif
