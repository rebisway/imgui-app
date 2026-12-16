// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - memory of the Vulkan backend, on VMA

#include "vk_memory.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
// the functions of Vulkan come from volk, through the two entry points
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace imgui_app::vk
{
	bool Memory::create(VkInstance instance, VkPhysicalDevice physical, VkDevice device, uint32_t api_version)
	{
		VmaVulkanFunctions functions{};
		functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
		functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
		VmaAllocatorCreateInfo info{};
		info.instance = instance;
		info.physicalDevice = physical;
		info.device = device;
		info.vulkanApiVersion = api_version;
		info.pVulkanFunctions = &functions;
		info.preferredLargeHeapBlockSize = 64ull * 1024 * 1024;
		return vmaCreateAllocator(&info, &_allocator) == VK_SUCCESS;
	}

	void Memory::destroy()
	{
		if (!_allocator)
			return;
		collect_all();
		vmaDestroyAllocator(_allocator);
		_allocator = nullptr;
	}

	bool Memory::create_buffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, Host host)
	{
		VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
		info.size = size;
		info.usage = usage;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		VmaAllocationCreateInfo alloc{};
		alloc.usage = VMA_MEMORY_USAGE_AUTO;
		if (host == Host::Write)
			alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		else if (host == Host::Read)
			alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo got{};
		Buffer made;
		if (vmaCreateBuffer(_allocator, &info, &alloc, &made.buffer, &made.allocation, &got) != VK_SUCCESS)
			return false;
		made.map = got.pMappedData;
		made.size = size;
		buffer = made;
		return true;
	}

	bool Memory::create_image(const VkImageCreateInfo& info, VkImage& image, VmaAllocation& allocation)
	{
		VmaAllocationCreateInfo alloc{};
		alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		return vmaCreateImage(_allocator, &info, &alloc, &image, &allocation, nullptr) == VK_SUCCESS;
	}

	void Memory::flush(const Buffer& buffer)
	{
		if (buffer.allocation)
			vmaFlushAllocation(_allocator, buffer.allocation, 0, VK_WHOLE_SIZE);
	}

	void Memory::invalidate(const Buffer& buffer)
	{
		if (buffer.allocation)
			vmaInvalidateAllocation(_allocator, buffer.allocation, 0, VK_WHOLE_SIZE);
	}

	void Memory::destroy_buffer(Buffer& buffer)
	{
		if (buffer.buffer)
			vmaDestroyBuffer(_allocator, buffer.buffer, buffer.allocation);
		buffer = Buffer();
	}

	void Memory::destroy_image(VkImage& image, VmaAllocation& allocation)
	{
		if (image)
			vmaDestroyImage(_allocator, image, allocation);
		image = VK_NULL_HANDLE;
		allocation = nullptr;
	}

	void Memory::collect(uint64_t completed)
	{
		while (!_deferred.empty() && _deferred.front().first <= completed)
		{
			std::function<void()> action = std::move(_deferred.front().second);
			_deferred.pop_front();
			action();
		}
	}

	Memory::Stats Memory::stats() const
	{
		Stats s;
		if (!_allocator)
			return s;
		VmaTotalStatistics total;
		vmaCalculateStatistics(_allocator, &total);
		s.blocks = total.total.statistics.blockCount;
		s.used = total.total.statistics.allocationBytes;
		return s;
	}
}
