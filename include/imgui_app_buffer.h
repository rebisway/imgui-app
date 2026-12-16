// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - vertex buffers as objects: they free themselves, take a span of any vertex type and grow when needed. Built on the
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
	enum class Usage { Static, Dynamic };

	// A vertex buffer. Not copyable; moving it moves the ownership. The vertex type is free: the layout is given by the pipeline
	// (PipelineDesc::attributes, stride), so one class serves all vertices.
	class VertexBuffer
	{
	public:
		VertexBuffer() = default;
		explicit VertexBuffer(Usage usage) : _usage(usage) {}
		template <class T> explicit VertexBuffer(std::span<const T> vertices, Usage usage = Usage::Static) : _usage(usage) { set(vertices); }
		VertexBuffer(VertexBuffer&& other) noexcept { swap(other); }
		VertexBuffer& operator=(VertexBuffer&& other) noexcept { VertexBuffer(std::move(other)).swap(*this); return *this; }
		VertexBuffer(const VertexBuffer&) = delete;
		VertexBuffer& operator=(const VertexBuffer&) = delete;
		~VertexBuffer() { release(); }

		// Replaces the content; the size may change (a Static buffer is made again, a Dynamic one is rewritten in place while it fits)
		template <class T> void set(std::span<const T> vertices)
		{
			set_bytes(vertices.data(), vertices.size_bytes());
			_count = vertices.size();
		}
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

		explicit operator bool() const { return _id != 0; }
		Buffer id() const { return _id; }
		std::size_t bytes() const { return _bytes; }
		std::size_t capacity() const { return _capacity; }
		// Number of vertices of the last set(span); 0 after set_bytes()
		std::size_t count() const { return _count; }

		void release()
		{
			if (_id)
				destroy_buffer(_id);
			_id = 0;
			_bytes = _capacity = _count = 0;
		}

	private:
		void swap(VertexBuffer& o) noexcept
		{
			std::swap(_id, o._id);
			std::swap(_usage, o._usage);
			std::swap(_bytes, o._bytes);
			std::swap(_capacity, o._capacity);
			std::swap(_count, o._count);
		}
		Buffer _id = 0;
		Usage _usage = Usage::Static;
		std::size_t _bytes = 0, _capacity = 0, _count = 0;
	};

	// Draws a whole buffer, or a range of its vertices
	inline void draw(Context& context, const VertexBuffer& buffer) { context.draw(buffer.id(), 0, (int)buffer.count()); }
	inline void draw(Context& context, const VertexBuffer& buffer, Primitive primitive, int first, int count, const DrawOptions& state = DrawOptions())
	{
		context.draw_with(buffer.id(), primitive, first, count, state);
	}
}

#endif
