# imgui-app

Everything a [Dear ImGui](https://github.com/ocornut/imgui) desktop application needs around its interface: window, graphics context (Vulkan or OpenGL), fonts (with CJK fallback), main loop, screenshots and a script driver to test the interface like a user.

Français : [README.fr.md](README.fr.md) · [Guide](docs/guide.md) · [API](docs/api.md)

| Evisto | Binote |
| --- | --- |
| ![Evisto](docs/images/evisto.png) | ![Binote](docs/images/binote.png) |

*Evisto, a presentation tool, and Binote, a text editor for prose in dual view: both built on imgui-app, screenshots made by the script driver.*

- Windows, Linux, macOS (GLFW). Graphics API chosen at start: Vulkan when the system has it (loaded at run time), else OpenGL 3.3 (core 3.2 forward-compatible on macOS); the program always gets a window.
- Builds Dear ImGui and its GLFW, OpenGL 3 and Vulkan backends itself: link one target.
- Fonts: several named fonts, a second file merged behind each, system CJK fonts merged automatically.
- Theme: one struct of colours and metrics (dark or light, rounded, with an accent colour), applied at start or at any time.
- Application hooks: window events (resize, mouse, keys, characters, file drop), close veto, work in the background, before and after each frame.
- Drawing layer (`imgui_app_render.h`): textures, off-screen targets, fragment shaders, meshes and their copies, reading of the window, the same on both APIs; compute shaders with Vulkan.
- Scene layer (`imgui_app_scene.h`, `imgui_app_buffer.h`): the application draws its own 2D and 3D content behind the interface with GLSL shaders, pipelines, vertex and index buffers, textures; one source for OpenGL and Vulkan.
- Second window (`SecondWindow`): presenter screen on another monitor, with its own ImGui context.
- Platform layer (`imgui_app_platform.h`): executable and data folders, UTF-8 paths and text files, hidden child process, file, save and folder dialogs.
- Test driver: a text script plays mouse, keys, waits, screenshots and application commands.

## Build

Requires CMake 3.16+ and a C++20 compiler. Included: Dear ImGui 1.92.1 (`third/imgui`: GLFW, OpenGL 3 and Vulkan backends only), Vulkan-Headers and volk (`third/vulkan`, `third/volk`), the memory allocator VMA (`third/vma`, MIT), and, for Windows, GLFW 3.3 (`third/glfw`: headers and a library built for Visual Studio x64). On Linux and macOS, GLFW 3.3+ comes from the system package; on macOS, Vulkan runs through MoltenVK when installed.

```cmake
add_subdirectory(third/imgui-app imgui-app)
target_link_libraries(app PRIVATE imgui_app)
```

`IMGUI_APP_IMGUI_DIR` (folder holding `imgui.cpp` and `backends/`) and `IMGUI_APP_GLFW_DIR` (Windows: `include/GLFW` and `lib-vc-x64/glfw3.lib`) choose other copies. The application must not compile Dear ImGui again: it comes with the target.

| CMake option | Default | Effect |
| --- | --- | --- |
| `IMGUI_APP_VULKAN` | ON | Builds the Vulkan backend; OFF = OpenGL only. |
| `IMGUI_APP_GLSLANG` | ON | Downloads and builds glslang (git and network at configuration) to compile the shaders of the scene layer to SPIR-V; OFF = the scene layer is OpenGL only. |
| `IMGUI_APP_EXAMPLE` | OFF | Builds the programs of `example/`. |

The example: `cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON`, then `imgui_app_example --script example/demo.txt`. Choose the API with `--renderer auto|opengl|vulkan` or `IMGUI_APP_RENDERER`; `imgui_app_scene_test --script example/scene_test.txt` draws the same scene on both.

## Examples

| [Shader](docs/guide.md#a-picture-and-a-shader) | [Waves](docs/guide.md#keeping-values-from-one-frame-to-the-next) | [Meshes](docs/guide.md#meshes-and-their-copies) | [Compute](docs/guide.md#computing-on-the-graphics-card) |
| --- | --- | --- | --- |
| ![shader](docs/images/shader.png) | ![feedback](docs/images/feedback.png) | ![mesh](docs/images/mesh.png) | ![compute](docs/images/compute.png) |

## Use

The example (`example/main.cpp`): a window, a button, a counter, played by `example/demo.txt`.

![The example](docs/images/example.png)

```cpp
#include "imgui_app.h"

class MyApp : public imgui_app::Application
{
public:
    explicit MyApp(imgui_app::Window& w) : _ui(w.font("ui")) {}
    void frame() override { ImGui::Begin("Hello"); ImGui::Text("Hi"); ImGui::End(); }
    bool command(const std::vector<std::string>& a) override { return false; }   // script commands
    // other overrides: scene(), on_key(), on_drop(), close_requested(), background(), before_frame()...
private:
    ImFont* _ui;
};

int main(int argc, char** argv)
{
    imgui_app::Config config;
    config.title = "My app";
    config.fonts = { { "ui", "fonts/Roboto-Medium.ttf", 16.0f, "fonts/DejaVuSans.ttf" } };
    std::vector<std::string> rest;                                              // non-option arguments
    imgui_app::parse_args(argc, argv, config, rest);
    return imgui_app::run(config, [](imgui_app::Window& w) { return std::make_unique<MyApp>(w); });
}
```

## Limits

- One main window; `SecondWindow` adds another one (presenter screen...), with its own ImGui context sharing the fonts.
- Docking and multi-viewport are not enabled.
- The drawing and scene layers act on the main window and belong to the thread of the loop.

## License

MIT (see [LICENSE](LICENSE)). Dear ImGui is MIT (`third/imgui/LICENSE.txt`), GLFW is zlib (notice at the top of `glfw3.h`).
