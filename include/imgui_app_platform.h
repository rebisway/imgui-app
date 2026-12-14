// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - platform layer: paths, files, external processes and the file dialog, the same on Windows, Linux and macOS.
// Every path is UTF-8 with forward slashes in the results; the functions never throw.

#pragma once
#ifndef _IMGUI_APP_PLATFORM_H
#define _IMGUI_APP_PLATFORM_H

#include <string>
#include <vector>

namespace imgui_app::platform
{
	// ---- Folders ----

	// Folder of the running executable (resources are shipped beside it)
	std::string executable_folder();
	// Folder for what the program writes (settings, logs, caches), created if missing. Windows: `data` beside the executable (portable).
	// Linux: $XDG_DATA_HOME or ~/.local/share, then the name in lower case. macOS: ~/Library/Application Support/<app_name>.
	std::string data_folder(const std::string& app_name);

	// ---- Paths ----

	std::string combine(const std::string& left, const std::string& right);	// left/right; one of them may be empty
	std::string file_name(const std::string& path);							// last component
	std::string parent_path(const std::string& path);
	bool exists(const std::string& path);
	bool is_directory(const std::string& path);
	// Names (not paths) of the regular files of a folder, sorted by name; empty if the folder cannot be read
	std::vector<std::string> list_files(const std::string& folder);
	bool make_directories(const std::string& path);							// no error if it exists

	// ---- Files ----

	// Deletes the files of a folder whose name starts with `prefix` and ends with `suffix`
	void remove_files(const std::string& folder, const std::string& prefix, const std::string& suffix);
	// Number of such files
	int count_files(const std::string& folder, const std::string& prefix, const std::string& suffix);
	// A text file as UTF-8 with LF line breaks (BOM dropped, CR removed)
	bool read_text(const std::string& path, std::string& text);
	// Writes UTF-8 without BOM; the parent folders are created
	bool write_text(const std::string& path, const std::string& text);
	// Lines of a text split on LF (no empty line is added after a final LF)
	std::vector<std::string> split_lines(const std::string& text);

	// ---- Processes and dialogs ----

	// Runs a command line without showing a window and waits for it. `working_folder` may be empty. `output` gets stdout and stderr.
	// Returns the exit code, -1 when the program could not be started. Linux and macOS go through the shell: quote the arguments.
	int run(const std::string& command_line, const std::string& working_folder, std::string& output);
	// Starts a command line and does not wait for it; a console program gets its own console window. `working_folder` may be empty.
	// Linux and macOS go through the shell. False when it could not be started.
	bool launch(const std::string& command_line, const std::string& working_folder);
	// Opens a URL, or a file or folder with the program the system associates with it (Windows: ShellExecute; Linux: xdg-open;
	// macOS: open). Does not wait.
	bool open_with_system(const std::string& target);

	// File selection dialog. `filter` is a list of pairs (name, patterns) each ended by a NUL and the whole ended by a second NUL,
	// e.g. "Markdown\0*.md;*.txt\0". Windows: the system dialog; Linux: zenity, else kdialog; macOS: osascript. Returns "" if cancelled
	// or if no dialog program exists.
	std::string open_file_dialog(const char* filter);
	// Dialog to choose where to write a file; `default_name` is proposed. Same filter format and programs as open_file_dialog.
	// The file is not created. "" if cancelled or unavailable.
	std::string save_file_dialog(const char* filter, const std::string& default_name);
	// Folder selection dialog (same programs as above); "" if cancelled or unavailable
	std::string open_folder_dialog();
}

#endif
