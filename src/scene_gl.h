// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the scene layer of the OpenGL backend

#pragma once
#ifndef _IMGUI_APP_SCENE_GL_H
#define _IMGUI_APP_SCENE_GL_H

#include "backend.h"

namespace imgui_app
{
	// `glsl_version`: the first line of the shaders, for example "#version 330 core"
	std::unique_ptr<SceneDevice> make_gl_scene(const char* glsl_version);
}

#endif
