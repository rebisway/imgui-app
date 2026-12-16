// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - scene layer on OpenGL 3: programs (the Vulkan GLSL dialect adapted to GLSL 3.30), pipelines as sets of states, buffers,
// textures and the commands of a frame.

#include "scene_gl.h"
#include "gl.h"
#include <GLFW/glfw3.h>
#include <imgui_impl_opengl3.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

#ifndef APIENTRY
#define APIENTRY
#endif

namespace imgui_app
{
	namespace
	{
		// Constants and functions above OpenGL 1.1 (the headers of Windows stop there)
		constexpr unsigned VERTEX_SHADER = 0x8B31, FRAGMENT_SHADER = 0x8B30, COMPILE_STATUS = 0x8B81, LINK_STATUS = 0x8B82, INFO_LOG_LENGTH = 0x8B84;
		constexpr unsigned ARRAY_BUFFER = 0x8892, ELEMENT_ARRAY_BUFFER = 0x8893, UNIFORM_BUFFER = 0x8A11, STATIC_DRAW = 0x88E4, DYNAMIC_DRAW = 0x88E8;
		constexpr unsigned UNIFORM_BUFFER_OFFSET_ALIGNMENT = 0x8A34, TEXTURE0 = 0x84C0, CLAMP_TO_EDGE = 0x812F;
		constexpr unsigned R32F = 0x822E, RED = 0x1903, RGBA8 = 0x8058, UNPACK_ROW_LENGTH = 0x0CF2, TEXTURE_BINDING_2D = 0x8069;
		constexpr unsigned ACTIVE_TEXTURE = 0x84E0;

		struct Gl
		{
#define SCENE_GL_FUNCTIONS(F) \
			F(unsigned, CreateShader, (unsigned)) \
			F(void, ShaderSource, (unsigned, int, const char* const*, const int*)) \
			F(void, CompileShader, (unsigned)) \
			F(void, GetShaderiv, (unsigned, unsigned, int*)) \
			F(void, GetShaderInfoLog, (unsigned, int, int*, char*)) \
			F(void, DeleteShader, (unsigned)) \
			F(unsigned, CreateProgram, ()) \
			F(void, AttachShader, (unsigned, unsigned)) \
			F(void, DetachShader, (unsigned, unsigned)) \
			F(void, BindAttribLocation, (unsigned, unsigned, const char*)) \
			F(void, LinkProgram, (unsigned)) \
			F(void, GetProgramiv, (unsigned, unsigned, int*)) \
			F(void, GetProgramInfoLog, (unsigned, int, int*, char*)) \
			F(void, DeleteProgram, (unsigned)) \
			F(void, UseProgram, (unsigned)) \
			F(unsigned, GetUniformBlockIndex, (unsigned, const char*)) \
			F(void, UniformBlockBinding, (unsigned, unsigned, unsigned)) \
			F(int, GetUniformLocation, (unsigned, const char*)) \
			F(void, Uniform1i, (int, int)) \
			F(void, GenBuffers, (int, unsigned*)) \
			F(void, BindBuffer, (unsigned, unsigned)) \
			F(void, BufferData, (unsigned, std::ptrdiff_t, const void*, unsigned)) \
			F(void, BufferSubData, (unsigned, std::ptrdiff_t, std::ptrdiff_t, const void*)) \
			F(void, DeleteBuffers, (int, const unsigned*)) \
			F(void, BindBufferRange, (unsigned, unsigned, unsigned, std::ptrdiff_t, std::ptrdiff_t)) \
			F(void, GenVertexArrays, (int, unsigned*)) \
			F(void, BindVertexArray, (unsigned)) \
			F(void, DeleteVertexArrays, (int, const unsigned*)) \
			F(void, EnableVertexAttribArray, (unsigned)) \
			F(void, DisableVertexAttribArray, (unsigned)) \
			F(void, VertexAttribPointer, (unsigned, int, unsigned, unsigned char, int, const void*)) \
			F(void, ActiveTexture, (unsigned)) \
			F(void, GenerateMipmap, (unsigned))

#define SCENE_GL_DECLARE(ret, name, args) ret (APIENTRY* name) args = nullptr;
			SCENE_GL_FUNCTIONS(SCENE_GL_DECLARE)
#undef SCENE_GL_DECLARE

			bool load()
			{
				bool ok = true;
#define SCENE_GL_LOAD(ret, name, args) name = reinterpret_cast<decltype(name)>(glfwGetProcAddress("gl" #name)); ok &= name != nullptr;
				SCENE_GL_FUNCTIONS(SCENE_GL_LOAD)
#undef SCENE_GL_LOAD
				return ok;
			}
		};
		Gl gl_;

		// A shader of the dialect of Vulkan GLSL, turned into GLSL for OpenGL. What changes: the version line, the sets and bindings
		// (OpenGL sets them after the link), the locations (the inputs of the vertex shader are bound before the link, the others are
		// free), gl_VertexIndex.
		struct Adapted
		{
			std::string text;
			std::vector<std::pair<std::string, int>> attributes, blocks, samplers;
		};

		std::string trim(const std::string& s)
		{
			size_t a = 0, b = s.size();
			while (a < b && std::isspace((unsigned char)s[a])) a++;
			while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
			return s.substr(a, b - a);
		}

		// The last identifier of a declaration, without array brackets: the name of a variable
		std::string last_name(std::string decl)
		{
			const size_t bracket = decl.find('[');
			if (bracket != std::string::npos)
				decl.erase(bracket);
			decl = trim(decl);
			size_t a = decl.size();
			while (a > 0 && (std::isalnum((unsigned char)decl[a - 1]) || decl[a - 1] == '_')) a--;
			return decl.substr(a);
		}

		// The identifier after a word in a declaration
		std::string name_after(const std::string& decl, const std::string& word)
		{
			const size_t at = decl.find(word);
			if (at == std::string::npos)
				return std::string();
			size_t a = at + word.size();
			while (a < decl.size() && std::isspace((unsigned char)decl[a])) a++;
			size_t b = a;
			while (b < decl.size() && (std::isalnum((unsigned char)decl[b]) || decl[b] == '_')) b++;
			return decl.substr(a, b - a);
		}

		Adapted adapt(std::string source, bool vertex, const char* version)
		{
			Adapted result;
			// the version line is replaced
			const size_t v = source.find("#version");
			if (v != std::string::npos)
			{
				const size_t e = source.find('\n', v);
				source.erase(v, e == std::string::npos ? std::string::npos : e - v);
			}
			result.text = std::string(version) + "\n#define gl_VertexIndex gl_VertexID";

			size_t i = 0;
			while (true)
			{
				size_t l = source.find("layout", i);
				while (l != std::string::npos && l > 0 && (std::isalnum((unsigned char)source[l - 1]) || source[l - 1] == '_'))
					l = source.find("layout", l + 6);
				if (l == std::string::npos)
				{
					result.text.append(source, i, std::string::npos);
					break;
				}
				size_t p = l + 6;
				while (p < source.size() && std::isspace((unsigned char)source[p])) p++;
				if (p >= source.size() || source[p] != '(')
				{
					result.text.append(source, i, p - i);
					i = p;
					continue;
				}
				const size_t close = source.find(')', p);
				if (close == std::string::npos)
				{
					result.text.append(source, i, std::string::npos);
					break;
				}
				const std::string qualifiers = source.substr(p + 1, close - p - 1);
				const size_t end = source.find_first_of("{;", close);
				const std::string decl = end == std::string::npos ? std::string() : source.substr(close + 1, end - close - 1);
				const bool block = end != std::string::npos && source[end] == '{';

				std::vector<std::string> kept;
				int binding = -1, location = -1;
				size_t from = 0;
				while (from <= qualifiers.size())
				{
					size_t comma = qualifiers.find(',', from);
					if (comma == std::string::npos)
						comma = qualifiers.size();
					const std::string q = trim(qualifiers.substr(from, comma - from));
					from = comma + 1;
					if (q.empty())
						continue;
					const size_t eq = q.find('=');
					const std::string key = trim(q.substr(0, eq));
					const int value = eq == std::string::npos ? 0 : std::atoi(q.c_str() + eq + 1);
					if (key == "set")
						continue;
					if (key == "binding") binding = value;
					else if (key == "location") location = value;
					else kept.push_back(q);
				}
				const std::string word = trim(decl);
				const bool is_uniform = word.rfind("uniform", 0) == 0 || word.find(" uniform ") != std::string::npos;
				if (binding >= 0 && is_uniform)
				{
					if (block)
						result.blocks.emplace_back(name_after(decl, "uniform"), binding);
					else
						result.samplers.emplace_back(last_name(decl), binding);
				}
				if (location >= 0 && vertex && !block && (word.rfind("in ", 0) == 0 || word.find(" in ") != std::string::npos))
					result.attributes.emplace_back(last_name(decl), location);

				result.text.append(source, i, l - i);
				if (!kept.empty())
				{
					result.text += "layout(";
					for (size_t k = 0; k < kept.size(); k++)
						result.text += (k ? ", " : "") + kept[k];
					result.text += ")";
				}
				i = close + 1;
			}
			return result;
		}

		unsigned compile(unsigned type, const Adapted& adapted, std::string* error)
		{
			const unsigned shader = gl_.CreateShader(type);
			const char* text = adapted.text.c_str();
			gl_.ShaderSource(shader, 1, &text, nullptr);
			gl_.CompileShader(shader);
			int ok = 0;
			gl_.GetShaderiv(shader, COMPILE_STATUS, &ok);
			if (!ok)
			{
				int length = 0;
				gl_.GetShaderiv(shader, INFO_LOG_LENGTH, &length);
				std::string log((size_t)std::max(length, 1), '\0');
				gl_.GetShaderInfoLog(shader, length, nullptr, log.data());
				if (error)
					*error += std::string(type == VERTEX_SHADER ? "vertex shader: " : "fragment shader: ") + log.c_str() + "\n";
				gl_.DeleteShader(shader);
				return 0;
			}
			return shader;
		}

		unsigned primitive_of(scene::Primitive p)
		{
			switch (p)
			{
			case scene::Primitive::Points: return GL_POINTS;
			case scene::Primitive::Lines: return GL_LINES;
			case scene::Primitive::LineStrip: return GL_LINE_STRIP;
			case scene::Primitive::TriangleStrip: return GL_TRIANGLE_STRIP;
			default: return GL_TRIANGLES;
			}
		}

		int components_of(scene::AttributeType t)
		{
			switch (t)
			{
			case scene::AttributeType::Float: return 1;
			case scene::AttributeType::Vec2: return 2;
			case scene::AttributeType::Vec3: return 3;
			default: return 4;
			}
		}

		struct TextureInfo
		{
			scene::TextureFormat format = scene::TextureFormat::RGBA8;
			bool mipmaps = false;
		};

		class GLScene : public SceneDevice, public scene::Context
		{
		public:
			explicit GLScene(const char* version) : _version(version) {}

			bool init()
			{
				if (_ready)
					return true;
				if (!gl_.load())
					return false;
				gl_.GenVertexArrays(1, &_vao);
				gl_.GenBuffers(1, &_ubo);
				int alignment = 256;
				glGetIntegerv(UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
				_alignment = std::max(alignment, 16);
				gl_.BindBuffer(UNIFORM_BUFFER, _ubo);
				gl_.BufferData(UNIFORM_BUFFER, UNIFORM_RING, nullptr, DYNAMIC_DRAW);
				gl_.BindBuffer(UNIFORM_BUFFER, 0);
				_ready = true;
				return true;
			}

			// ---- SceneDevice ----
			scene::Program create_program(const std::string& vertex, const std::string& fragment, std::string* error) override
			{
				if (!init())
				{
					if (error) *error = "OpenGL 3 functions are missing";
					return 0;
				}
				const Adapted vs = adapt(vertex, true, _version), fs = adapt(fragment, false, _version);
				const unsigned v = compile(VERTEX_SHADER, vs, error), f = compile(FRAGMENT_SHADER, fs, error);
				if (!v || !f)
				{
					if (v) gl_.DeleteShader(v);
					if (f) gl_.DeleteShader(f);
					return 0;
				}
				const unsigned program = gl_.CreateProgram();
				gl_.AttachShader(program, v);
				gl_.AttachShader(program, f);
				for (const auto& a : vs.attributes)
					gl_.BindAttribLocation(program, (unsigned)a.second, a.first.c_str());
				gl_.LinkProgram(program);
				gl_.DetachShader(program, v);
				gl_.DetachShader(program, f);
				gl_.DeleteShader(v);
				gl_.DeleteShader(f);
				int ok = 0;
				gl_.GetProgramiv(program, LINK_STATUS, &ok);
				if (!ok)
				{
					int length = 0;
					gl_.GetProgramiv(program, INFO_LOG_LENGTH, &length);
					std::string log((size_t)std::max(length, 1), '\0');
					gl_.GetProgramInfoLog(program, length, nullptr, log.data());
					if (error)
						*error += std::string("link: ") + log.c_str() + "\n";
					gl_.DeleteProgram(program);
					return 0;
				}
				// the bindings, which the dialect gives in the source
				for (const Adapted* stage : { &vs, &fs })
					for (const auto& b : stage->blocks)
					{
						const unsigned index = gl_.GetUniformBlockIndex(program, b.first.c_str());
						if (index != 0xFFFFFFFFu)
							gl_.UniformBlockBinding(program, index, (unsigned)b.second);
					}
				gl_.UseProgram(program);
				for (const Adapted* stage : { &vs, &fs })
					for (const auto& s : stage->samplers)
					{
						const int location = gl_.GetUniformLocation(program, s.first.c_str());
						if (location >= 0)
							gl_.Uniform1i(location, s.second);
					}
				gl_.UseProgram(0);
				return (scene::Program)program;
			}

			void destroy_program(scene::Program program) override
			{
				if (program)
					gl_.DeleteProgram((unsigned)program);
			}

			scene::Pipeline create_pipeline(const scene::PipelineDesc& desc) override
			{
				_pipelines[++_last_pipeline] = desc;
				return _last_pipeline;
			}

			void destroy_pipeline(scene::Pipeline pipeline) override { _pipelines.erase(pipeline); }

			scene::Buffer create_buffer(std::size_t bytes, const void* data, bool dynamic) override
			{
				if (!init())
					return 0;
				unsigned id = 0;
				gl_.GenBuffers(1, &id);
				gl_.BindBuffer(ARRAY_BUFFER, id);
				gl_.BufferData(ARRAY_BUFFER, (std::ptrdiff_t)bytes, data, dynamic ? DYNAMIC_DRAW : STATIC_DRAW);
				gl_.BindBuffer(ARRAY_BUFFER, 0);
				return id;
			}

			void update_buffer(scene::Buffer buffer, std::size_t offset, std::size_t bytes, const void* data) override
			{
				if (!buffer || !data || !bytes)
					return;
				gl_.BindBuffer(ARRAY_BUFFER, (unsigned)buffer);
				gl_.BufferSubData(ARRAY_BUFFER, (std::ptrdiff_t)offset, (std::ptrdiff_t)bytes, data);
				gl_.BindBuffer(ARRAY_BUFFER, 0);
			}

			void destroy_buffer(scene::Buffer buffer) override
			{
				const unsigned id = (unsigned)buffer;
				if (id)
					gl_.DeleteBuffers(1, &id);
			}

			ImTextureID create_texture(int width, int height, scene::TextureFormat format, scene::Filter filter, scene::Wrap wrap, bool mipmaps, const void* data) override
			{
				if (width <= 0 || height <= 0 || !init())
					return 0;
				const bool floats = format == scene::TextureFormat::R32F;
				mipmaps = mipmaps && !floats && filter == scene::Filter::Linear;
				GLint previous = 0;
				glGetIntegerv(TEXTURE_BINDING_2D, &previous);
				GLuint id = 0;
				glGenTextures(1, &id);
				glBindTexture(GL_TEXTURE_2D, id);
				const GLint min = filter == scene::Filter::Nearest ? GL_NEAREST : mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
				const GLint mag = filter == scene::Filter::Nearest ? GL_NEAREST : GL_LINEAR;
				const GLint edge = wrap == scene::Wrap::Repeat ? GL_REPEAT : CLAMP_TO_EDGE;
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, edge);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, edge);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				glPixelStorei(UNPACK_ROW_LENGTH, 0);
				if (floats)
				{
					// without data the texture is filled with zero
					std::vector<float> zero;
					if (!data)
						zero.assign((size_t)width * height, 0.0f);
					glTexImage2D(GL_TEXTURE_2D, 0, R32F, width, height, 0, RED, GL_FLOAT, data ? data : zero.data());
				}
				else
				{
					glTexImage2D(GL_TEXTURE_2D, 0, RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
					if (mipmaps && data)
						gl_.GenerateMipmap(GL_TEXTURE_2D);
				}
				glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
				_textures[id] = { format, mipmaps };
				return (ImTextureID)(std::uintptr_t)id;
			}

			void update_texture(ImTextureID texture, int x, int y, int width, int height, const void* data, int row_length) override
			{
				const auto it = _textures.find((GLuint)(std::uintptr_t)texture);
				if (it == _textures.end() || !data || width <= 0 || height <= 0)
					return;
				GLint previous = 0;
				glGetIntegerv(TEXTURE_BINDING_2D, &previous);
				glBindTexture(GL_TEXTURE_2D, it->first);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				glPixelStorei(UNPACK_ROW_LENGTH, row_length > width ? row_length : 0);
				if (it->second.format == scene::TextureFormat::R32F)
					glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, RED, GL_FLOAT, data);
				else
				{
					glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, data);
					if (it->second.mipmaps)
						gl_.GenerateMipmap(GL_TEXTURE_2D);
				}
				glPixelStorei(UNPACK_ROW_LENGTH, 0);
				glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
			}

			void destroy_texture(ImTextureID texture) override
			{
				const GLuint id = (GLuint)(std::uintptr_t)texture;
				if (_textures.erase(id))
					glDeleteTextures(1, &id);
			}

			scene::Context* begin(GLFWwindow* window, const float clear[4]) override
			{
				if (!init())
					return nullptr;
				_window = window;
				glfwGetFramebufferSize(window, &_width, &_height);
				gl_.BindVertexArray(_vao);
				_ring = 0;
				_stream_cursor = 0;
				if (_stream)
				{
					// a new storage each frame: the frame before may still be read by the card
					gl_.BindBuffer(ARRAY_BUFFER, _stream);
					gl_.BufferData(ARRAY_BUFFER, (std::ptrdiff_t)_stream_size, nullptr, DYNAMIC_DRAW);
					gl_.BindBuffer(ARRAY_BUFFER, 0);
				}
				_enabled.clear();
				glViewport(0, 0, _width, _height);
				glClearColor(clear[0], clear[1], clear[2], clear[3]);
				glDepthMask(GL_TRUE);
				glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
				glDisable(GL_DEPTH_TEST);
				glDisable(GL_BLEND);
				glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
				_pipeline = nullptr;
				return this;
			}

			void draw_ui(GLFWwindow* window, ImDrawData* data) override
			{
				for (unsigned location : _enabled)
					gl_.DisableVertexAttribArray(location);
				_enabled.clear();
				gl_.UseProgram(0);
				gl_.BindVertexArray(0);
				glDepthMask(GL_TRUE);
				int w, h;
				glfwGetFramebufferSize(window, &w, &h);
				glViewport(0, 0, w, h);
				ImGui_ImplOpenGL3_RenderDrawData(data);
			}

			// ---- Context ----
			int width() const override { return _width; }
			int height() const override { return _height; }
			void viewport(int x, int y, int w, int h) override { glViewport(x, y, w, h); }

			void clear_color(float r, float g, float b, float a) override
			{
				glClearColor(r, g, b, a);
				glClear(GL_COLOR_BUFFER_BIT);
			}

			void clear_depth() override
			{
				glDepthMask(GL_TRUE);
				glClear(GL_DEPTH_BUFFER_BIT);
			}

			void bind_pipeline(scene::Pipeline pipeline) override
			{
				const auto it = _pipelines.find(pipeline);
				_pipeline = it == _pipelines.end() ? nullptr : &it->second;
				if (!_pipeline)
					return;
				gl_.UseProgram((unsigned)_pipeline->program);
				if (_pipeline->blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
				if (_pipeline->depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
				glDepthMask(_pipeline->depth_write ? GL_TRUE : GL_FALSE);
			}

			void set_uniforms(const void* data, std::size_t bytes) override
			{
				if (!data || !bytes || bytes > 4096)
					return;
				const std::size_t size = (bytes + 15) & ~(std::size_t)15;
				if (_ring + size > UNIFORM_RING)
				{
					// the ring is full: the frame has more blocks than it holds, begin again (a draw not done yet may read a block which is
					// overwritten only if one frame writes more than the ring twice)
					_ring = 0;
				}
				gl_.BindBuffer(UNIFORM_BUFFER, _ubo);
				gl_.BufferSubData(UNIFORM_BUFFER, (std::ptrdiff_t)_ring, (std::ptrdiff_t)bytes, data);
				gl_.BindBufferRange(UNIFORM_BUFFER, 0, _ubo, (std::ptrdiff_t)_ring, (std::ptrdiff_t)size);
				_ring += (size + (std::size_t)_alignment - 1) & ~((std::size_t)_alignment - 1);
			}

			void bind_texture(int binding, ImTextureID texture) override
			{
				gl_.ActiveTexture(TEXTURE0 + (unsigned)binding);
				glBindTexture(GL_TEXTURE_2D, (GLuint)(std::uintptr_t)texture);
			}

			void submit(const scene::DrawCall& call) override
			{
				if (!_pipeline || !call.vertices || call.count <= 0)
					return;
				const scene::DrawOptions& state = call.options;
				const scene::Primitive primitive = call.primitive ? *call.primitive : _pipeline->primitive;
				if (state.blend) { if (*state.blend) glEnable(GL_BLEND); else glDisable(GL_BLEND); }
				if (state.depth_test) { if (*state.depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
				if (state.depth_write) glDepthMask(*state.depth_write ? GL_TRUE : GL_FALSE);
				gl_.BindBuffer(ARRAY_BUFFER, (unsigned)call.vertices);
				std::set<unsigned> used;
				for (const scene::Attribute& a : _pipeline->attributes)
				{
					gl_.EnableVertexAttribArray(a.location);
					gl_.VertexAttribPointer(a.location, components_of(a.type), GL_FLOAT, 0, (int)_pipeline->stride, (const void*)(std::uintptr_t)(call.vertex_offset + a.offset));
					used.insert(a.location);
				}
				for (unsigned location : _enabled)
					if (!used.count(location))
						gl_.DisableVertexAttribArray(location);
				_enabled.swap(used);
				if (call.indices)
				{
					// the binding of the indices belongs to the vertex array, which is the same for all draws
					gl_.BindBuffer(ELEMENT_ARRAY_BUFFER, (unsigned)call.indices);
					const bool wide = call.index_type == scene::IndexType::U32;
					const std::size_t size = wide ? 4 : 2;
					glDrawElements(primitive_of(primitive), call.count, wide ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT,
						(const void*)(std::uintptr_t)(call.index_offset + (std::size_t)call.first * size));
				}
				else
					glDrawArrays(primitive_of(primitive), call.first, call.count);
				// the states go back to those of the pipeline
				if (state.blend) { if (_pipeline->blend) glEnable(GL_BLEND); else glDisable(GL_BLEND); }
				if (state.depth_test) { if (_pipeline->depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
				if (state.depth_write) glDepthMask(_pipeline->depth_write ? GL_TRUE : GL_FALSE);
			}

			scene::StreamRange stream(const void* data, std::size_t bytes) override
			{
				if (!data || !bytes || !init())
					return scene::StreamRange();
				const std::size_t size = (bytes + 15) & ~(std::size_t)15;
				if (!_stream || _stream_cursor + size > _stream_size)
				{
					// the buffer is full or too small: the old storage is given up (the draws already sent keep it) and a new one is made,
					// larger when one range is bigger than the buffer
					if (size > _stream_size)
						_stream_size = std::max(size, _stream_size * 2);
					if (!_stream)
						gl_.GenBuffers(1, &_stream);
					gl_.BindBuffer(ARRAY_BUFFER, _stream);
					gl_.BufferData(ARRAY_BUFFER, (std::ptrdiff_t)_stream_size, nullptr, DYNAMIC_DRAW);
					_stream_cursor = 0;
				}
				else
					gl_.BindBuffer(ARRAY_BUFFER, _stream);
				gl_.BufferSubData(ARRAY_BUFFER, (std::ptrdiff_t)_stream_cursor, (std::ptrdiff_t)bytes, data);
				gl_.BindBuffer(ARRAY_BUFFER, 0);
				scene::StreamRange range;
				range.buffer = _stream;
				range.offset = _stream_cursor;
				range.bytes = bytes;
				_stream_cursor += size;
				return range;
			}

			void draw_vertices(int count) override
			{
				if (!_pipeline || count <= 0)
					return;
				for (unsigned location : _enabled)
					gl_.DisableVertexAttribArray(location);
				_enabled.clear();
				glDrawArrays(primitive_of(_pipeline->primitive), 0, count);
			}

		private:
			static constexpr std::size_t UNIFORM_RING = 256 * 1024;
			const char* _version;
			bool _ready = false;
			unsigned _vao = 0, _ubo = 0;
			int _alignment = 256;
			std::size_t _ring = 0;
			unsigned _stream = 0;							// the buffer of the vertices written for one frame
			std::size_t _stream_size = 1 << 20, _stream_cursor = 0;
			std::map<scene::Pipeline, scene::PipelineDesc> _pipelines;
			scene::Pipeline _last_pipeline = 0;
			const scene::PipelineDesc* _pipeline = nullptr;
			std::unordered_map<GLuint, TextureInfo> _textures;
			std::set<unsigned> _enabled;
			GLFWwindow* _window = nullptr;
			int _width = 0, _height = 0;
		};
	}

	std::unique_ptr<SceneDevice> make_gl_scene(const char* glsl_version)
	{
		return std::make_unique<GLScene>(glsl_version);
	}
}
