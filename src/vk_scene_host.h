// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - what the scene layer on Vulkan (scene_vk.cpp) and the Vulkan backend (backend_vk.cpp) ask of each other.

#pragma once
#ifndef _IMGUI_APP_VK_SCENE_HOST_H
#define _IMGUI_APP_VK_SCENE_HOST_H

#include "backend.h"
#include "vk_memory.h"
#include <volk.h>
#include <imgui.h>
#include <imgui_impl_vulkan.h>

// Since Dear ImGui 1.92.3 a texture is a sampled image drawn with the sampler of the backend: the sampler argument is gone
#if IMGUI_VERSION_NUM >= 19230
#define IMGUI_APP_ADD_TEXTURE(sampler, view, layout) ImGui_ImplVulkan_AddTexture(view, layout)
#else
#define IMGUI_APP_ADD_TEXTURE(sampler, view, layout) ImGui_ImplVulkan_AddTexture(sampler, view, layout)
#endif

struct ImGuiContext;

namespace imgui_app::vk
{
	// The device and its helpers, as the backend made them
	struct HostInfo
	{
		VkInstance instance = VK_NULL_HANDLE;
		VkPhysicalDevice physical = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VkQueue queue = VK_NULL_HANDLE;
		uint32_t family = 0;
		Memory* memory = nullptr;
		ImGuiContext* main_context = nullptr;		// the context which owns the descriptors of the textures of ImGui
		VkFormat color_format = VK_FORMAT_UNDEFINED;	// of the swapchain; undefined until the first one exists
		int frames_in_flight = 2;
	};

	// Implemented by the backend
	class SceneHost
	{
	public:
		virtual ~SceneHost() = default;
		virtual HostInfo host_info() = 0;
		// Serial of the last submit: what is released now may be freed when the frames up to it are over (Memory::defer)
		virtual uint64_t host_submitted() = 0;
		// The frame of the main window being built (0 to frames_in_flight - 1)
		virtual int host_frame_slot() = 0;
		// Waits until the resources of the frame slot are no longer read by the card; they may then be written
		virtual void host_prepare_frame() = 0;
		// Draws the frame of the main window: the scene (SceneRecorder::record) then `data`
		virtual void host_draw_frame(ImDrawData* data, const float clear[4]) = 0;
	};

	// Implemented by the scene layer; the backend calls it while it records a frame
	class SceneRecorder
	{
	public:
		virtual ~SceneRecorder() = default;
		// begin() was called for this frame: the backend draws the scene and then the interface over it
		virtual bool frame_active() const = 0;
		// Records the transfers and the scene into `command`: it begins and ends its own render pass on `color_view` (cleared, then left
		// in COLOR_ATTACHMENT_OPTIMAL for the pass of the interface, which loads it). False when it could not: the interface then
		// clears the image itself.
		virtual bool record(VkCommandBuffer command, VkImageView color_view, VkExtent2D extent, int slot) = 0;
		virtual void end_frame() = 0;
		// The views of the swapchain were destroyed
		virtual void swapchain_changed() = 0;
		// Frees everything: the device is going away
		virtual void shutdown() = 0;
	};

	// `recorder` receives the same object, seen by the backend
	std::unique_ptr<SceneDevice> make_vk_scene(SceneHost& host, SceneRecorder*& recorder);
}

#endif
