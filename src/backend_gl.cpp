// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - OpenGL 3 backend: context, drawing of ImGui, textures, off-screen targets and reading of the window.

#include "backend.h"
#include "gl.h"
#include "scene_gl.h"
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <algorithm>
#include <cstring>
#include <unordered_set>
#include <utility>

// Constants above OpenGL 1.1 (the headers of Windows stop there)
#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE_SWIZZLE_A
#define GL_TEXTURE_SWIZZLE_A 0x8E45
#endif
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif

namespace imgui_app
{
	namespace
	{
		constexpr unsigned FRAMEBUFFER = 0x8D40, COLOR_ATTACHMENT0 = 0x8CE0, FRAMEBUFFER_COMPLETE = 0x8CD5, FRAMEBUFFER_BINDING = 0x8CA6;
		constexpr unsigned TEXTURE_BINDING_2D = 0x8069;
		constexpr unsigned TEXTURE0 = 0x84C0, RGBA16F = 0x881A;
		constexpr unsigned ARRAY_BUFFER = 0x8892, STATIC_DRAW = 0x88E4, RENDERBUFFER = 0x8D41, DEPTH_ATTACHMENT = 0x8D00;
		constexpr unsigned DEPTH_COMPONENT16 = 0x81A5, DEPTH_COMPONENT24 = 0x81A6, MAX_SAMPLES = 0x8D57, READ_FRAMEBUFFER = 0x8CA8, DRAW_FRAMEBUFFER = 0x8CA9, ARRAY_BUFFER_BINDING = 0x8894;

		// A mesh of render::create_mesh()
		struct GLMesh
		{
			unsigned array = 0, buffer = 0, instances = 0;
			int count = 0, copies = 0;
		};
		constexpr unsigned CURRENT_PROGRAM = 0x8B8D, VERTEX_ARRAY_BINDING = 0x85B5;
		constexpr unsigned VERTEX_SHADER = 0x8B31, FRAGMENT_SHADER = 0x8B30, COMPILE_STATUS = 0x8B81, LINK_STATUS = 0x8B82;

		// OpenGL 3 functions the headers of Windows do not declare, loaded at run time
		struct Ext
		{
			void (APIENTRY* GenFramebuffers)(int, unsigned*) = nullptr;
			void (APIENTRY* DeleteFramebuffers)(int, const unsigned*) = nullptr;
			void (APIENTRY* BindFramebuffer)(unsigned, unsigned) = nullptr;
			void (APIENTRY* FramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int) = nullptr;
			unsigned (APIENTRY* CheckFramebufferStatus)(unsigned) = nullptr;
			void (APIENTRY* GenerateMipmap)(unsigned) = nullptr;
			bool framebuffers = false;
			unsigned (APIENTRY* CreateShader)(unsigned) = nullptr;
			void (APIENTRY* ShaderSource)(unsigned, int, const char* const*, const int*) = nullptr;
			void (APIENTRY* CompileShader)(unsigned) = nullptr;
			void (APIENTRY* GetShaderiv)(unsigned, unsigned, int*) = nullptr;
			void (APIENTRY* GetShaderInfoLog)(unsigned, int, int*, char*) = nullptr;
			void (APIENTRY* DeleteShader)(unsigned) = nullptr;
			unsigned (APIENTRY* CreateProgram)() = nullptr;
			void (APIENTRY* AttachShader)(unsigned, unsigned) = nullptr;
			void (APIENTRY* LinkProgram)(unsigned) = nullptr;
			void (APIENTRY* GetProgramiv)(unsigned, unsigned, int*) = nullptr;
			void (APIENTRY* DeleteProgram)(unsigned) = nullptr;
			void (APIENTRY* UseProgram)(unsigned) = nullptr;
			int (APIENTRY* GetUniformLocation)(unsigned, const char*) = nullptr;
			void (APIENTRY* Uniform4fv)(int, int, const float*) = nullptr;
			void (APIENTRY* Uniform1i)(int, int) = nullptr;
			void (APIENTRY* ActiveTexture)(unsigned) = nullptr;
			void (APIENTRY* GenVertexArrays)(int, unsigned*) = nullptr;
			void (APIENTRY* BindVertexArray)(unsigned) = nullptr;
			void (APIENTRY* GenBuffers)(int, unsigned*) = nullptr;
			void (APIENTRY* BindBuffer)(unsigned, unsigned) = nullptr;
			void (APIENTRY* BufferData)(unsigned, std::ptrdiff_t, const void*, unsigned) = nullptr;
			void (APIENTRY* DeleteBuffers)(int, const unsigned*) = nullptr;
			void (APIENTRY* DeleteVertexArrays)(int, const unsigned*) = nullptr;
			void (APIENTRY* VertexAttribPointer)(unsigned, int, unsigned, unsigned char, int, const void*) = nullptr;
			void (APIENTRY* EnableVertexAttribArray)(unsigned) = nullptr;
			void (APIENTRY* GenRenderbuffers)(int, unsigned*) = nullptr;
			void (APIENTRY* BindRenderbuffer)(unsigned, unsigned) = nullptr;
			void (APIENTRY* RenderbufferStorage)(unsigned, unsigned, int, int) = nullptr;
			void (APIENTRY* FramebufferRenderbuffer)(unsigned, unsigned, unsigned, unsigned) = nullptr;
			void (APIENTRY* DeleteRenderbuffers)(int, const unsigned*) = nullptr;
			void (APIENTRY* RenderbufferStorageMultisample)(unsigned, int, unsigned, int, int) = nullptr;
			void (APIENTRY* BlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned) = nullptr;
			void (APIENTRY* VertexAttribDivisor)(unsigned, unsigned) = nullptr;
			void (APIENTRY* DrawArraysInstanced)(unsigned, int, int, int) = nullptr;
			void (APIENTRY* BlendFuncSeparate)(unsigned, unsigned, unsigned, unsigned) = nullptr;
			bool shaders = false, multisample = false;

			void load()
			{
				if (loaded)
					return;
				loaded = true;
				auto get = [](auto& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(glfwGetProcAddress(name)); return f != nullptr; };
				get(GenerateMipmap, "glGenerateMipmap");
				shaders = get(CreateShader, "glCreateShader") & get(ShaderSource, "glShaderSource") & get(CompileShader, "glCompileShader")
					& get(GetShaderiv, "glGetShaderiv") & get(GetShaderInfoLog, "glGetShaderInfoLog") & get(DeleteShader, "glDeleteShader")
					& get(CreateProgram, "glCreateProgram") & get(AttachShader, "glAttachShader") & get(LinkProgram, "glLinkProgram")
					& get(GetProgramiv, "glGetProgramiv") & get(DeleteProgram, "glDeleteProgram") & get(UseProgram, "glUseProgram")
					& get(GetUniformLocation, "glGetUniformLocation") & get(Uniform4fv, "glUniform4fv") & get(Uniform1i, "glUniform1i") & get(ActiveTexture, "glActiveTexture")
					& get(GenVertexArrays, "glGenVertexArrays") & get(BindVertexArray, "glBindVertexArray")
					& get(GenBuffers, "glGenBuffers") & get(BindBuffer, "glBindBuffer") & get(BufferData, "glBufferData")
					& get(DeleteBuffers, "glDeleteBuffers") & get(DeleteVertexArrays, "glDeleteVertexArrays")
					& get(VertexAttribPointer, "glVertexAttribPointer") & get(EnableVertexAttribArray, "glEnableVertexAttribArray")
					& get(GenRenderbuffers, "glGenRenderbuffers") & get(BindRenderbuffer, "glBindRenderbuffer")
					& get(RenderbufferStorage, "glRenderbufferStorage") & get(FramebufferRenderbuffer, "glFramebufferRenderbuffer")
					& get(DeleteRenderbuffers, "glDeleteRenderbuffers")
					& get(VertexAttribDivisor, "glVertexAttribDivisor") & get(DrawArraysInstanced, "glDrawArraysInstanced") & get(BlendFuncSeparate, "glBlendFuncSeparate");
				multisample = get(RenderbufferStorageMultisample, "glRenderbufferStorageMultisample") & get(BlitFramebuffer, "glBlitFramebuffer");
				framebuffers = get(GenFramebuffers, "glGenFramebuffers") & get(DeleteFramebuffers, "glDeleteFramebuffers")
					& get(BindFramebuffer, "glBindFramebuffer") & get(FramebufferTexture2D, "glFramebufferTexture2D")
					& get(CheckFramebufferStatus, "glCheckFramebufferStatus");
			}
		private:
			bool loaded = false;
		};
		Ext ext;

		unsigned format_of(render::Format f) { return f == render::Format::BGRA ? GL_BGRA : GL_RGBA; }
		GLuint id_of(ImTextureID t) { return (GLuint)(uintptr_t)t; }

		// The most samples per pixel of the pictures of the meshes
		int most_samples()
		{
			ext.load();
			GLint most = 1;
			if (ext.multisample)
				glGetIntegerv(MAX_SAMPLES, &most);
			return most >= 8 ? 8 : most >= 4 ? 4 : most >= 2 ? 2 : 1;
		}

		// Rows of a picture read from the bottom, turned to start from the top
		void flip(std::vector<uint8_t>& rgba, int width, int height)
		{
			const size_t row = (size_t)width * 4;
			std::vector<uint8_t> line(row);
			for (int y = 0; y < height / 2; y++)
			{
				uint8_t* a = rgba.data() + y * row;
				uint8_t* b = rgba.data() + (height - 1 - y) * row;
				std::copy(a, a + row, line.data());
				std::copy(b, b + row, a);
				std::copy(line.data(), line.data() + row, b);
			}
		}

		// A texture the size of the picture and a framebuffer drawing into it
		class GLTarget : public render::Target
		{
		public:
			GLTarget(int width, int height, bool floating = false) : _width(width), _height(height), _floating(floating)
			{
				ext.load();
				if (!ext.framebuffers || width <= 0 || height <= 0)
					return;
				GLint previous_texture = 0, previous_frame = 0;
				glGetIntegerv(TEXTURE_BINDING_2D, &previous_texture);
				glGetIntegerv(FRAMEBUFFER_BINDING, &previous_frame);
				glGenTextures(1, &_texture);
				glBindTexture(GL_TEXTURE_2D, _texture);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				glTexImage2D(GL_TEXTURE_2D, 0, floating ? RGBA16F : GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
				ext.GenFramebuffers(1, &_frame);
				ext.BindFramebuffer(FRAMEBUFFER, _frame);
				ext.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, GL_TEXTURE_2D, _texture, 0);
				_valid = ext.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)previous_frame);
				glBindTexture(GL_TEXTURE_2D, (GLuint)previous_texture);
			}
			~GLTarget() override
			{
				free_samples();
				if (_depth)
					ext.DeleteRenderbuffers(1, &_depth);
				if (_frame)
					ext.DeleteFramebuffers(1, &_frame);
				if (_texture)
					glDeleteTextures(1, &_texture);
			}
			bool valid() const override { return _valid; }

			static inline unsigned int* repeat_mask = nullptr;		// Backend::repeated_images

			// Gives the program its textures; `bound` receives the ones the units had
			static void bind_images(unsigned program, const ImTextureID* images, int count, GLint* bound)
			{
				const unsigned int round = repeat_mask ? std::exchange(*repeat_mask, 0u) : 0u;
				// from the last unit down, which leaves the first one active
				for (int i = render::shader_images - 1; i >= 0; i--)
				{
					ext.ActiveTexture(TEXTURE0 + i);
					glGetIntegerv(TEXTURE_BINDING_2D, &bound[i]);
					glBindTexture(GL_TEXTURE_2D, i < count ? id_of(images[i]) : 0);
					if (i < count && images[i])
					{
						const GLint wrap = round >> i & 1 ? GL_REPEAT : GL_CLAMP_TO_EDGE;
						glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
						glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
					}
					const std::string name = "image" + std::to_string(i);
					ext.Uniform1i(ext.GetUniformLocation(program, name.c_str()), i);
				}
			}

			static void restore_images(const GLint* bound)
			{
				for (int i = render::shader_images - 1; i >= 0; i--)
				{
					ext.ActiveTexture(TEXTURE0 + i);
					glBindTexture(GL_TEXTURE_2D, (GLuint)bound[i]);
				}
			}

			void draw_meshes(render::Shader shader, const render::MeshDraw* draws, int draw_count, const float* clear,
				const ImTextureID* images, int count, int samples, const render::Shadow*) override
			{
				if (!_valid || !shader)
					return;
				GLint frame = 0, program = 0, array = 0;
				glGetIntegerv(FRAMEBUFFER_BINDING, &frame);
				glGetIntegerv(CURRENT_PROGRAM, &program);
				glGetIntegerv(VERTEX_ARRAY_BINDING, &array);
				const bool smooth = make_samples(samples);
				ext.BindFramebuffer(FRAMEBUFFER, smooth ? _sample_frame : _frame);
				if (!smooth && !_depth)							// made at the first mesh
				{
					ext.GenRenderbuffers(1, &_depth);
					ext.BindRenderbuffer(RENDERBUFFER, _depth);
					ext.RenderbufferStorage(RENDERBUFFER, DEPTH_COMPONENT16, _width, _height);
					ext.FramebufferRenderbuffer(FRAMEBUFFER, DEPTH_ATTACHMENT, RENDERBUFFER, _depth);
					ext.BindRenderbuffer(RENDERBUFFER, 0);
				}
				glViewport(0, 0, _width, _height);
				glDisable(GL_SCISSOR_TEST);
				glDisable(GL_BLEND);
				glDisable(GL_CULL_FACE);
				glEnable(GL_DEPTH_TEST);
				glDepthFunc(GL_LESS);
				glDepthMask(GL_TRUE);
				glClearColor(clear[0], clear[1], clear[2], clear[3]);
				glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
				_shaded = true;
				ext.UseProgram((unsigned)shader);
				const GLint location = ext.GetUniformLocation((unsigned)shader, "param");
				GLint bound[render::shader_images]{};
				bind_images((unsigned)shader, images, count, bound);
				bool blending = false;
				for (int i = 0; i < draw_count; i++)
				{
					const GLMesh* m = (const GLMesh*)draws[i].mesh;
					if (!m)
						continue;
					if (draws[i].blend != blending)
					{
						blending = draws[i].blend;
						(blending ? glEnable : glDisable)(GL_BLEND);
						glDepthMask(blending ? GL_FALSE : GL_TRUE);
						ext.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
					}
					ext.Uniform4fv(location, render::shader_params / 4, draws[i].params);
					ext.BindVertexArray(m->array);
					ext.DrawArraysInstanced(GL_TRIANGLES, 0, m->count, m->copies);
				}
				restore_images(bound);
				glDisable(GL_DEPTH_TEST);
				glDisable(GL_BLEND);
				glDepthMask(GL_TRUE);
				if (smooth)
				{
					ext.BindFramebuffer(READ_FRAMEBUFFER, _sample_frame);
					ext.BindFramebuffer(DRAW_FRAMEBUFFER, _frame);
					ext.BlitFramebuffer(0, 0, _width, _height, 0, 0, _width, _height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
				}
				ext.BindVertexArray((unsigned)array);
				ext.UseProgram((unsigned)program);
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)frame);
			}

			void shade(render::Shader shader, const float* params, const ImTextureID* images, int count) override
			{
				if (!_valid || !shader)
					return;
				GLint frame = 0, program = 0, array = 0;
				glGetIntegerv(FRAMEBUFFER_BINDING, &frame);
				glGetIntegerv(CURRENT_PROGRAM, &program);
				glGetIntegerv(VERTEX_ARRAY_BINDING, &array);
				// a core profile draws nothing without a vertex array, even an empty one
				static unsigned empty = 0;
				if (!empty)
					ext.GenVertexArrays(1, &empty);
				ext.BindFramebuffer(FRAMEBUFFER, _frame);
				glViewport(0, 0, _width, _height);
				glDisable(GL_SCISSOR_TEST);
				glDisable(GL_BLEND);
				glDisable(GL_DEPTH_TEST);
				glDisable(GL_CULL_FACE);
				_shaded = true;
				ext.UseProgram((unsigned)shader);
				ext.Uniform4fv(ext.GetUniformLocation((unsigned)shader, "param"), render::shader_params / 4, params);
				GLint bound[render::shader_images]{};
				bind_images((unsigned)shader, images, count, bound);
				ext.BindVertexArray(empty);
				glDrawArrays(GL_TRIANGLES, 0, 3);
				restore_images(bound);
				ext.BindVertexArray((unsigned)array);
				ext.UseProgram((unsigned)program);
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)frame);
			}

			void draw(ImDrawData* data) override
			{
				if (!_valid)
					return;
				GLint previous = 0;
				glGetIntegerv(FRAMEBUFFER_BINDING, &previous);
				ext.BindFramebuffer(FRAMEBUFFER, _frame);
				glViewport(0, 0, _width, _height);
				glDisable(GL_SCISSOR_TEST);
				glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
				glClear(GL_COLOR_BUFFER_BIT);
				ImGui_ImplOpenGL3_RenderDrawData(data);
				_shaded = false;
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)previous);
			}

			bool read(std::vector<uint8_t>& rgba) override
			{
				if (!_valid || _floating)
					return false;
				GLint previous = 0;
				glGetIntegerv(FRAMEBUFFER_BINDING, &previous);
				ext.BindFramebuffer(FRAMEBUFFER, _frame);
				rgba.resize((size_t)_width * _height * 4);
				glPixelStorei(GL_PACK_ALIGNMENT, 4);
				glReadPixels(0, 0, _width, _height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)previous);
				if (!_shaded)
					flip(rgba, _width, _height);
				return true;
			}

			bool read_floats(std::vector<float>& rgba) override
			{
				if (!_valid || !_floating)
					return false;
				GLint previous = 0;
				glGetIntegerv(FRAMEBUFFER_BINDING, &previous);
				ext.BindFramebuffer(FRAMEBUFFER, _frame);
				rgba.resize((size_t)_width * _height * 4);
				glPixelStorei(GL_PACK_ALIGNMENT, 4);
				// only a shader writes floats: the first row is the top one
				glReadPixels(0, 0, _width, _height, GL_RGBA, GL_FLOAT, rgba.data());
				ext.BindFramebuffer(FRAMEBUFFER, (unsigned)previous);
				return true;
			}

			ImTextureID texture() const override { return (ImTextureID)(uintptr_t)_texture; }
			// ImGui draws from the bottom row, a shader from the first one (see render::create_shader)
			ImVec2 uv0() const override { return ImVec2(0.0f, _shaded ? 0.0f : 1.0f); }
			ImVec2 uv1() const override { return ImVec2(1.0f, _shaded ? 1.0f : 0.0f); }

		private:
			void free_samples()
			{
				if (_sample_frame)
					ext.DeleteFramebuffers(1, &_sample_frame);
				if (_sample_buffers[0])
					ext.DeleteRenderbuffers(2, _sample_buffers);
				_sample_frame = _sample_buffers[0] = _sample_buffers[1] = 0;
			}

			// The framebuffer of several samples per pixel, averaged into the picture afterwards; false to draw into the picture at once.
			// Made again when the number asked changes
			bool make_samples(int asked)
			{
				if (asked == _asked)
					return _sample_frame != 0;
				free_samples();
				_asked = asked;
				const int most = most_samples();
				int samples = 8;
				while (samples > 1 && (samples > asked || samples > most))
					samples /= 2;
				if (samples < 2 || _floating)
					return false;
				ext.GenFramebuffers(1, &_sample_frame);
				ext.GenRenderbuffers(2, _sample_buffers);
				ext.BindFramebuffer(FRAMEBUFFER, _sample_frame);
				for (int i = 0; i < 2; i++)
				{
					ext.BindRenderbuffer(RENDERBUFFER, _sample_buffers[i]);
					ext.RenderbufferStorageMultisample(RENDERBUFFER, samples, i ? DEPTH_COMPONENT24 : GL_RGBA8, _width, _height);
					ext.FramebufferRenderbuffer(FRAMEBUFFER, i ? DEPTH_ATTACHMENT : COLOR_ATTACHMENT0, RENDERBUFFER, _sample_buffers[i]);
				}
				ext.BindRenderbuffer(RENDERBUFFER, 0);
				if (ext.CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE)
					free_samples();
				return _sample_frame != 0;
			}

			int _width, _height;
			unsigned _sample_frame = 0, _sample_buffers[2]{};		// colours, then depths
			int _asked = 1;
			GLuint _texture = 0, _frame = 0;
			bool _valid = false;
			bool _shaded = false, _floating = false;
			unsigned _depth = 0;
		};

		class OpenGLBackend : public Backend
		{
		public:
			const char* name() const override { return "OpenGL"; }
			// The renderer and the version the driver reports, once the context is current
			std::string device_name() const override
			{
				const char* renderer = (const char*)glGetString(GL_RENDERER);
				const char* version = (const char*)glGetString(GL_VERSION);
				if (!renderer)
					return std::string();
				return std::string(renderer) + (version ? std::string(" (") + version + ")" : std::string());
			}

			void window_hints() override
			{
#ifdef __APPLE__
				// macOS only gives a core profile of OpenGL when it is asked 3.2 with the forward compatibility
				glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
				glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
				glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
				_glsl = "#version 150";
				_scene_glsl = "#version 150";
#else
				glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
				glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
				_glsl = "#version 130";
				_scene_glsl = "#version 330 core";
#endif
				glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
			}

			GLFWwindow* create_window(int width, int height, const char* title, GLFWwindow* main) override
			{
				// the hints of the main window still hold: same version and profile; the textures are shared with its context
				glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
				GLFWwindow* window = glfwCreateWindow(width, height, title, nullptr, main);
				glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
				return window;
			}

			bool init_window(GLFWwindow* window, bool main_window) override
			{
				GLFWwindow* previous = glfwGetCurrentContext();
				glfwMakeContextCurrent(window);
				glfwSwapInterval(main_window ? 1 : 0);				// the main window waits for the vertical blank, not the others too
				ImGui_ImplGlfw_InitForOpenGL(window, true);
				ImGui_ImplOpenGL3_Init(_glsl);
				if (!main_window)
					glfwMakeContextCurrent(previous);
				return true;
			}

			void shutdown_window(GLFWwindow* window) override
			{
				GLFWwindow* previous = glfwGetCurrentContext();
				glfwMakeContextCurrent(window);
				ImGui_ImplOpenGL3_Shutdown();						// the textures shared with the main context stay
				ImGui_ImplGlfw_Shutdown();
				if (previous && previous != window)
					glfwMakeContextCurrent(previous);
			}

			GLFWwindow* make_current(GLFWwindow* window) override
			{
				GLFWwindow* previous = glfwGetCurrentContext();
				glfwMakeContextCurrent(window);
				return previous;
			}

			void new_frame() override { ImGui_ImplOpenGL3_NewFrame(); }

			void draw(GLFWwindow* window, ImDrawData* data, const float clear[4]) override
			{
				int w, h;
				glfwGetFramebufferSize(window, &w, &h);
				glViewport(0, 0, w, h);
				glClearColor(clear[0], clear[1], clear[2], clear[3]);
				glClear(GL_COLOR_BUFFER_BIT);
				ImGui_ImplOpenGL3_RenderDrawData(data);
			}

			SceneDevice* scene_device() override
			{
				if (!_scene)
					_scene = make_gl_scene(_scene_glsl);
				return _scene.get();
			}

			void present(GLFWwindow* window) override { glfwSwapBuffers(window); }
			void set_vsync(bool on) override { glfwSwapInterval(on ? 1 : 0); }

			bool read_window(GLFWwindow* window, std::vector<uint8_t>& rgba, int& width, int& height) override
			{
				glfwGetFramebufferSize(window, &width, &height);
				if (width <= 0 || height <= 0)
					return false;
				rgba.resize((size_t)width * height * 4);
				glPixelStorei(GL_PACK_ALIGNMENT, 4);
				glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
				flip(rgba, width, height);
				return true;
			}

			ImTextureID create_texture(int width, int height, render::Format format, bool mipmaps, bool opaque, const void* pixels, int stride) override
			{
				ext.load();
				if (width <= 0 || height <= 0)
					return 0;
				mipmaps = mipmaps && ext.GenerateMipmap;
				GLint previous = 0;
				glGetIntegerv(TEXTURE_BINDING_2D, &previous);
				GLuint id = 0;
				glGenTextures(1, &id);
				glBindTexture(GL_TEXTURE_2D, id);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				if (opaque)
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				glPixelStorei(GL_UNPACK_ROW_LENGTH, stride > width ? stride : 0);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, format_of(format), GL_UNSIGNED_BYTE, pixels);
				glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
				if (mipmaps)
				{
					if (pixels)
						ext.GenerateMipmap(GL_TEXTURE_2D);
					_mipmapped.insert(id);
				}
				glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
				return (ImTextureID)(uintptr_t)id;
			}

			void update_texture(ImTextureID texture, int width, int height, render::Format format, const void* pixels, int stride) override
			{
				if (!texture || !pixels)
					return;
				GLint previous = 0;
				glGetIntegerv(TEXTURE_BINDING_2D, &previous);
				glBindTexture(GL_TEXTURE_2D, id_of(texture));
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				glPixelStorei(GL_UNPACK_ROW_LENGTH, stride > width ? stride : 0);
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, format_of(format), GL_UNSIGNED_BYTE, pixels);
				glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
				if (_mipmapped.count(id_of(texture)))
					ext.GenerateMipmap(GL_TEXTURE_2D);
				glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
			}

			void destroy_texture(ImTextureID texture) override
			{
				if (!texture)
					return;
				GLuint id = id_of(texture);
				_mipmapped.erase(id);
				glDeleteTextures(1, &id);
			}

			render::Shader create_shader(const std::string& vertex, const std::string& fragment, bool, std::string* error) override
			{
				ext.load();
				if (!ext.shaders)
				{
					if (error)
						*error = "shaders are not available";
					return 0;
				}
				const unsigned program = ext.CreateProgram();
				for (const auto& [type, source] : { std::pair{ VERTEX_SHADER, &vertex }, std::pair{ FRAGMENT_SHADER, &fragment } })
				{
					const unsigned s = ext.CreateShader(type);
					const char* text = source->c_str();
					ext.ShaderSource(s, 1, &text, nullptr);
					ext.CompileShader(s);
					int ok = 0;
					ext.GetShaderiv(s, COMPILE_STATUS, &ok);
					if (!ok)
					{
						char log[2048] = "";
						ext.GetShaderInfoLog(s, sizeof(log), nullptr, log);
						if (error)
							*error = log;
						if (this->log)
							this->log(std::string("shader error: ") + log);
						ext.DeleteShader(s);
						ext.DeleteProgram(program);
						return 0;
					}
					ext.AttachShader(program, s);
					ext.DeleteShader(s);		// freed with the program
				}
				ext.LinkProgram(program);
				int ok = 0;
				ext.GetProgramiv(program, LINK_STATUS, &ok);
				if (!ok)
				{
					if (error)
						*error = "the shader does not link";
					ext.DeleteProgram(program);
					return 0;
				}
				if (this->log)
					this->log("shader compiled");
				return program;
			}
			void destroy_shader(render::Shader shader) override { ext.DeleteProgram((unsigned)shader); }

			int max_samples() const override { return most_samples(); }

			render::Mesh create_mesh(const render::Vertex* vertices, int count, const render::Instance* instances, int instance_count,
				const std::uint32_t* indices, int index_count) override
			{
				ext.load();
				if (!ext.shaders)
					return 0;
				std::vector<render::Vertex> corners;				// one by one here
				for (int i = 0; i < index_count; i++)
					corners.push_back(vertices[indices[i]]);
				if (index_count)
					vertices = corners.data(), count = index_count;
				GLint array = 0, buffer = 0;
				glGetIntegerv(VERTEX_ARRAY_BINDING, &array);
				glGetIntegerv(ARRAY_BUFFER_BINDING, &buffer);
				GLMesh* m = new GLMesh;
				m->count = count;
				m->copies = instance_count;
				ext.GenVertexArrays(1, &m->array);
				ext.GenBuffers(1, &m->buffer);
				ext.BindVertexArray(m->array);
				ext.BindBuffer(ARRAY_BUFFER, m->buffer);
				ext.BufferData(ARRAY_BUFFER, (std::ptrdiff_t)(count * sizeof(render::Vertex)), vertices, STATIC_DRAW);
				const int sizes[] = { 3, 3, 2 };
				size_t offset = 0;
				for (unsigned i = 0; i < 3; i++)
				{
					ext.EnableVertexAttribArray(i);
					ext.VertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, sizeof(render::Vertex), (const void*)offset);
					offset += sizes[i] * sizeof(float);
				}
				// location 3 and 4 move once per instance
				ext.GenBuffers(1, &m->instances);
				ext.BindBuffer(ARRAY_BUFFER, m->instances);
				ext.BufferData(ARRAY_BUFFER, (std::ptrdiff_t)(instance_count * sizeof(render::Instance)), instances, STATIC_DRAW);
				for (unsigned i = 3; i < 5; i++)
				{
					ext.EnableVertexAttribArray(i);
					ext.VertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(render::Instance), (const void*)(i == 3 ? 0 : 4 * sizeof(float)));
					ext.VertexAttribDivisor(i, 1);
				}
				ext.BindVertexArray((unsigned)array);
				ext.BindBuffer(ARRAY_BUFFER, (unsigned)buffer);
				return (render::Mesh)m;
			}

			void destroy_mesh(render::Mesh mesh) override
			{
				GLMesh* m = (GLMesh*)mesh;
				ext.DeleteVertexArrays(1, &m->array);
				ext.DeleteBuffers(1, &m->buffer);
				ext.DeleteBuffers(1, &m->instances);
				delete m;
			}

			std::unique_ptr<render::Target> create_target(int width, int height, bool floating) override
			{
				GLTarget::repeat_mask = &repeated_images;
				return std::make_unique<GLTarget>(width, height, floating);
			}

		private:
			const char* _glsl = "#version 130";			// GLSL version of the shaders of the ImGui backend
			const char* _scene_glsl = "#version 330 core";	// the one of the shaders of the scene layer
			std::unique_ptr<SceneDevice> _scene;
			std::unordered_set<GLuint> _mipmapped;
		};
	}

	std::unique_ptr<Backend> make_opengl_backend()
	{
		return std::make_unique<OpenGLBackend>();
	}
}
