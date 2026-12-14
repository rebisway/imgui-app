# API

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
| `log` | Diagnostics sink; null = stderr. |

## `void parse_args(int argc, char** argv, Config&, std::vector<std::string>& rest)`
Reads `--script FILE`, `--width N`, `--height N`; other arguments are appended to `rest`.

## `class Window`
- `GLFWwindow* handle() const`
- `ImFont* font(const std::string& name) const`: null when not loaded.
- `bool screenshot(const std::string& png_path) const`: the current framebuffer; call it during a frame.

## `class Application`
- `virtual void frame() = 0`: builds the interface, between `NewFrame` and `Render`.
- `virtual bool command(const std::vector<std::string>& args)`: script command not known to the library; `args[0]` is the command. Return false if unknown (the driver prints `unknown command`).

## `int run(const Config&, const Factory&)`
`Factory = std::function<std::unique_ptr<Application>(Window&)>`. Creates the window and the ImGui context, loads the fonts, calls the factory (a null result stops with code 1), loops until the window closes or the script quits, destroys the application before the context. Returns the process exit code.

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
| `click X Y [count]` / `rclick X Y` | Left / right click. |
| `drag X1 Y1 X2 Y2` | Left drag. |
| `type TEXT` | Text input (UTF-8). |
| `key NAME [ctrl] [shift] [alt]` | Key press: `a`-`z`, `0`-`9`, `f1`-`f12`, `enter`, `backspace`, `delete`, `tab`, `escape`, arrows, `home`, `end`, `pageup`, `pagedown`, `space`, `minus`, `equal`, `kpadd`, `kpsub`. |
| `wheel DY` | Mouse wheel. |
| `shot FILE.png` | Screenshot after the frame is drawn. |
| `log TEXT` | Prints TEXT. |
| `quit` | Ends the loop. |
| anything else | `Application::command`; a quoted word (`"a b"`) keeps its spaces. |

When the script ends the loop stops. Coordinates are window pixels.
