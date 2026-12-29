# imgui-app - static library: window, OpenGL context, fonts, main loop and test driver for Dear ImGui applications.
# Use: add_subdirectory(<imgui-app> imgui-app) and link the target imgui_app. Dear ImGui 1.92.1 (third/imgui) and, on Windows, a
# prebuilt GLFW 3.3 (third/glfw) are included; IMGUI_APP_IMGUI_DIR and IMGUI_APP_GLFW_DIR choose other copies.
cmake_minimum_required(VERSION 3.16)
project(imgui_app LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(IMGUI_APP_IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third/imgui" CACHE PATH "Dear ImGui folder (imgui.cpp and backends/)")
# Windows: folder holding include/GLFW and lib-vc-x64/glfw3.lib. Elsewhere (or if the target glfw exists): GLFW of the system.
set(IMGUI_APP_GLFW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third/glfw" CACHE PATH "Folder with a prebuilt GLFW (Windows)")
if(NOT IMGUI_APP_IMGUI_DIR OR NOT EXISTS "${IMGUI_APP_IMGUI_DIR}/imgui.cpp")
	message(FATAL_ERROR "imgui-app: set IMGUI_APP_IMGUI_DIR to the Dear ImGui folder")
endif()

# Dear ImGui and its GLFW/OpenGL3 backends are built here: the application must not compile them again
add_library(imgui_app STATIC
	src/imgui_app.cpp
	src/bridge.cpp
	src/platform.cpp
	src/render.cpp
	src/scene.cpp
	src/scene_gl.cpp
	src/spirv.cpp
	src/backend_gl.cpp
	src/backend_vk.cpp
	${IMGUI_APP_IMGUI_DIR}/imgui.cpp
	${IMGUI_APP_IMGUI_DIR}/imgui_draw.cpp
	${IMGUI_APP_IMGUI_DIR}/imgui_tables.cpp
	${IMGUI_APP_IMGUI_DIR}/imgui_widgets.cpp
	${IMGUI_APP_IMGUI_DIR}/backends/imgui_impl_glfw.cpp
	${IMGUI_APP_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui_app PUBLIC include ${IMGUI_APP_IMGUI_DIR} ${IMGUI_APP_IMGUI_DIR}/backends)
target_include_directories(imgui_app PRIVATE src)
# stb/stb_image.h and stb/stb_image_write.h (public domain) for the application; it compiles their implementation itself
target_include_directories(imgui_app PUBLIC third)
target_compile_definitions(imgui_app PUBLIC GLFW_INCLUDE_NONE)

if(TARGET glfw)
	target_link_libraries(imgui_app PUBLIC glfw)
elseif(WIN32 AND IMGUI_APP_GLFW_DIR)
	target_include_directories(imgui_app PUBLIC ${IMGUI_APP_GLFW_DIR}/include)
	target_link_libraries(imgui_app PUBLIC ${IMGUI_APP_GLFW_DIR}/lib-vc-x64/glfw3.lib)
else()
	find_package(glfw3 3.3 REQUIRED)
	target_link_libraries(imgui_app PUBLIC glfw)
endif()

if(WIN32)
	target_link_libraries(imgui_app PUBLIC opengl32 gdi32 shell32 user32 ole32 comdlg32)
	target_compile_definitions(imgui_app PUBLIC NOMINMAX)
else()
	find_package(OpenGL REQUIRED)
	find_package(Threads REQUIRED)
	target_link_libraries(imgui_app PUBLIC OpenGL::GL Threads::Threads)
	if(APPLE)
		target_link_libraries(imgui_app PUBLIC "-framework Cocoa" "-framework IOKit" "-framework CoreVideo" "-framework CoreFoundation")
		target_compile_definitions(imgui_app PUBLIC GL_SILENCE_DEPRECATION)
	endif()
endif()
if(MSVC)
	target_compile_options(imgui_app PRIVATE /utf-8 /W3 /wd4244 /wd4267 /wd4996)
	target_compile_definitions(imgui_app PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# Vulkan: Vulkan-Headers and volk (third/vulkan, third/volk) are included; the Vulkan library itself is loaded at run time, so the
# program still starts, on OpenGL, where it is missing. macOS: MoltenVK is found by volk (libvulkan.dylib or libMoltenVK.dylib).
option(IMGUI_APP_VULKAN "Build the Vulkan backend" ON)
if(IMGUI_APP_VULKAN)
	target_sources(imgui_app PRIVATE src/vk_memory.cpp src/scene_vk.cpp third/volk/volk.c ${IMGUI_APP_IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
	target_include_directories(imgui_app PRIVATE third/vulkan/include third/volk third/vma)
	target_compile_definitions(imgui_app PRIVATE IMGUI_APP_HAS_VULKAN IMGUI_IMPL_VULKAN_USE_VOLK)
	target_link_libraries(imgui_app PUBLIC ${CMAKE_DL_LIBS})

	# glslang compiles the GLSL of the scene layer to SPIR-V at run time (the OpenGL backend does not need it). It is downloaded and built
	# with the library (CMake 3.16+, git and network at the configuration); IMGUI_APP_GLSLANG=OFF leaves it out, and the scene layer
	# is then only on OpenGL.
	option(IMGUI_APP_GLSLANG "Compile shaders to SPIR-V with glslang (scene layer on Vulkan)" ON)
	if(IMGUI_APP_GLSLANG)
		include(FetchContent)
		set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
		set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
		set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
		set(ENABLE_CTEST OFF CACHE BOOL "" FORCE)
		set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
		set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
		set(SKIP_GLSLANG_INSTALL ON CACHE BOOL "" FORCE)
		FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git GIT_TAG 16.7.0 GIT_SHALLOW TRUE)
		FetchContent_MakeAvailable(glslang)
		target_link_libraries(imgui_app PRIVATE glslang SPIRV)
		target_compile_definitions(imgui_app PRIVATE IMGUI_APP_HAS_GLSLANG)
	endif()
endif()

option(IMGUI_APP_EXAMPLE "Build the examples" OFF)
if(IMGUI_APP_EXAMPLE)
	add_executable(imgui_app_example example/main.cpp)
	add_executable(imgui_app_scene_test example/scene_test.cpp)
	target_link_libraries(imgui_app_scene_test PRIVATE imgui_app)
	target_link_libraries(imgui_app_example PRIVATE imgui_app)
	foreach(name interface shader feedback mesh compute)
		add_executable(imgui_app_${name} example/${name}.cpp)
		target_link_libraries(imgui_app_${name} PRIVATE imgui_app)
		if(MSVC)
			target_compile_options(imgui_app_${name} PRIVATE /utf-8)
		endif()
	endforeach()
endif()
