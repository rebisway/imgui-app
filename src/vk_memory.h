// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - memory of the Vulkan backend: the only place that allocates buffers and images. It sits on VMA (third/vma), which
// cuts big blocks of memory into pieces and keeps the number of allocations far under the limit of the drivers.
// The release of a resource can be deferred: the owners (textures, targets, buffers of the scene layer) may let it go at any time,
// while a frame in flight can still read it. The backend says which frames are over; the memory then frees what was released before.

#pragma once
#ifndef _IMGUI_APP_VK_MEMORY_H
#define _IMGUI_APP_VK_MEMORY_H

#include <volk.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <utility>

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace imgui_app::vk
{
	// Who reads and writes the memory of a buffer
	enum class Host
	{
		None,			// video memory only: filled by a copy
		Write,			// the CPU writes it in one go, in order (staging, uniforms, vertices of the frame); mapped for good
		Read			// the CPU reads it back (screenshots); mapped for good
	};

	struct Buffer
	{
		VkBuffer buffer = VK_NULL_HANDLE;
		VmaAllocation allocation = nullptr;
		void* map = nullptr;				// null when Host::None
		VkDeviceSize size = 0;
	};

	class Memory
	{
	public:
		~Memory() { destroy(); }
		bool create(VkInstance instance, VkPhysicalDevice physical, VkDevice device, uint32_t api_version);
		// Frees what was deferred, then the blocks. Every resource must have been destroyed before.
		void destroy();
		bool created() const { return _allocator != nullptr; }

		bool create_buffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, Host host);
		// An optimal-tiling image in video memory
		bool create_image(const VkImageCreateInfo& info, VkImage& image, VmaAllocation& allocation);
		// After the CPU wrote a buffer, before the GPU reads it / after the GPU wrote it, before the CPU reads it
		void flush(const Buffer& buffer);
		void invalidate(const Buffer& buffer);

		// At once: nothing in flight may use it
		void destroy_buffer(Buffer& buffer);
		void destroy_image(VkImage& image, VmaAllocation& allocation);

		// Runs `action` once the frames up to `serial` are over (see collect). Actions run in the order they were given.
		void defer(uint64_t serial, std::function<void()> action) { _deferred.emplace_back(serial, std::move(action)); }
		void defer_buffer(uint64_t serial, Buffer buffer) { defer(serial, [this, buffer]() mutable { destroy_buffer(buffer); }); }
		void defer_image(uint64_t serial, VkImage image, VmaAllocation allocation)
		{
			defer(serial, [this, image, allocation]() mutable { destroy_image(image, allocation); });
		}
		// Runs the deferred actions whose serial is at most `completed`
		void collect(uint64_t completed);
		void collect_all() { collect(UINT64_MAX); }

		// Statistics for the diagnostics: blocks of video memory taken, and bytes in use
		struct Stats { uint32_t blocks = 0; uint64_t used = 0; };
		Stats stats() const;

	private:
		VmaAllocator _allocator = nullptr;
		std::deque<std::pair<uint64_t, std::function<void()>>> _deferred;
	};
}

#endif
