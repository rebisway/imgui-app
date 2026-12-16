// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - scene layer: the application draws its own 2D and 3D content (shaders, vertex buffers, textures) behind the ImGui
// interface, the same whatever the graphics API. Nothing here names OpenGL or Vulkan: the objects are made up front (programs,
// pipelines, buffers, textures) and the frame only binds them and draws, which both APIs can do.
// The functions work on the main window of run(), from the thread of the loop. A scene is drawn only when Config::scene is set;
// the graphics APIs which cannot draw one are then left out of the choice.

#pragma once
#ifndef _IMGUI_APP_SCENE_H
#define _IMGUI_APP_SCENE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <imgui.h>

namespace imgui_app::scene
{
	// Objects are named by a number; 0 is "none".
	using Program = std::uintptr_t;
	using Pipeline = std::uintptr_t;
	using Buffer = std::uintptr_t;

	// ---- Shaders ----
	// Source in the dialect of Vulkan GLSL (#version 450), which the OpenGL backend adapts to its GLSL. Rules of the dialect:
	//  - the vertex inputs have a location: layout(location = 0) in vec2 position;
	//  - the stages are linked by name; locations of the varyings and of the fragment output are free (a single output);
	//  - one uniform block, set 0 binding 0: layout(set = 0, binding = 0, std140) uniform Params { ... };
	//    the application fills it with set_uniforms() from a struct which follows the std140 layout;
	//  - textures: layout(set = 1, binding = N) uniform sampler2D name;   (N = the unit given to bind_texture)
	//  - the index of the vertex is gl_VertexIndex.
	// Returns 0 and the log of the compiler in `error` on failure.
	Program create_program(const std::string& vertex_source, const std::string& fragment_source, std::string* error = nullptr);
	void destroy_program(Program program);

	// ---- Pipelines ----
	enum class Primitive { Points, Lines, LineStrip, Triangles, TriangleStrip };
	enum class AttributeType { Float, Vec2, Vec3, Vec4 };

	struct Attribute
	{
		std::uint32_t location = 0;						// the location of the input in the vertex shader
		AttributeType type = AttributeType::Vec3;
		std::uint32_t offset = 0;						// bytes from the start of a vertex
	};

	// All the state of a draw. A pipeline is made once and bound many times.
	struct PipelineDesc
	{
		Program program = 0;
		Primitive primitive = Primitive::Triangles;
		std::vector<Attribute> attributes;				// empty: the vertices come from gl_VertexIndex
		std::uint32_t stride = 0;						// bytes between two vertices of the vertex buffer
		bool blend = false;								// source alpha over the picture
		bool depth_test = false;
		bool depth_write = true;
	};
	Pipeline create_pipeline(const PipelineDesc& desc);
	void destroy_pipeline(Pipeline pipeline);

	// ---- Buffers ----
	// Vertex data. `dynamic`: it is changed often (update_buffer each frame).
	Buffer create_buffer(std::size_t bytes, const void* data, bool dynamic = false);
	void update_buffer(Buffer buffer, std::size_t offset, std::size_t bytes, const void* data);
	void destroy_buffer(Buffer buffer);

	// ---- Textures ----
	// A texture is an ImTextureID: it can be drawn by ImGui (AddImage) as well as read by a shader.
	enum class TextureFormat
	{
		RGBA8,											// 4 bytes per pixel, rows from the top
		R32F											// one float per pixel (a map of heights read with texelFetch)
	};
	enum class Filter { Nearest, Linear };
	enum class Wrap { Clamp, Repeat };

	// `data` may be null (zeros). `mipmaps`: smaller sizes are built (RGBA8, Linear only). Returns 0 on failure.
	ImTextureID create_texture(int width, int height, TextureFormat format, Filter filter, Wrap wrap, bool mipmaps, const void* data = nullptr);
	// Replaces a rectangle. `data` points to its first pixel; `row_length` is the number of pixels between two rows of the source
	// (the width of the whole map when the rectangle is a part of it; 0 = `width`)
	void update_texture(ImTextureID texture, int x, int y, int width, int height, const void* data, int row_length = 0);
	void destroy_texture(ImTextureID texture);

	// ---- Per-draw state ----
	// What a draw changes of the bound pipeline; an empty value keeps the pipeline's. The pipeline variants are made on demand and
	// cached, so a draw can say "as a line strip, with blending" without a pipeline for each combination.
	struct DrawOptions
	{
		std::optional<bool> blend, depth_test, depth_write;
	};

	// ---- Draw calls ----
	enum class IndexType { U16, U32 };

	// Vertices written for one frame (Context::stream): a part of a buffer which the library owns. The range is valid until the end
	// of the frame; the vertex pointer of the draw is moved to its start.
	struct StreamRange
	{
		Buffer buffer = 0;
		std::size_t offset = 0;							// bytes from the start of the buffer
		std::size_t bytes = 0;
		std::size_t count = 0;							// vertices, when it was made from a span
		explicit operator bool() const { return buffer != 0; }
	};

	// A draw, in full. The helpers of Context and of imgui_app_buffer.h fill it; a graphics API only has to understand this.
	struct DrawCall
	{
		Buffer vertices = 0;
		std::size_t vertex_offset = 0;					// bytes: where the first vertex of the buffer is (a stream range)
		Buffer indices = 0;								// 0: not indexed
		IndexType index_type = IndexType::U32;
		std::size_t index_offset = 0;					// bytes
		std::optional<Primitive> primitive;				// empty: the pipeline's
		int first = 0;									// first vertex, or first index
		int count = 0;
		DrawOptions options;
	};

	// ---- The frame ----
	// The commands of a frame, given to Application::scene(). They are valid during that call only.
	class Context
	{
	public:
		virtual ~Context() = default;
		// Size of the picture of the window in pixels
		virtual int width() const = 0;
		virtual int height() const = 0;
		// The area drawn into, in pixels, origin at the bottom left. Set to the whole window at the start of the frame.
		virtual void viewport(int x, int y, int width, int height) = 0;
		// Clears the depth (the colour is cleared by run() with Config::clear_color)
		virtual void clear_depth() = 0;
		// Fills the whole picture (not only the viewport) with a colour
		virtual void clear_color(float r, float g, float b, float a) = 0;
		// Everything after this uses the pipeline
		virtual void bind_pipeline(Pipeline pipeline) = 0;
		// The content of the uniform block of the program, at most 4096 bytes; it is copied
		virtual void set_uniforms(const void* data, std::size_t bytes) = 0;
		// The texture read by the sampler of this binding (0 = none)
		virtual void bind_texture(int binding, ImTextureID texture) = 0;
		// Draws what `call` says with the bound pipeline
		virtual void submit(const DrawCall& call) = 0;
		// Draws vertices which the vertex shader makes from gl_VertexIndex: nothing is read
		virtual void draw_vertices(int count) = 0;
		// Copies vertices into the buffer of the frame (valid until the end of the frame: nothing to free, nothing to keep). For what is
		// made again at each frame (a cursor, a selection): no buffer to keep, resize or update.
		virtual StreamRange stream(const void* data, std::size_t bytes) = 0;
		template <class T> StreamRange stream(std::span<const T> vertices)
		{
			StreamRange range = stream(vertices.data(), vertices.size_bytes());
			range.count = range ? vertices.size() : 0;
			return range;
		}

		// Draws `count` vertices from vertex `first` of the buffer, laid out as the pipeline says
		void draw(Buffer buffer, int first, int count)
		{
			DrawCall call;
			call.vertices = buffer;
			call.first = first;
			call.count = count;
			submit(call);
		}
		// Like draw(), with another primitive than the pipeline's and some states changed for this draw only
		void draw_with(Buffer buffer, Primitive primitive, int first, int count, const DrawOptions& options = DrawOptions())
		{
			DrawCall call;
			call.vertices = buffer;
			call.primitive = primitive;
			call.first = first;
			call.count = count;
			call.options = options;
			submit(call);
		}

		// The uniform block from a struct (std140: a size multiple of 16 bytes)
		template <class T> void uniforms(const T& value)
		{
			static_assert(sizeof(T) % 16 == 0 && sizeof(T) <= 4096, "a std140 block: a size multiple of 16, at most 4096 bytes");
			set_uniforms(&value, sizeof(T));
		}
	};
}

#endif
