// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - vertex and index buffers as objects: they free themselves, take a span of any type and grow when needed. Built on the
// functions of imgui_app_scene.h, which stay as they are.

#pragma once
#ifndef _IMGUI_APP_BUFFER_H
#define _IMGUI_APP_BUFFER_H

#include "imgui_app_scene.h"
#include <span>
#include <utility>

namespace imgui_app::scene
{
	// How a buffer is used. Static: written once. Dynamic: rewritten now and then (the capacity grows by half when it is too small).
	// What is rewritten at each frame is better drawn from Context::stream(), which has nothing to keep.
	enum class Usage { Static, Dynamic };

	// The storage of a buffer: owned, freed with the object, moved but not copied.
	class BufferStorage
	{
	public:
		BufferStorage(const BufferStorage&) = delete;
		BufferStorage& operator=(const BufferStorage&) = delete;

		explicit operator bool() const { return _id != 0; }
		Buffer id() const { return _id; }
		std::size_t bytes() const { return _bytes; }
		std::size_t capacity() const { return _capacity; }

		void release()
		{
			if (_id)
				destroy_buffer(_id);
			_id = 0;
			_bytes = _capacity = 0;
		}

	protected:
		explicit BufferStorage(Usage usage) : _usage(usage) {}
		BufferStorage(BufferStorage&& other) noexcept { swap(other); }
		BufferStorage& operator=(BufferStorage&& other) noexcept { BufferStorage temp(std::move(other)); swap(temp); return *this; }
		~BufferStorage() { release(); }

		// A Static buffer is made again, a Dynamic one is rewritten in place while it fits
		void set_bytes(const void* data, std::size_t bytes)
		{
			if (_usage == Usage::Dynamic && bytes <= _capacity && _id)
				update_buffer(_id, 0, bytes, data);
			else
			{
				release();
				const std::size_t capacity = _usage == Usage::Dynamic ? bytes + bytes / 2 : bytes;
				_id = bytes ? create_buffer(capacity, nullptr, _usage == Usage::Dynamic) : 0;
				_capacity = _id ? capacity : 0;
				if (_id && data)
					update_buffer(_id, 0, bytes, data);
			}
			_bytes = bytes;
		}

		void swap(BufferStorage& o) noexcept
		{
			std::swap(_id, o._id);
			std::swap(_usage, o._usage);
			std::swap(_bytes, o._bytes);
			std::swap(_capacity, o._capacity);
		}

	private:
		Buffer _id = 0;
		Usage _usage = Usage::Static;
		std::size_t _bytes = 0, _capacity = 0;
	};

	// A vertex buffer. The vertex type is free: the layout is given by the pipeline (PipelineDesc::attributes, stride).
	class VertexBuffer : public BufferStorage
	{
	public:
		explicit VertexBuffer(Usage usage = Usage::Static) : BufferStorage(usage) {}
		template <class T> explicit VertexBuffer(std::span<const T> vertices, Usage usage = Usage::Static) : BufferStorage(usage) { set(vertices); }
		VertexBuffer(VertexBuffer&&) noexcept = default;
		VertexBuffer& operator=(VertexBuffer&&) noexcept = default;

		// Replaces the content; the size may change
		template <class T> void set(std::span<const T> vertices)
		{
			set_bytes(vertices.data(), vertices.size_bytes());
			_count = vertices.size();
		}
		// Number of vertices of the last set(span)
		std::size_t count() const { return _count; }

	private:
		std::size_t _count = 0;
	};

	// An index buffer, 16 or 32 bits according to the type of the span: the vertices are drawn in the order of the indices, one
	// vertex serves many triangles.
	class IndexBuffer : public BufferStorage
	{
	public:
		explicit IndexBuffer(Usage usage = Usage::Static) : BufferStorage(usage) {}
		IndexBuffer(IndexBuffer&&) noexcept = default;
		IndexBuffer& operator=(IndexBuffer&&) noexcept = default;

		void set(std::span<const std::uint16_t> indices) { set_bytes(indices.data(), indices.size_bytes()); _count = indices.size(); _type = IndexType::U16; }
		void set(std::span<const std::uint32_t> indices) { set_bytes(indices.data(), indices.size_bytes()); _count = indices.size(); _type = IndexType::U32; }

		std::size_t count() const { return _count; }
		IndexType type() const { return _type; }

	private:
		std::size_t _count = 0;
		IndexType _type = IndexType::U32;
	};

	// ---- Draws ----
	// A whole buffer, with the primitive and the states of the pipeline
	inline void draw(Context& context, const VertexBuffer& buffer) { context.draw(buffer.id(), 0, (int)buffer.count()); }
	// A range of vertices; the primitive and the states can be changed for this draw
	inline void draw(Context& context, const VertexBuffer& buffer, Primitive primitive, int first, int count, const DrawOptions& options = DrawOptions())
	{
		context.draw_with(buffer.id(), primitive, first, count, options);
	}
	// Vertices written for this frame
	inline void draw(Context& context, const StreamRange& range, std::optional<Primitive> primitive = std::nullopt, const DrawOptions& options = DrawOptions())
	{
		DrawCall call;
		call.vertices = range.buffer;
		call.vertex_offset = range.offset;
		call.primitive = primitive;
		call.count = (int)range.count;
		call.options = options;
		context.submit(call);
	}
	// Indices (all of them, or `count` from index `first`) over the vertices
	inline void draw_indexed(Context& context, const VertexBuffer& vertices, const IndexBuffer& indices, std::optional<Primitive> primitive = std::nullopt,
		int first = 0, int count = -1, const DrawOptions& options = DrawOptions())
	{
		DrawCall call;
		call.vertices = vertices.id();
		call.indices = indices.id();
		call.index_type = indices.type();
		call.primitive = primitive;
		call.first = first;
		call.count = count < 0 ? (int)indices.count() - first : count;
		call.options = options;
		context.submit(call);
	}
	// Indices over vertices written for this frame
	inline void draw_indexed(Context& context, const StreamRange& vertices, const IndexBuffer& indices, std::optional<Primitive> primitive = std::nullopt,
		const DrawOptions& options = DrawOptions())
	{
		DrawCall call;
		call.vertices = vertices.buffer;
		call.vertex_offset = vertices.offset;
		call.indices = indices.id();
		call.index_type = indices.type();
		call.primitive = primitive;
		call.count = (int)indices.count();
		call.options = options;
		context.submit(call);
	}
}

#endif
