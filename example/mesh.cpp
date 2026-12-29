// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// A mesh, its copies and a camera: imgui_app_mesh [--script example/mesh.txt]

#include "imgui_app.h"
#include "imgui_app_render.h"
#include <cmath>

namespace render = imgui_app::render;

static const char* source = R"(
vec4 shade(vec3 position, vec3 normal, vec2 uv)
{
	float light = 0.35 + 0.65 * max(dot(normalize(normal), normalize(vec3(0.4, 0.8, -0.5))), 0.0);
	float edge = step(0.04, min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)));
	return vec4(param[0].rgb * light * mix(0.6, 1.0, edge), 1.0);
}
)";

// A cube of side 1: six faces of two triangles
static std::vector<render::Vertex> cube()
{
	std::vector<render::Vertex> out;
	for (int axis = 0; axis < 3; axis++)
		for (const float side : { -0.5f, 0.5f })
			for (const int corner : { 0, 1, 2, 0, 2, 3 })
			{
				const float u = corner == 1 || corner == 2 ? 1.0f : 0.0f, v = corner >= 2 ? 1.0f : 0.0f;
				render::Vertex p{};
				p.position[axis] = side;
				p.position[(axis + 1) % 3] = u - 0.5f;
				p.position[(axis + 2) % 3] = v - 0.5f;
				p.normal[axis] = side * 2.0f;
				p.uv[0] = u, p.uv[1] = v;
				out.push_back(p);
			}
	return out;
}

// The matrix of param[4] to param[7], by columns: a camera which turns around the origin and looks at it
static void camera(float angle, float height, float distance, float aspect, float* m)
{
	const float eye[3] = { std::sin(angle) * distance, height, -std::cos(angle) * distance };
	const float length = std::sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
	const float forward[3] = { -eye[0] / length, -eye[1] / length, -eye[2] / length };
	const float across = std::sqrt(forward[0] * forward[0] + forward[2] * forward[2]);
	const float right[3] = { forward[2] / across, 0, -forward[0] / across };
	const float up[3] = { forward[1] * right[2], forward[2] * right[0] - forward[0] * right[2], -forward[1] * right[0] };
	const float zoom = 1.7f, near_plane = 0.1f, far_plane = 100.0f, depth = far_plane / (far_plane - near_plane);
	const auto dot = [&eye](const float* a) { return a[0] * eye[0] + a[1] * eye[1] + a[2] * eye[2]; };
	for (int i = 0; i < 3; i++)
	{
		m[i * 4 + 0] = right[i] * zoom / aspect;
		m[i * 4 + 1] = -up[i] * zoom;							// y = -1 is the top of the picture
		m[i * 4 + 2] = forward[i] * depth;						// z from 0 (near) to 1 (far)
		m[i * 4 + 3] = forward[i];
	}
	m[12] = -dot(right) * zoom / aspect;
	m[13] = dot(up) * zoom;
	m[14] = -dot(forward) * depth - near_plane * depth;
	m[15] = -dot(forward);
}

class Meshes : public imgui_app::Application
{
public:
	Meshes() : _shader(render::create_mesh_shader(source, &_error))
	{
		const std::vector<render::Vertex> vertices = cube();
		_cube = render::create_mesh(vertices.data(), (int)vertices.size());
		// the same mesh, 400 times: a place, a size and a rotation each
		std::vector<render::Instance> copies;
		for (int x = 0; x < 20; x++)
			for (int z = 0; z < 20; z++)
			{
				const float half = (float)(x + z) * 0.1f;
				copies.push_back({ { (float)x - 9.5f, std::sin((float)x * 0.6f) + std::cos((float)z * 0.6f) - 1.5f, (float)z - 9.5f }, 0.7f,
					{ 0, std::sin(half), 0, std::cos(half) } });
			}
		_field = render::create_mesh(vertices.data(), (int)vertices.size(), copies.data(), (int)copies.size());
	}

	~Meshes() override
	{
		render::destroy_mesh(_cube);
		render::destroy_mesh(_field);
		render::destroy_shader(_shader);
	}

	void frame() override
	{
		if (!_shader)
			return ImGui::TextUnformatted(_error.c_str());
		// the param of each draw: its colour, then the camera
		render::MeshDraw draws[] = { { _field, { 0.35f, 0.60f, 0.85f } }, { _cube, { 0.95f, 0.65f, 0.25f } } };
		for (render::MeshDraw& draw : draws)
			camera(_angle, 9.0f, 16.0f, (float)width / height, &draw.params[16]);
		for (int i = 16; i < 28; i++)
			draws[1].params[i] *= 3.0f;							// the cube alone: three times larger
		const float background[4] = { 0.08f, 0.09f, 0.12f, 1.0f };
		_target->draw_meshes(_shader, draws, 2, background);

		ImGui::GetBackgroundDrawList()->AddImage(_target->texture(), ImVec2(0, 0), ImVec2(width, height), _target->uv0(), _target->uv1());
		ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize(ImVec2(260, 0), ImGuiCond_FirstUseEver);
		ImGui::Begin("Camera");
		ImGui::SliderAngle("Angle", &_angle);
		ImGui::End();
	}

private:
	static constexpr int width = 800, height = 500;
	std::string _error;
	render::Shader _shader;
	render::Mesh _cube = 0, _field = 0;
	std::unique_ptr<render::Target> _target = render::create_target(width, height);
	float _angle = 0.6f;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "imgui-app mesh";
	config.width = 800;
	config.height = 500;
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Meshes>(); });
}
