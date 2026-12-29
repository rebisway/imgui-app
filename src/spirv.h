// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - GLSL (Vulkan dialect, #version 450) to SPIR-V at run time, for the shaders of the scene layer on Vulkan.

#pragma once
#ifndef _IMGUI_APP_SPIRV_H
#define _IMGUI_APP_SPIRV_H

#include <cstdint>
#include <string>
#include <vector>

namespace imgui_app
{
	enum class ShaderStage { Vertex, Fragment, Compute };

	// True when the library was built with glslang (IMGUI_APP_GLSLANG)
	bool spirv_available();
	// Version of the compiler, part of what names a cached SPIR-V
	std::string spirv_version();
	// Compiles `source` (the dialect of imgui_app_scene.h: set/binding/location, gl_VertexIndex) to SPIR-V words. On failure returns false
	// and the log of the compiler is in `error`.
	bool compile_spirv(ShaderStage stage, const std::string& source, std::vector<std::uint32_t>& spirv, std::string& error);
}

#endif
