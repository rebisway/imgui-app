// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app example: a window with a counter, drivable by a script (imgui_app_example --script example/demo.txt)

#include "imgui_app.h"
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <span>

// The interface: a button and a counter
struct Vertex { float position[2]; float color[3]; };

class Demo : public imgui_app::Application
{
public:
	// A coloured triangle behind the interface, drawn through the scene layer
	Demo()
	{
		namespace sc = imgui_app::scene;
		const char* vertex = R"(#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec3 color;
layout(set = 0, binding = 0, std140) uniform Params { vec4 tint; float angle; };
layout(location = 0) out vec3 v_color;
void main()
{
	float c = cos(angle), s = sin(angle);
	v_color = color;
	gl_Position = vec4(position.x * c - position.y * s, position.x * s + position.y * c, 0.0, 1.0);
}
)";
		const char* fragment = R"(#version 450
layout(location = 0) in vec3 v_color;
layout(location = 0) out vec4 out_color;
layout(set = 0, binding = 0, std140) uniform Params { vec4 tint; float angle; };
void main() { out_color = vec4(v_color, 1.0) * tint; }
)";
		std::string error;
		sc::PipelineDesc desc;
		desc.program = sc::create_program(vertex, fragment, &error);
		if (!desc.program)
			std::fprintf(stderr, "%s\n", error.c_str());
		desc.attributes = { { 0, sc::AttributeType::Vec2, 0 }, { 1, sc::AttributeType::Vec3, 8 } };
		desc.stride = 20;
		_pipeline = sc::create_pipeline(desc);
		static const Vertex vertices[] = { { { -0.5f, -0.5f }, { 1, 0, 0 } }, { { 0.5f, -0.5f }, { 0, 1, 0 } }, { { 0.0f, 0.6f }, { 0, 0, 1 } } };
		_buffer.set(std::span<const Vertex>(vertices));
		// a small square beside the triangle, from four vertices and six indices
		static const Vertex square[] = { { { 0.60f, -0.90f }, { 1, 1, 0 } }, { { 0.90f, -0.90f }, { 0, 1, 1 } }, { { 0.90f, -0.60f }, { 1, 0, 1 } }, { { 0.60f, -0.60f }, { 1, 1, 1 } } };
		static const std::uint16_t order[] = { 0, 1, 2, 0, 2, 3 };
		_square.set(std::span<const Vertex>(square));
		_order.set(std::span<const std::uint16_t>(order));
	}

	~Demo() override
	{
		imgui_app::scene::destroy_pipeline(_pipeline);		// the buffer frees itself
	}

	void scene(imgui_app::scene::Context& context) override
	{
		struct Params { float tint[4]; float angle; float pad[3]; };
		context.bind_pipeline(_pipeline);
		context.uniforms(Params{ { 1, 1, 1, 1 }, _count * 0.3f, {} });
		imgui_app::scene::draw(context, _buffer);
		imgui_app::scene::draw_indexed(context, _square, _order);
		// a line made again at each frame: nothing to keep
		const float x = -0.9f + 0.1f * (float)(_count % 10);
		const Vertex line[] = { { { x, 0.5f }, { 1, 1, 1 } }, { { x + 0.3f, 0.3f }, { 1, 0.5f, 0 } } };
		imgui_app::scene::draw(context, context.stream(std::span<const Vertex>(line)), imgui_app::scene::Primitive::Lines);
	}

	void frame() override
	{
		ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
		ImGui::Begin("imgui-app");
		if (ImGui::Button("Count"))
			_count++;
		ImGui::Text("Clicked %d times", _count);
		ImGui::End();
	}

	// Script command: set N
	bool command(const std::vector<std::string>& args) override
	{
		if (args[0] == "set" && args.size() > 1)
			return _count = std::atoi(args[1].c_str()), true;
		return false;
	}

private:
	int _count = 0;
	imgui_app::scene::Pipeline _pipeline = 0;
	imgui_app::scene::VertexBuffer _buffer, _square;
	imgui_app::scene::IndexBuffer _order;
};

// Standard start: configuration, options of the command line, loop
int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app example";
	config.scene = true;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Demo>(); });
}
