// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - the OpenGL functions the library calls itself. GLFW is built with GLFW_INCLUDE_NONE.

#pragma once
#ifndef _IMGUI_APP_GL_H
#define _IMGUI_APP_GL_H

#ifdef _WIN32
#include <Windows.h>
#endif
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif

#endif
