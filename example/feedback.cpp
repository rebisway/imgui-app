// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// Values which a shader keeps from a picture to the next, here waves on water: imgui_app_feedback [--script example/feedback.txt]

#include "imgui_app.h"
#include "imgui_app_render.h"
#include <utility>

namespace render = imgui_app::render;

// x: height, y: height one step before. param[0]: a drop (uv, height)
static const char* step_source = R"(
float height(ivec2 at) { return texelFetch(image0, clamp(at, ivec2(0), textureSize(image0, 0) - 1), 0).x; }
vec4 shade(vec2 uv)
{
	ivec2 at = ivec2(uv * vec2(textureSize(image0, 0)));
	vec2 now = texelFetch(image0, at, 0).xy;
	float around = height(at + ivec2(1, 0)) + height(at - ivec2(1, 0)) + height(at + ivec2(0, 1)) + height(at - ivec2(0, 1));
	float next = (around * 0.5 - now.y) * 0.995;
	next += param[0].z * exp(-3000.0 * dot(uv - param[0].xy, uv - param[0].xy));
	return vec4(next, now.x, 0.0, 1.0);
}
)";

static const char* show_source = R"(
vec4 shade(vec2 uv)
{
	vec2 pixel = 1.0 / vec2(textureSize(image0, 0));
	float slope = texture(image0, uv + pixel).x - texture(image0, uv - pixel).x;
	return vec4(vec3(0.05, 0.30, 0.45) + slope * vec3(1.5, 1.8, 2.0), 1.0);
}
)";

class Feedback : public imgui_app::Application
{
public:
	Feedback() : _step(render::create_shader(step_source)), _show(render::create_shader(show_source)) {}

	~Feedback() override
	{
		render::destroy_shader(_step);
		render::destroy_shader(_show);
	}

	void frame() override
	{
		ImGui::SetNextWindowPos(ImVec2(0, 0));
		ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
		ImGui::Begin("water", nullptr, ImGuiWindowFlags_NoDecoration);
		const ImVec2 corner = ImGui::GetCursorScreenPos(), mouse = ImGui::GetMousePos();
		float params[render::shader_params] = { (mouse.x - corner.x) / size, (mouse.y - corner.y) / size, ImGui::IsMouseDown(0) ? 0.3f : 0.0f };
		// the next values are written in one target from those of the other, then they change places
		const ImTextureID before = _now->texture();
		_next->shade(_step, params, &before, 1);
		std::swap(_now, _next);
		const ImTextureID now = _now->texture();
		_picture->shade(_show, params, &now, 1);
		ImGui::Image(_picture->texture(), ImVec2(size, size), _picture->uv0(), _picture->uv1());
		ImGui::End();
	}

private:
	static constexpr int size = 480;
	render::Shader _step, _show;
	std::unique_ptr<render::Target> _now = render::create_target(size, size, true), _next = render::create_target(size, size, true);
	std::unique_ptr<render::Target> _picture = render::create_target(size, size);
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app feedback";
	config.width = 496;
	config.height = 496;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Feedback>(); });
}
