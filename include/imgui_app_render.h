// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - drawing layer: textures, off-screen drawing and reading of the window, the same whatever the graphics API
// (OpenGL 3 today). The application never calls the graphics API itself: it goes through these functions, which work on the
// main window of run() and must be called from the thread of the loop.

#pragma once
#ifndef _IMGUI_APP_RENDER_H
#define _IMGUI_APP_RENDER_H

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

	// A picture drawn off screen: ImGui draw data in, pixels or a texture out
	class Target
	{
	public:
		virtual ~Target() = default;
		// False when the target could not be created
		virtual bool valid() const = 0;
		// Draws the data into the target, cleared to black first; `data` is laid out for the size of the target (scale 1)
		virtual void draw(ImDrawData* data) = 0;
		// The picture as RGBA, rows from the top
		virtual bool read(std::vector<uint8_t>& rgba) = 0;
		// The picture as a texture, to show with AddImage; uv0 and uv1 are the corners to give so that it is upright
		virtual ImTextureID texture() const = 0;
		virtual ImVec2 uv0() const = 0;
		virtual ImVec2 uv1() const = 0;
	};
	std::unique_ptr<Target> create_target(int width, int height);

	// ---- The window ----

	// The picture of the main window as it was just drawn (before it is shown), RGBA, rows from the top
	bool read_window(std::vector<uint8_t>& rgba, int& width, int& height);
}

#endif
