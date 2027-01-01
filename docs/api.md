# API

Examples and pictures: [guide](guide.md).

Header: `include/imgui_app.h`, namespace `imgui_app`.

## `struct Font`
| Field | Meaning |
|---|---|
| `name` | Key for `Window::font()`. |
| `file` | TTF/OTF path. A missing file is logged and skipped. |
| `size` | Pixels. |
| `merge_file` | Optional second file merged behind the first (glyphs missing from `file`). |
| `merge_scale` | Size of the merged font relative to `size` (default 0.95). |

## `struct Theme`
Colours (`ImVec4`, RGBA) and metrics of the interface. Defaults: dark background, one blue accent, rounded corners.
| Field | Meaning |
|---|---|
| `window_bg`, `child_bg`, `popup_bg`, `menu_bg` | Backgrounds of windows, child regions, popups, the menu bar. |
| `border` | Borders and separators. |
| `frame`, `frame_hovered`, `frame_active` | Input fields and combos. |
| `accent`, `accent_hovered`, `accent_active` | Buttons; `accent_hovered` also colours hovered tabs. |
| `header`, `header_hovered`, `header_active` | Collapsing headers and selected rows. |
| `tab`, `tab_selected` | Tabs. |
| `check_mark`, `slider_grab` | Check marks, slider grabs. |
| `light` | The colours the theme does not name (text...) come from ImGui's light style. `Theme::light_theme()` returns a light theme with the same accent. |
| `rounding`, `scrollbar_rounding` | Corner radius in pixels. |
| `frame_padding`, `item_spacing`, `scrollbar_size` | Spacing in pixels. |

`void apply_theme(const Theme&)`: applies it to the current ImGui style after resetting to ImGui's dark style. `run()` calls it with `Config::theme`; call it again to switch while running. Colours not named here keep ImGui's dark values.

## `struct Config`
| Field | Meaning |
|---|---|
| `title`, `width`, `height` | Window. |
| `ini_file` | ImGui layout file; empty = none. |
| `theme` | The look, see `Theme`. |
| `fonts` | Fonts to load; the first that loads is the default. Empty = ImGui's built-in font. |
| `glyph_ranges` | Zero-terminated `ImWchar` pairs; null = Latin, Latin Extended, punctuation, arrows, math, box drawing, symbols. Must outlive `run`. |
| `cjk` | Merge the system Chinese/Japanese/Korean fonts behind each font (default true). |
| `clear_color` | RGBA background. |
| `script` | Test script path; empty = interactive. |
| `renderer` | Graphics API: `Auto` (default), `OpenGL`, `Vulkan`; see below. |
| `graphics_card` | Vulkan: one of `render::device_names()`; empty or absent: the most capable one. |
| `scene` | The application draws a scene (`Application::scene`): only the graphics APIs which can are tried. |
| `log` | Diagnostics sink; null = stderr. |

## `void parse_args(int argc, char** argv, Config&, std::vector<std::string>& rest)`
Reads `--script FILE`, `--width N`, `--height N`, `--renderer NAME`; other arguments are appended to `rest`.

## `class Window`
- `GLFWwindow* handle() const`
- `ImFont* font(const std::string& name) const`: null when not loaded.
- `bool screenshot(const std::string& png_path) const`: the current framebuffer; call it during a frame.
- `void draw_now(build, clear)`: builds, draws and shows one frame at once, outside the loop (a start screen while the application loads); `build` runs between `NewFrame` and `Render`, `clear` is an RGBA colour. Events are not read.

## `class SecondWindow`
A second window (presenter screen on another monitor) with its own ImGui context, which shares the fonts of the main one, and its own graphics context, which shares the textures. Its inputs are those of this window: read them inside `build`.
- `bool open(const Window& main, title, int monitor = -1, width = 1280, height = 720)`: `monitor >= 0` moves it to that monitor, maximized; -1 = beside the main window. False if it cannot be created.
- `void close()`, `bool is_open()`, `bool close_requested()` (the user closed it: call `close()`).
- `void frame(build)`: from `Application::frame()`; runs `build` between `NewFrame` and `Render` of this window, then shows it.
- `bool screenshot(png_path)`: taken at the next `frame()`.
- `void set_style(const ImGuiStyle&)`: e.g. after `apply_theme()`; applied at the next `frame()`.
- `static int monitor_count()`.

## `class Application`
- `virtual void frame() = 0`: builds the interface, between `NewFrame` and `Render`.
- `virtual void scene(scene::Context&)`: draws the scene behind the interface (`Config::scene`), after `frame()`; see Scene layer.
- Window events, given after Dear ImGui has seen them (`io.WantCaptureMouse` is up to date): `on_framebuffer_size(w, h)`, `on_cursor_pos(x, y)`, `on_mouse_button(button, action, mods)`, `on_scroll(dx, dy)`, `on_cursor_enter(entered)`, `on_key(key, scancode, action, mods)`, `on_char(codepoint)`, `on_drop(paths)`.
- `virtual bool close_requested()`: the window is asked to close; return false to keep it open (default true).
- `virtual bool background()`: work done after each frame and, while it returns true, every millisecond until the next frame (the loop then does not wait for the vertical blank).
- `virtual void before_frame()` / `after_draw()`: after the events are read and before the frame begins / once the frame is drawn and not yet shown (the picture can be read back here).
- `virtual void closing()`: the loop is over, the window and the context still exist.
- `virtual bool command(const std::vector<std::string>& args)`: script command not known to the library; `args[0]` is the command. Return false if unknown (the driver prints `unknown command`).

## `int run(const Config&, const Factory&)`
`Factory = std::function<std::unique_ptr<Application>(Window&)>`. Creates the window and the ImGui context, loads the fonts, calls the factory (a null result stops with code 1), loops until the window closes or the script quits, destroys the application before the context. Returns the process exit code.

## Graphics API and drawing layer
Header: `include/imgui_app_render.h`, namespace `imgui_app::render`. The application never calls OpenGL or Vulkan itself: textures, off-screen drawing and reading of the window go through these functions, which act on the main window of `run()` and belong to the thread of the loop.

**Choice of the API.** `Config::renderer` (`Auto`, `OpenGL`, `Vulkan`), `--renderer auto|opengl|vulkan`, or the environment variable `IMGUI_APP_RENDERER` (it wins over the configuration). `Auto` tries Vulkan, then OpenGL. A choice that does not start (no driver, no suitable card) falls back to OpenGL and says so through `Config::log`: the program always gets a window. Vulkan is loaded at run time (volk), so a system without it needs nothing. Build option `IMGUI_APP_VULKAN` (CMake, default ON) leaves the Vulkan backend out. On macOS Vulkan runs through MoltenVK, which must be installed or shipped as `libvulkan.dylib` / `libMoltenVK.dylib`.

| Function | Meaning |
|---|---|
| `const char* api_name()` | `"OpenGL"` or `"Vulkan"`. |
| `std::string device_name()` | The graphics card and its driver, as the API reports them. |
| `std::vector<std::string> device_names()` | The cards which can draw the windows, for `Config::graphics_card`; empty for OpenGL. |
| `void set_vsync(bool)` | Wait for the vertical blank (default) or draw as fast as possible. |
| `ImTextureID create_texture(w, h, Format, mipmaps, opaque, pixels = nullptr, stride = 0)` | A texture from 4-byte pixels, rows from the top (`RGBA` or `BGRA`); `stride` in pixels, 0 = `w`; `pixels` null = empty, to fill with `update_texture`. `mipmaps`: smaller sizes are built; `opaque`: alpha ignored. Returns 0 on failure. |
| `void update_texture(texture, w, h, Format, pixels, stride = 0)` | Replaces the whole picture (same size and format). |
| `void destroy_texture(texture)` | Release it before `run()` ends (destroy the application first). |
| `std::unique_ptr<Target> create_target(w, h, floating = false)` | A picture drawn off screen; `floating`: 16-bit floats, written by `shade` and read by `read_floats`. |
| `bool read_window(rgba, w, h)` | The main window as just drawn, RGBA, rows from the top. In Vulkan the frame is drawn again off screen. |

### `class Target`
| Function | Meaning |
|---|---|
| `bool valid()` | False when the target could not be created. |
| `void draw(ImDrawData*)` | Draws ImGui data, on black. The data is laid out for the size of the target, scale 1; built by hand, it needs no `OwnerViewport`. |
| `void shade(shader, params, images = nullptr, count = 0)` | Draws a shader over the whole target. |
| `void draw_mesh(shader, mesh, params, clear, images = nullptr, count = 0, samples = 1)` | Draws a mesh over the colour `clear` (RGBA), hidden parts removed. `samples` per pixel (1, 2, 4 or 8) smooth the edges. |
| `void draw_meshes(shader, draws, draw_count, clear, images = nullptr, count = 0, samples = 1, shadow = nullptr)` | Several meshes with one depth buffer; the shader and the images are common to all. `samples` as for `draw_mesh`. `shadow`, optional, is a `Shadow`: what a light sees, drawn before for `sunlight()`. |
| `bool read(rgba)` | The pixels, RGBA, rows from the top. |
| `bool read_floats(rgba)` | The values of a floating target. |
| `texture()`, `uv0()`, `uv1()` | To show it upright with `Image` or `AddImage`, or to give it to another shader. |

A texture id is 64 bits (an OpenGL name, a Vulkan descriptor): store it as `ImTextureID`, never as `unsigned`.

### Shaders
| Function | Meaning |
|---|---|
| `Shader create_shader(source, &error)` | GLSL which defines `vec4 shade(vec2 uv)`. 0 and the log of the compiler on failure. |
| `Shader create_mesh_shader(source, &error, move = "")` | GLSL which defines `vec4 shade(vec3 position, vec3 normal, vec2 uv)`, for `draw_mesh` and `draw_meshes`. The source of a mesh may call `float sunlight()`, 0 in the shadows of a `Shadow` and 1 in the light. `move`, optional, is GLSL which defines `vec3 move(vec3 position, vec3 normal, vec2 uv, vec3 at)`: it displaces each vertex, `at` being the place of its copy. |
| `void destroy_shader(shader)` | Both kinds. |
| `void set_shader_cache(folder)` | Vulkan: keeps the compiled shaders in this folder; empty = no cache. |

A shader reads `param[0]` to `param[7]` (`shader_params` = 32 floats) and `image0` to `image3`; a missing image reads as black. For a mesh, `param[4]` to `param[7]` are the columns of the matrix to clip space (y = -1 at the top, z from 0 to 1).

### Meshes
| Type or function | Meaning |
|---|---|
| `struct Vertex` | `position[3]`, `normal[3]`, `uv[2]`. |
| `struct Instance` | A copy: `at[3]`, `scale`, `turn[4]` (unit quaternion x, y, z, w). |
| `Mesh create_mesh(vertices, count, instances = nullptr, instance_count = 0, indices = nullptr, index_count = 0)` | Triangles, three vertices each; without instances, drawn once. With `indices` (32 bits), three per triangle, shared vertices are given once. |
| `void destroy_mesh(mesh)` | |
| `int max_samples()` | The most samples per pixel of `draw_mesh` and `draw_meshes`: 1, 2, 4 or 8; more are brought down to it. |
| `bool has_instances()` | Whether copies can have a buffer of their own (Vulkan). |
| `Instances create_instances(capacity)` | This buffer; 0 elsewhere. |
| `void update_instances(instances, data, count)` | Replaces the first `count` copies. |
| `void destroy_instances(instances)` | |

`struct MeshDraw`, one mesh of `draw_meshes`:
| Field | Meaning |
|---|---|
| `mesh`, `params` | The mesh, and the 32 floats its shader reads. |
| `instances`, `instance_count` | Copies drawn in place of those of the mesh. |
| `places` | Or copies placed by a compute shader: a storage with one `Instance` per copy. |
| `blend` | Mixed with what is behind by the alpha of the shader, without hiding anything: give these ones last, the furthest first. |

`struct Shadow`, Vulkan only (`has_shadows()`):
| Field | Meaning |
|---|---|
| `draws`, `count` | What casts shadows; `params[16]` to `[31]` are its matrix to the clip space of the light. |
| `size` | Pixels along a side of the picture of the light. |
| `rows[3]` | From (x, y, w, 1) of the clip space of the scene to this picture: x and y, then the depth, from 0 to 1. |
| `bias` | Depth under which a surface does not shade itself. |

### Compute
Vulkan; elsewhere these functions do nothing or return 0.
| Function | Meaning |
|---|---|
| `bool has_compute()` | Whether the card computes. |
| `Storage create_storage(floats, data = nullptr)` | Values kept on the card; `floats` is a multiple of 4; zeros without `data`. |
| `void update_storage(storage, data, floats)` | Replaces the first values, before the next `compute`. |
| `void request_storage(storage)` | Asks for the values once the next `compute` which uses them is over. |
| `bool read_storage(storage, data)` | The last values which have arrived; false when there are none newer. |
| `void destroy_storage(storage)` | |
| `ComputeShader create_compute_shader(source, &error)` | GLSL which defines `void compute(uint i)`; it reads and writes `buffer0` to `buffer3`, arrays of `vec4`. |
| `bool compute(shader, params, buffers, buffer_count, count)` | Runs it for `i` from 0 to `count`, without waiting; the buffers are all different. `param[0].y` is `count`. |
| `void destroy_compute_shader(shader)` | |

## Scene layer
Headers: `include/imgui_app_scene.h`, `include/imgui_app_buffer.h`, namespace `imgui_app::scene`. The application draws its own 2D and 3D content behind the interface, the same whatever the graphics API: objects are made up front, the frame binds them and draws. Set `Config::scene`; the work is done in `Application::scene(Context&)`, on the thread of the loop.

- **Shaders**: `create_program(vertex, fragment, &error)` takes Vulkan GLSL (`#version 450`; the OpenGL backend adapts it). Vertex inputs have a `location`; one uniform block `layout(set = 0, binding = 0, std140)`; textures `layout(set = 1, binding = N) uniform sampler2D`; the vertex index is `gl_VertexIndex`. Returns 0 and the compiler log on failure. On Vulkan the shaders are compiled with glslang (`IMGUI_APP_GLSLANG`).
- **Pipelines**: `create_pipeline(PipelineDesc)`: `program`, `primitive` (`Points`, `Lines`, `LineStrip`, `Triangles`, `TriangleStrip`), `attributes` (`location`, `type`, `offset`), `stride`, `blend`, `depth_test`, `depth_write`. Made once, bound many times.
- **Buffers**: `create_buffer`, `update_buffer`, `destroy_buffer`; or the objects `VertexBuffer` and `IndexBuffer` (16 or 32 bits), which free themselves, take a `std::span` of any type and, with `Usage::Dynamic`, grow when needed.
- **Textures**: `create_texture(w, h, TextureFormat::RGBA8 | R32F, Filter, Wrap, mipmaps, data)` returns an `ImTextureID`, usable by ImGui (`AddImage`) and by shaders; `update_texture` replaces a rectangle (`row_length` for a part of a larger map); `destroy_texture`.
- **`Context`** (valid during `scene()` only): `width()`, `height()`, `viewport(x, y, w, h)` (origin bottom left), `clear_depth()`, `clear_color(r, g, b, a)`, `bind_pipeline`, `set_uniforms` / `uniforms(struct)` (std140, at most 4096 bytes), `bind_texture(binding, texture)`, `draw(buffer, first, count)`, `draw_with(buffer, primitive, first, count, DrawOptions)` (changes the primitive or `blend` / `depth_test` / `depth_write` for one draw), `draw_vertices(count)` (from `gl_VertexIndex`), `submit(DrawCall)`.
- **Per-frame vertices**: `Context::stream(span)` copies vertices into a buffer owned by the library, valid until the end of the frame: nothing to keep. Drawn with `draw(context, range)` or `draw_indexed(context, range, indices)`.
- **Indexed draws**: `draw_indexed(context, vertices, indices, primitive, first, count)`.

`example/scene_test.cpp` exercises all of it; the picture must be identical on OpenGL and Vulkan.

## Platform layer
Header: `include/imgui_app_platform.h`, namespace `imgui_app::platform`. Paths are UTF-8; results use forward slashes. Nothing throws.

| Function | Effect |
|---|---|
| `executable_folder()` | Folder of the executable. |
| `data_folder(app_name)` | Folder for settings, logs, caches; created if missing. Windows: `data` beside the executable. Linux: `$XDG_DATA_HOME` or `~/.local/share`, then `app_name` in lower case. macOS: `~/Library/Application Support/<app_name>`. |
| `combine(a, b)`, `file_name(p)`, `parent_path(p)` | Path arithmetic; `combine` accepts an empty side. |
| `exists(p)`, `is_directory(p)`, `make_directories(p)` | Existence; folder test; create a folder and its parents. |
| `list_files(folder)` | Names of the regular files of a folder, sorted by name. |
| `remove_files(folder, prefix, suffix)`, `count_files(...)` | Delete or count the files whose name starts and ends so. |
| `read_text(path, text)` | UTF-8 text with LF line breaks (BOM dropped, CR removed). |
| `write_text(path, text)` | UTF-8 without BOM; parent folders created. |
| `split_lines(text)` | Lines on LF. |
| `run(command, folder, output)` | Runs a command without a window and waits; `output` gets stdout and stderr; returns the exit code, -1 if it could not start. Linux and macOS go through the shell: quote the arguments. |
| `open_file_dialog(filter)` | `filter` = pairs (name, patterns) each ended by a NUL, the whole ended by a second NUL (`"Markdown\0*.md;*.txt\0"`). Windows: system dialog; Linux: zenity, else kdialog; macOS: osascript. Returns "" if cancelled or unavailable. |
| `save_file_dialog(filter, default_name)` | Dialog to choose where to write a file (same filter and programs as `open_file_dialog`); the file is not created. Returns "" if cancelled or unavailable. |
| `open_folder_dialog()` | Folder selection (Windows: common item dialog; Linux: zenity, else kdialog; macOS: osascript). "" if cancelled or unavailable. |

## Test script
One command per line, `#` starts a comment. The script is played one action per frame.

| Command | Effect |
|---|---|
| `wait N` | N idle frames. |
| `move X Y` | Mouse to (X, Y). |
| `click X Y [count] [mods]` / `rclick X Y [mods]` | Left / right click. |
| `drag X1 Y1 X2 Y2 [mods]` | Left drag. (`mods`: `ctrl`, `shift`, `alt`). |
| `type TEXT` | Text input (UTF-8). |
| `key NAME [ctrl] [shift] [alt]` | Key press: `a`-`z`, `0`-`9`, `f1`-`f12`, `enter`, `backspace`, `delete`, `tab`, `escape`, arrows, `home`, `end`, `pageup`, `pagedown`, `space`, `minus`, `equal`, `kpadd`, `kpsub`. |
| `wheel DY` | Mouse wheel. |
| `shot FILE.png` | Screenshot after the frame is drawn. |
| `log TEXT` | Prints TEXT. |
| `quit` | Ends the loop. |
| anything else | `Application::command`; a quoted word (`"a b"`) keeps its spaces. |

`Application::command_pending` has the command run again at the next frame; `Application::command_error` gives the reason of a failure, printed with the line number.

When the script ends the loop stops. Coordinates are window pixels.
