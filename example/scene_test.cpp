// Scene layer test, played by: imgui_app_scene_test --renderer opengl|vulkan --script example/scene_test.txt
// (the two pictures must be identical): a texture (RGBA8, repeat, mipmaps), a map of floats (R32F, texelFetch, partial update with a row length),
// the depth test (with a clear in the middle) and a dynamic buffer which grows. Same picture expected on OpenGL and Vulkan.
#include "imgui_app.h"
#include <cstdio>
#include <vector>

namespace sc = imgui_app::scene;

struct V { float p[3]; float uv[2]; float c[3]; };
struct Params { float offset[4]; int mode; int pad[3]; };

static const char* vertex_source = R"(#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 color;
layout(set = 0, binding = 0, std140) uniform Params { vec4 offset; int mode; };
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_color;
void main() { v_uv = uv; v_color = color; gl_Position = vec4(position.xy + offset.xy, position.z, 1.0); }
)";

static const char* fragment_source = R"(#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_color;
layout(location = 0) out vec4 out_color;
layout(set = 0, binding = 0, std140) uniform Params { vec4 offset; int mode; };
layout(set = 1, binding = 0) uniform sampler2D tex;
layout(set = 1, binding = 1) uniform sampler2D heights;
void main()
{
	if (mode == 1) out_color = texture(tex, v_uv * 2.0);
	else if (mode == 2) out_color = vec4(vec3(texelFetch(heights, ivec2(min(v_uv, vec2(0.999)) * 4.0), 0).r), 1.0);
	else out_color = vec4(v_color, 1.0);
}
)";

class Test : public imgui_app::Application
{
public:
	Test()
	{
		std::string error;
		sc::PipelineDesc desc;
		desc.program = sc::create_program(vertex_source, fragment_source, &error);
		if (!desc.program)
			std::fprintf(stderr, "program: %s\n", error.c_str());
		desc.attributes = { { 0, sc::AttributeType::Vec3, 0 }, { 1, sc::AttributeType::Vec2, 12 }, { 2, sc::AttributeType::Vec3, 20 } };
		desc.stride = sizeof(V);
		_plain = sc::create_pipeline(desc);
		desc.depth_test = true;
		_depth = sc::create_pipeline(desc);

		// a checker of 16x16 pixels, blocks of 4: red and blue
		std::vector<unsigned char> checker(16 * 16 * 4);
		for (int y = 0; y < 16; y++)
			for (int x = 0; x < 16; x++)
			{
				const bool a = ((x / 4) + (y / 4)) % 2 == 0;
				unsigned char* p = &checker[((size_t)y * 16 + x) * 4];
				p[0] = a ? 255 : 0, p[1] = 0, p[2] = a ? 0 : 255, p[3] = 255;
			}
		_tex = sc::create_texture(16, 16, sc::TextureFormat::RGBA8, sc::Filter::Linear, sc::Wrap::Repeat, true, checker.data());
		// a map of 4x4 floats: a ramp
		float ramp[16];
		for (int i = 0; i < 16; i++)
			ramp[i] = i / 15.0f;
		_map = sc::create_texture(4, 4, sc::TextureFormat::R32F, sc::Filter::Nearest, sc::Wrap::Clamp, false, ramp);

		const auto quad = [this](float x0, float y0, float x1, float y1)
		{
			const V a{ { x0, y0, 0 }, { 0, 0 }, { 1, 1, 1 } }, b{ { x1, y0, 0 }, { 1, 0 }, { 1, 1, 1 } };
			const V c{ { x1, y1, 0 }, { 1, 1 }, { 1, 1, 1 } }, d{ { x0, y1, 0 }, { 0, 1 }, { 1, 1, 1 } };
			for (const V& v : { a, b, c, a, c, d }) _geometry.push_back(v);
		};
		const auto triangle = [this](float x, float y, float z, float r, float g, float b)
		{
			_geometry.push_back({ { x, y, z }, { 0, 0 }, { r, g, b } });
			_geometry.push_back({ { x + 0.4f, y, z }, { 0, 0 }, { r, g, b } });
			_geometry.push_back({ { x + 0.2f, y + 0.4f, z }, { 0, 0 }, { r, g, b } });
		};
		quad(-0.9f, 0.3f, -0.5f, 0.9f);							// 0: textured, 6 vertices
		quad(-0.4f, 0.3f, 0.0f, 0.9f);							// 6: the map
		triangle(-0.9f, -0.8f, -0.5f, 0, 1, 0);					// 12: near, green
		triangle(-0.8f, -0.7f, 0.5f, 1, 0, 0);					// 15: far, red, drawn after: must stay behind
		triangle(-0.2f, -0.8f, -0.5f, 0, 1, 0);					// 18: near, green
		triangle(-0.1f, -0.7f, 0.5f, 1, 0, 0);					// 21: far, red, drawn after a depth clear: in front
		_buffer.set(std::span<const V>(_geometry));
		_dynamic = sc::VertexBuffer(sc::Usage::Dynamic);
	}

	~Test() override
	{
		sc::destroy_texture(_tex);
		sc::destroy_texture(_map);
		sc::destroy_pipeline(_plain);
		sc::destroy_pipeline(_depth);
	}

	void frame() override
	{
		_frames++;
		// the dynamic buffer: one triangle, then two (it must grow)
		std::vector<V> v;
		const auto add = [&v](float x, float y, float r, float g, float b)
		{
			v.push_back({ { x, y, 0 }, { 0, 0 }, { r, g, b } });
			v.push_back({ { x + 0.3f, y, 0 }, { 0, 0 }, { r, g, b } });
			v.push_back({ { x + 0.15f, y + 0.3f, 0 }, { 0, 0 }, { r, g, b } });
		};
		add(0.5f, -0.8f, 1, 1, 0);
		if (_frames >= 5)
			add(0.5f, -0.4f, 0, 1, 1);
		_dynamic.set(std::span<const V>(v));
		// the map: the centre becomes white, from a source which is wider than the rectangle
		if (_frames == 20)
		{
			float all[16];
			for (int i = 0; i < 16; i++)
				all[i] = i / 15.0f;
			all[5] = all[6] = all[9] = all[10] = 1.0f;
			sc::update_texture(_map, 1, 1, 2, 2, &all[1 * 4 + 1], 4);
		}
	}

	void scene(sc::Context& context) override
	{
		const auto params = [&context](int mode) { context.uniforms(Params{ { 0, 0, 0, 0 }, mode, {} }); };
		context.bind_pipeline(_plain);
		params(1);
		context.bind_texture(0, _tex);
		sc::draw(context, _buffer, sc::Primitive::Triangles, 0, 6);
		params(2);
		context.bind_texture(1, _map);
		sc::draw(context, _buffer, sc::Primitive::Triangles, 6, 6);

		context.bind_pipeline(_depth);
		params(0);
		sc::draw(context, _buffer, sc::Primitive::Triangles, 12, 3);
		sc::draw(context, _buffer, sc::Primitive::Triangles, 15, 3);
		sc::draw(context, _buffer, sc::Primitive::Triangles, 18, 3);
		context.clear_depth();
		sc::draw(context, _buffer, sc::Primitive::Triangles, 21, 3);

		context.bind_pipeline(_plain);
		sc::draw(context, _dynamic);
	}

private:
	std::vector<V> _geometry;
	sc::VertexBuffer _buffer, _dynamic;
	sc::Pipeline _plain = 0, _depth = 0;
	ImTextureID _tex = 0, _map = 0;
	int _frames = 0;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "scene test";
	config.scene = true;
	config.width = 800;
	config.height = 600;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Test>(); });
}
