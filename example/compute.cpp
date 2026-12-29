// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// 100,000 particles moved by a compute shader and drawn where they are: imgui_app_compute [--script example/compute.txt]

#include "imgui_app.h"
#include "imgui_app_render.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace render = imgui_app::render;

// buffer0: one Instance (two vec4) per particle: place and size, then rotation. buffer1: velocities
static const char* move_source = R"(
void compute(uint i)
{
	float dt = param[0].x;
	vec2 at = buffer0[2 * i].xy, velocity = buffer1[i].xy;
	float away = length(at) + 0.05;
	velocity -= dt * at / (away * away * away);				// drawn to the centre
	buffer0[2 * i].xy = at + dt * velocity;
	buffer1[i].xy = velocity;
}
)";

static const char* draw_source = R"(
vec4 shade(vec3 position, vec3 normal, vec2 uv) { return vec4(mix(vec3(1.0, 0.75, 0.3), vec3(0.3, 0.5, 1.0), min(length(position.xy), 1.0)), 1.0); }
)";

class Particles : public imgui_app::Application
{
public:
	Particles()
	{
		if (!render::has_compute())
			return;
		std::vector<float> places, velocities;
		const auto random = [] { return (float)std::rand() / (float)RAND_MAX; };
		for (int i = 0; i < count; i++)
		{
			const float angle = random() * 6.2832f, away = 0.2f + 0.7f * random(), speed = 1.0f / std::sqrt(away);
			const float x = std::cos(angle) * away, y = std::sin(angle) * away;
			places.insert(places.end(), { x, y, 0.5f, 0.004f, 0, 0, 0, 1 });
			velocities.insert(velocities.end(), { -y / away * speed, x / away * speed, 0, 0 });
		}
		_places = render::create_storage(places.size(), places.data());
		_velocities = render::create_storage(velocities.size(), velocities.data());
		const render::Vertex triangle[3] = { { { -0.5f, -0.4f, 0 }, { 0, 0, -1 } }, { { 0.5f, -0.4f, 0 }, { 0, 0, -1 } }, { { 0, 0.5f, 0 }, { 0, 0, -1 } } };
		_mesh = render::create_mesh(triangle, 3);
		_move = render::create_compute_shader(move_source, &_error);
		_draw = render::create_mesh_shader(draw_source, &_error);
	}

	~Particles() override
	{
		render::destroy_compute_shader(_move);
		render::destroy_shader(_draw);
		render::destroy_mesh(_mesh);
		render::destroy_storage(_places);
		render::destroy_storage(_velocities);
	}

	void frame() override
	{
		if (!_move || !_draw)
			return ImGui::TextUnformatted(_error.empty() ? "Compute shaders need Vulkan." : _error.c_str());
		const float params[render::shader_params] = { std::min(ImGui::GetIO().DeltaTime, 0.02f) };
		const render::Storage buffers[] = { _places, _velocities };
		render::compute(_move, params, buffers, 2, count);

		render::MeshDraw draw{ _mesh };
		draw.places = _places;									// the copies stay on the graphics card
		draw.instance_count = count;
		for (const int i : { 16, 21, 26, 31 })
			draw.params[i] = 1.0f;								// no camera: the identity matrix
		const float background[4] = { 0.02f, 0.02f, 0.05f, 1.0f };
		_target->draw_meshes(_draw, &draw, 1, background);
		ImGui::GetBackgroundDrawList()->AddImage(_target->texture(), ImVec2(0, 0), ImVec2(size, size), _target->uv0(), _target->uv1());
	}

private:
	static constexpr int count = 100000, size = 600;
	std::string _error;
	render::Storage _places = 0, _velocities = 0;
	render::Mesh _mesh = 0;
	render::ComputeShader _move = 0;
	render::Shader _draw = 0;
	std::unique_ptr<render::Target> _target = render::create_target(size, size);
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app compute";
	config.width = 600;
	config.height = 600;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Particles>(); });
}
