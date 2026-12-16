# imgui-app

Everything a [Dear ImGui](https://github.com/ocornut/imgui) desktop application needs around its interface: window, OpenGL context, fonts (with CJK fallback), main loop, screenshots and a script driver to test the interface like a user.

Français : [README.fr.md](README.fr.md) · API: [docs/api.md](docs/api.md)

![Rondo, a presentation tool built on imgui-app](docs/images/rondo.png)

*[Rondo](https://github.com/rebisway/rondo), a presentation tool built on imgui-app: main window, presenter screen on a second monitor, light and dark themes, screenshots made by the script driver.*

- Windows, Linux, macOS (GLFW; Vulkan when the system has it, else OpenGL 3.3, core 3.2 forward-compatible on macOS).
- Builds Dear ImGui and its GLFW/OpenGL3 backends itself: link one target.
- Fonts: several named fonts, a second file merged behind each, system CJK fonts merged automatically.
- Theme: one struct of colours and metrics (dark, rounded, with an accent colour), applied at start or at any time.
- Platform layer (`imgui_app_platform.h`): executable and data folders, UTF-8 paths and text files, hidden child process, file dialog.
- Test driver: a text script plays mouse, keys, waits, screenshots and application commands.

## Build

Requires CMake 3.16+ and a C++20 compiler. Dear ImGui 1.92.1 is included (`third/imgui`, GLFW, OpenGL 3 and Vulkan backends only), and so are Vulkan-Headers and volk (`third/vulkan`, `third/volk`; the Vulkan library itself is loaded at run time), and the memory allocator VMA (`third/vma`, MIT), and so is
GLFW 3.3 for Windows (`third/glfw`: headers and a library built for Visual Studio x64). On Linux and macOS, GLFW 3.3+ comes from the
system package.

```cmake
add_subdirectory(third/imgui-app imgui-app)
target_link_libraries(app PRIVATE imgui_app)
```

`IMGUI_APP_IMGUI_DIR` (folder holding `imgui.cpp` and `backends/`) and `IMGUI_APP_GLFW_DIR` (Windows: `include/GLFW` and
`lib-vc-x64/glfw3.lib`) choose other copies. The application must not compile Dear ImGui again: it comes with the target.

The example: `cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON`, then `imgui_app_example --script example/demo.txt`.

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

## License

MIT (see [LICENSE](LICENSE)). Dear ImGui is MIT (`third/imgui/LICENSE.txt`), GLFW is zlib (notice at the top of `glfw3.h`).
