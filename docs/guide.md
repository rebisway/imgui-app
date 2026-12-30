# Guide

From the first window to computing on the graphics card, one example at a time. Each full example is in `example/`; the signatures are in the [reference](api.md).

*Français : [guide.fr.md](guide.fr.md).*

1. [A first window](#a-first-window)
2. [Theme, fonts and files](#theme-fonts-and-files)
3. [A picture and a shader](#a-picture-and-a-shader)
4. [Keeping values from one frame to the next](#keeping-values-from-one-frame-to-the-next)
5. [Meshes and their copies](#meshes-and-their-copies)
6. [Computing on the graphics card](#computing-on-the-graphics-card)
7. [A scene behind the interface](#a-scene-behind-the-interface)
8. [A second window](#a-second-window)
9. [Working in the background](#working-in-the-background)
10. [Testing the interface from a script](#testing-the-interface-from-a-script)

To build all the examples:

```sh
cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON
cmake --build build --config Release
```

## A first window

An application is an object derived from `Application`. `frame()` builds the interface at each frame, with the usual functions of Dear ImGui.

```cpp
#include "imgui_app.h"

class Hello : public imgui_app::Application
{
public:
	void frame() override
	{
		ImGui::Begin("Hello");
		if (ImGui::Button("Count"))
			_count++;
		ImGui::Text("Clicked %d times", _count);
		ImGui::End();
	}

private:
	int _count = 0;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "Hello";
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Hello>(); });
}
```

`run()` creates the window, then the application, and returns when it is closed. The application is destroyed before the graphics context, so its destructor can free its textures.

Vulkan is chosen when it is there, else OpenGL. `--renderer opengl` or `config.renderer` asks for one of them.

**F12** shows or hides the frame rate and the graphics card at the top right of the window.

## Theme, fonts and files

![A list of files with a title in a large font](images/interface.png)

The fonts are declared in the configuration, each with a name:

```cpp
config.fonts = { { "text", "Roboto-Medium.ttf", 18.0f }, { "title", "Roboto-Medium.ttf", 34.0f } };
```

The first one is the default. The others are found by name, then used with `PushFont`:

```cpp
explicit Interface(imgui_app::Window& window) : _title(window.font("title")) {}		// null when the file is missing
```

The theme can change at any time:

```cpp
imgui_app::Theme theme;											// or Theme::light_theme()
theme.accent = ImVec4(0.45f, 0.25f, 0.55f, 1.0f);
theme.rounding = 8.0f;
imgui_app::apply_theme(theme);
```

`imgui_app_platform.h` opens the dialogs of the system and reads text files. Files dropped on the window come to `on_drop`:

```cpp
if (ImGui::Button("Open..."))
	if (const std::string path = imgui_app::platform::open_file_dialog("Text\0*.txt;*.md\0All files\0*.*\0"); !path.empty())
		_files.push_back(path);
```

```cpp
void on_drop(const std::vector<std::string>& paths) override { _files.insert(_files.end(), paths.begin(), paths.end()); }
```

Full example: [`interface.cpp`](../example/interface.cpp).

## A picture and a shader

![A checker, and the same checker bent by a shader](images/shader.png)

A texture comes from pixels of 4 bytes, rows from the top. A *target* is a picture drawn off screen. A shader is a GLSL function `shade`, called for each pixel of the target:

```glsl
vec4 shade(vec2 uv)
{
	float time = param[0].x, strength = param[0].y;
	vec2 wave = strength * vec2(sin(uv.y * 20.0 + time), cos(uv.x * 20.0 + time));
	vec3 color = texture(image0, uv + wave).rgb;
	return vec4(color * (1.2 - length(uv - 0.5)), 1.0);
}
```

```cpp
_texture = render::create_texture(size, size, render::Format::RGBA, true, true, pixels.data());
_target = render::create_target(400, 400);
_shader = render::create_shader(source, &_error);
```

At each frame the shader fills the target, then the interface shows the target as an image:

```cpp
const float params[render::shader_params] = { (float)ImGui::GetTime(), _strength };
_target->shade(_shader, params, &_texture, 1);
ImGui::Image(_target->texture(), ImVec2(400, 400), _target->uv0(), _target->uv1());
```

| In the shader | Value |
|---|---|
| `uv` | position, from (0, 0) at the top left to (1, 1) at the bottom right |
| `param[0]` to `param[7]` | eight `vec4`, so 32 numbers given at each draw |
| `image0` to `image3` | the textures given at each draw |

- `create_shader` returns 0 when the source does not compile; `error` then names the lines.
- `uv0()` and `uv1()` show the picture upright on both APIs.
- `target->read(pixels)` reads the picture back, to save it for example.
- `set_shader_cache(folder)` keeps the compiled shaders, and makes the next start faster with Vulkan.

Full example: [`shader.cpp`](../example/shader.cpp).

## Keeping values from one frame to the next

![Two drops and their waves](images/feedback.png)

A *floating* target keeps four numbers per pixel in place of a colour. With two of them, a shader writes the next state in one while it reads the present state in the other, then they change places: waves, heat, automata.

```cpp
_now = render::create_target(size, size, true);
_next = render::create_target(size, size, true);
```

```cpp
const ImTextureID before = _now->texture();
_next->shade(_step, params, &before, 1);
std::swap(_now, _next);
const ImTextureID now = _now->texture();
_picture->shade(_show, params, &now, 1);
```

- In the shader, `texelFetch(image0, ivec2(x, y), 0)` reads one exact pixel, without its neighbours.
- `read_floats` reads the values back.
- A second shader, `_show`, turns these values into colours.

Full example: [`feedback.cpp`](../example/feedback.cpp).

## Meshes and their copies

![Four hundred cubes in waves and a large orange cube](images/mesh.png)

A mesh is a list of triangles: three vertices each, with a position, a normal and a `uv`. Its shader receives these three values:

```glsl
vec4 shade(vec3 position, vec3 normal, vec2 uv)
{
	float light = 0.35 + 0.65 * max(dot(normalize(normal), normalize(vec3(0.4, 0.8, -0.5))), 0.0);
	float edge = step(0.04, min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)));
	return vec4(param[0].rgb * light * mix(0.6, 1.0, edge), 1.0);
}
```

The same mesh is drawn as many copies, each with its place, its size and its rotation (a quaternion):

```cpp
std::vector<render::Instance> copies;
for (int x = 0; x < 20; x++)
	for (int z = 0; z < 20; z++)
	{
		const float half = (float)(x + z) * 0.1f;
		copies.push_back({ { (float)x - 9.5f, std::sin((float)x * 0.6f) + std::cos((float)z * 0.6f) - 1.5f, (float)z - 9.5f }, 0.7f,
			{ 0, std::sin(half), 0, std::cos(half) } });
	}
_field = render::create_mesh(vertices.data(), (int)vertices.size(), copies.data(), (int)copies.size());
```

`draw_meshes` draws several meshes in a target; what is nearer hides the rest.

```cpp
render::MeshDraw draws[] = { { _field, { 0.35f, 0.60f, 0.85f } }, { _cube, { 0.95f, 0.65f, 0.25f } } };
for (render::MeshDraw& draw : draws)
	camera(_angle, 9.0f, 16.0f, (float)width / height, &draw.params[16]);
for (int i = 16; i < 28; i++)
	draws[1].params[i] *= 3.0f;							// the cube alone: three times larger
const float background[4] = { 0.08f, 0.09f, 0.12f, 1.0f };
_target->draw_meshes(_shader, draws, 2, background);
```

- `param[0]` to `param[3]` are free. `param[4]` to `param[7]` carry the matrix of the camera, column by column; `camera()` of the example computes it and can be taken as it is.
- In this matrix, y = -1 is the top of the picture and z goes from 0 (near) to 1 (far).
- Copies which move go in a buffer of their own, with Vulkan: `create_instances(n)`, then `update_instances` and the fields `instances` and `instance_count` of `MeshDraw`.

Full example: [`mesh.cpp`](../example/mesh.cpp).

## Computing on the graphics card

![A hundred thousand particles in orbit](images/compute.png)

With Vulkan, a compute shader reads and writes buffers of numbers kept on the card. It defines `compute(uint i)`, called for each `i`:

```glsl
void compute(uint i)
{
	float dt = param[0].x;
	vec2 at = buffer0[2 * i].xy, velocity = buffer1[i].xy;
	float away = length(at) + 0.05;
	velocity -= dt * at / (away * away * away);				// drawn to the centre
	buffer0[2 * i].xy = at + dt * velocity;
	buffer1[i].xy = velocity;
}
```

A buffer which holds one `Instance` per copy can place the copies of a mesh directly: the particles never go back through the processor.

```cpp
const float params[render::shader_params] = { std::min(ImGui::GetIO().DeltaTime, 0.02f) };
const render::Storage buffers[] = { _places, _velocities };
render::compute(_move, params, buffers, 2, count);

render::MeshDraw draw{ _mesh };
draw.places = _places;									// the copies stay on the graphics card
draw.instance_count = count;
for (const int i : { 16, 21, 26, 31 })
	draw.params[i] = 1.0f;								// no camera: the identity matrix
```

| Step | Function |
|---|---|
| know whether it is possible | `has_compute()` |
| make a buffer | `create_storage(floats, values)`, a multiple of 4 numbers |
| run | `compute(shader, params, buffers, how_many, n)`, which does not wait |
| read back | `request_storage(buffer)`, then `read_storage(buffer, values)` at the next frames, which returns true when the values have arrived |

`param[0].y` always holds `n`; the other numbers are free.

Full example: [`compute.cpp`](../example/compute.cpp).

## A scene behind the interface

![A triangle, a square and a line behind a window](images/scene.png)

To choose its own vertices, buffers and full shaders, an application sets `config.scene` and draws in `scene()`. The same GLSL source serves Vulkan and OpenGL.

```cpp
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
```

```cpp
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
```

- What serves at each frame is prepared once: program, pipeline, buffers.
- `context.stream` suits what is made again at each frame: nothing to keep or free.
- The structure of the `uniforms` follows the `std140` rules: a size multiple of 16 bytes.

Full example: [`main.cpp`](../example/main.cpp); textures and depth: [`scene_test.cpp`](../example/scene_test.cpp).

## A second window

A screen for the speaker, or a view on another monitor. It shares the fonts and the textures of the first one.

```cpp
void frame() override
{
	if (ImGui::Button("Notes"))
		_second.open(_window, "Notes");						// a number after the title: that monitor, maximized
	if (_second.close_requested())
		_second.close();
	if (_second.is_open())
		_second.frame([this] { ImGui::Begin("Notes"); ImGui::TextUnformatted(_notes.c_str()); ImGui::End(); });
}
```

## Working in the background

`background()` cuts a long task into small pieces between two frames, without another thread. The window stays smooth.

```cpp
bool background() override
{
	if (_queue.empty())
		return false;										// nothing left: the loop waits for the next frame
	index(_queue.back());									// a short piece of work
	_queue.pop_back();
	return true;
}
```

## Testing the interface from a script

A text file plays the mouse, the keyboard and the screenshots, one action per frame. All the screenshots of this guide were made this way.

```text
wait 2
click 160 170
wait 60
click 330 300
wait 90
shot feedback.png
quit
```

```sh
imgui_app_feedback --script example/feedback.txt
```

A command which the library does not know goes to `Application::command`. It puts the application in the state you want, without going through its menus:

```cpp
bool command(const std::vector<std::string>& args) override
{
	if (args[0] != "open" || args.size() < 2)
		return false;
	on_drop({ args[1] });
	return true;
}
```

- `wait 3` gives the interface time to react before a screenshot.
- Positions are in pixels of the window; `--width` and `--height` set its size, and so that of the screenshots.
- `log` writes to the output of the program, and `quit` closes it.

All the commands: [reference](api.md#test-script).
