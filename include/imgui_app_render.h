// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - drawing layer: textures, off-screen drawing and reading of the window, the same whatever the graphics API
// (OpenGL 3 today). The application never calls the graphics API itself: it goes through these functions, which work on the
// main window of run() and must be called from the thread of the loop.

#pragma once
#ifndef _IMGUI_APP_RENDER_H
#define _IMGUI_APP_RENDER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <imgui.h>

namespace imgui_app::render
{
	// Order of the bytes of a pixel in memory
	enum class Format { RGBA, BGRA };

	// Name of the graphics API in use: "OpenGL" or "Vulkan"
	const char* api_name();
	// The graphics card and its driver as the API reports them, e.g. "NVIDIA GeForce RTX 4060 (NVIDIA 581.15)"
	std::string device_name();
	// The cards which can draw the windows, for Config::graphics_card; empty where the API leaves the choice to the system (OpenGL)
	std::vector<std::string> device_names();

	// Waits for the vertical blank before showing a frame (the default) or not (as fast as the frames are drawn)
	void set_vsync(bool on);

	// ---- Textures ----

	// A texture from `pixels` (4 bytes per pixel, rows from the top, `stride` in pixels; 0 = `width`); `pixels` may be null for an
	// empty texture. `mipmaps`: smaller sizes are built, the texture stays smooth when it is drawn small. `opaque`: the alpha of
	// the pixels is ignored (the texture is read as opaque). Returns 0 when it cannot be created. Sampling is linear, edges clamped.
	ImTextureID create_texture(int width, int height, Format format, bool mipmaps, bool opaque, const void* pixels = nullptr, int stride = 0);
	// Replaces the whole picture of a texture made with create_texture() (same size and format)
	void update_texture(ImTextureID texture, int width, int height, Format format, const void* pixels, int stride = 0);
	void destroy_texture(ImTextureID texture);

	// ---- Off-screen drawing ----

	// ---- Shaders ----

	// A fragment shader run over a whole target. The source is GLSL (Vulkan dialect) which defines
	//     vec4 shade(vec2 uv)          uv from (0, 0) at the top left to (1, 1) at the bottom right
	// and may read param[0] to param[7], eight vec4 given at each draw, and image0 to image3, textures (sampler2D) also
	// given at each draw; a missing one reads as black. Lines of the errors are those of the source.
	using Shader = std::uintptr_t;
	constexpr int shader_params = 32;				// floats: param[8]
	constexpr int shader_images = 4;
	// Which images of the next shade() or draw_meshes() go round past their edges instead of ending there: bit i for image i
	void repeat_images(unsigned int mask);
	// Returns 0 and the log of the compiler in `error` on failure
	Shader create_shader(const std::string& source, std::string* error = nullptr);
	void destroy_shader(Shader shader);
	// Folder where the SPIR-V of the shaders is kept (Vulkan), named after a fingerprint of the source and of the compiler:
	// an unchanged shader is not compiled again. Empty (the default): no cache. What is done goes to Config::log.
	void set_shader_cache(const std::string& folder);

	// ---- Meshes ----

	// Triangles in space, three vertices each
	struct Vertex { float position[3], normal[3], uv[2]; };
	using Mesh = std::uintptr_t;
	// A copy of the mesh: scaled, turned by the unit quaternion `turn` (x, y, z, w), then moved to `at`
	struct Instance { float at[3], scale, turn[4]; };
	// Without instances, the mesh is drawn once, where its vertices are
	// With `indices`, three per triangle, the corners which several triangles share are given and worked out once
	Mesh create_mesh(const Vertex* vertices, int count, const Instance* instances = nullptr, int instance_count = 0,
		const std::uint32_t* indices = nullptr, int index_count = 0);
	void destroy_mesh(Mesh mesh);
	// Copies which change often, apart from the mesh they are drawn with: a buffer of `capacity` instances. Vulkan only:
	// has_instances() tells, and create_instances() returns 0 elsewhere.
	using Instances = std::uintptr_t;
	bool has_instances();
	Instances create_instances(int capacity);
	// Replaces the first `count` ones, at most the capacity. The pictures drawn before are not changed.
	void update_instances(Instances instances, const Instance* data, int count);
	void destroy_instances(Instances instances);
	// A shader of meshes: GLSL which defines  vec4 shade(vec3 position, vec3 normal, vec2 uv). It reads image0 to image3,
	// param[0] to param[3]; param[4] to param[7] are the columns of the matrix from the mesh to clip space, where y = -1 is the top of
	// the picture and z goes from 0 (near) to 1. Destroyed by destroy_shader().
	// `move` is GLSL which defines  vec3 move(vec3 position, vec3 normal, vec2 uv, vec3 at)  and reads the same params: called for
	// each vertex, it returns where the vertex goes; `at` is the place of its copy. Empty: they stay where they are.
	// The source may call  float sunlight()  unless it has its own: 0 in the shadows of a Shadow, 1 in the light.
	Shader create_mesh_shader(const std::string& source, std::string* error = nullptr, const std::string& move = std::string());

	// The most samples per pixel draw_mesh() and draw_meshes() can take: 1, 2, 4 or 8
	int max_samples();

	// Values kept on the graphics card, which the compute shaders read and write: see create_storage()
	using Storage = std::uintptr_t;

	// One mesh of a scene, with the params its shader reads
	struct MeshDraw
	{
		Mesh mesh = 0;
		float params[shader_params] = {};
		Instances instances = 0;						// drawn in place of the copies of the mesh; 0: these copies
		int instance_count = 0;
		// Copies placed by a compute shader, in place of `instances`: one Instance (two vec4) per copy, read where they are, as
		// the last compute() left them
		Storage places = 0;
		// Mixed with what is behind by the alpha of its shader, and hides nothing: give these ones last, the furthest first
		bool blend = false;
	};

	// What a light sees, drawn before the scene for sunlight(). Vulkan only: has_shadows() tells, and it is ignored elsewhere.
	struct Shadow
	{
		const MeshDraw* draws = nullptr;				// what casts shadows, params[16] to [31] being its matrix to the light
		int count = 0;
		int size = 2048;								// pixels along a side
		// From clip space (x, y, w, 1) to the picture of the light: x and y from 0 to 1, then the depth from 0 to 1
		float rows[3][4] = {};
		float bias = 0.0f;								// depth under which a surface does not shade itself
	};
	bool has_shadows();

	// A picture drawn off screen: ImGui draw data or a shader in, pixels or a texture out
	class Target
	{
	public:
		virtual ~Target() = default;
		// False when the target could not be created
		virtual bool valid() const = 0;
		// Draws the data into the target, cleared to black first; `data` is laid out for the size of the target (scale 1)
		virtual void draw(ImDrawData* data) = 0;
		// Draws the shader over the whole target; `params` holds shader_params floats, `images` the textures of create_texture()
		// read as image0 and following. The texture() of another target drawn by shade() can be one of them.
		virtual void shade(Shader shader, const float* params, const ImTextureID* images = nullptr, int count = 0) = 0;
		// Draws the mesh, hidden parts removed, over the colour `clear`; `shader` comes from create_mesh_shader(). With `samples` per
		// pixel (1, 2, 4 or 8, at most what the card has) the edges of the triangles are smooth
		void draw_mesh(Shader shader, Mesh mesh, const float* params, const float* clear,
			const ImTextureID* images = nullptr, int count = 0, int samples = 1)
		{
			MeshDraw one{ mesh, {} };
			for (int i = 0; i < shader_params; i++)
				one.params[i] = params[i];
			draw_meshes(shader, &one, 1, clear, images, count, samples);
		}
		// Draws several meshes with one depth buffer: what is nearer hides the rest, whatever the order. The shader and the
		// textures are common to all of them
		virtual void draw_meshes(Shader shader, const MeshDraw* draws, int draw_count, const float* clear,
			const ImTextureID* images = nullptr, int count = 0, int samples = 1, const Shadow* shadow = nullptr) = 0;
		// The values of a floating target as RGBA, rows from the top; false for the other targets
		virtual bool read_floats(std::vector<float>& rgba) = 0;
		// The picture as RGBA, rows from the top
		virtual bool read(std::vector<uint8_t>& rgba) = 0;
		// The picture as a texture, to show with AddImage; uv0 and uv1 are the corners to give so that it is upright
		virtual ImTextureID texture() const = 0;
		virtual ImVec2 uv0() const = 0;
		virtual ImVec2 uv1() const = 0;
		// Time the graphics card spent on its last picture which is over, by shade() or draw_meshes(); 0 when it is not known (OpenGL)
		virtual float milliseconds() const { return 0.0f; }
	};
	// `floating`: 16-bit floats instead of bytes, for the values a shader keeps from a picture to the next; such a target
	// is written by shade() only and read by read_floats()
	std::unique_ptr<Target> create_target(int width, int height, bool floating = false);

	// ---- Compute ----

	// Vulkan only: has_compute() tells, and the functions below do nothing or return 0 elsewhere.
	bool has_compute();
	// `floats` is a multiple of 4; without `data` the values are zeros
	Storage create_storage(std::size_t floats, const float* data = nullptr);
	void destroy_storage(Storage storage);
	// Replaces the first `floats` values, before the next compute() which uses the storage
	void update_storage(Storage storage, const float* data, std::size_t floats);
	// Asks for the values once the next compute() which uses the storage is over
	void request_storage(Storage storage);
	// The last values asked which have arrived, without waiting: false when there are none newer than those of the previous call
	bool read_storage(Storage storage, std::vector<float>& data);

	// A shader without a picture. The source is GLSL (Vulkan dialect) which defines
	//     void compute(uint i)         called for each i from 0 to the count given to compute()
	// It reads and writes buffer0 to buffer3, arrays of vec4, and reads param[0] to param[7]; param[0].y is the count.
	using ComputeShader = std::uintptr_t;
	constexpr int compute_buffers = 4;
	// Returns 0 and the log of the compiler in `error` on failure
	ComputeShader create_compute_shader(const std::string& source, std::string* error = nullptr);
	void destroy_compute_shader(ComputeShader shader);
	// Runs after what was asked before, and returns at once. `params` holds shader_params floats; `buffers`, `buffer_count` storages at
	// most compute_buffers, all different
	bool compute(ComputeShader shader, const float* params, const Storage* buffers, int buffer_count, int count);

	// ---- The window ----

	// The picture of the main window as it was just drawn (before it is shown), RGBA, rows from the top
	bool read_window(std::vector<uint8_t>& rgba, int& width, int& height);
}

#endif
