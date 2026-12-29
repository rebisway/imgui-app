// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// A picture made from pixels, then changed by a shader: imgui_app_shader [--script example/shader.txt]

#include "imgui_app.h"
#include "imgui_app_render.h"
#include <cstdint>

namespace render = imgui_app::render;

static const char* source = R"(
vec4 shade(vec2 uv)
{
	float time = param[0].x, strength = param[0].y;
	vec2 wave = strength * vec2(sin(uv.y * 20.0 + time), cos(uv.x * 20.0 + time));
	vec3 color = texture(image0, uv + wave).rgb;
	return vec4(color * (1.2 - length(uv - 0.5)), 1.0);
}
)";

class Shader : public imgui_app::Application
{
public:
	Shader()
	{
		constexpr int size = 256;
		std::vector<uint8_t> pixels(size * size * 4);
		for (int y = 0; y < size; y++)
			for (int x = 0; x < size; x++)
			{
				const bool light = (x / 32 + y / 32) % 2 == 0;
				uint8_t* p = &pixels[(y * size + x) * 4];
				p[0] = (uint8_t)(light ? 250 : x), p[1] = (uint8_t)(light ? 200 : 90), p[2] = (uint8_t)(light ? 90 : 255 - y), p[3] = 255;
			}
		_texture = render::create_texture(size, size, render::Format::RGBA, true, true, pixels.data());
		_target = render::create_target(400, 400);
		_shader = render::create_shader(source, &_error);
	}

	~Shader() override
	{
		render::destroy_shader(_shader);
		render::destroy_texture(_texture);
	}

	void frame() override
	{
		ImGui::SetNextWindowPos(ImVec2(0, 0));
		ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
		ImGui::Begin("shader", nullptr, ImGuiWindowFlags_NoDecoration);
		ImGui::SliderFloat("Strength", &_strength, 0.0f, 0.1f);
		ImGui::Image(_texture, ImVec2(400, 400));
		ImGui::SameLine();
		if (_shader)
		{
			const float params[render::shader_params] = { (float)ImGui::GetTime(), _strength };
			_target->shade(_shader, params, &_texture, 1);
			ImGui::Image(_target->texture(), ImVec2(400, 400), _target->uv0(), _target->uv1());
		}
		else
			ImGui::TextUnformatted(_error.c_str());
		ImGui::End();
	}

private:
	ImTextureID _texture = 0;
	render::Shader _shader = 0;
	std::unique_ptr<render::Target> _target;
	std::string _error;
	float _strength = 0.03f;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app shader";
	config.width = 830;
	config.height = 460;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Shader>(); });
}
