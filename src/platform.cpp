// imgui-app - Copyright (C) 2026 Thomas Gourgnier - SPDX-License-Identifier: MIT

// imgui-app - platform layer: paths, files, external processes, file dialog

#include "imgui_app_platform.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cctype>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#ifdef _WIN32
#include <Windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#else
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace imgui_app::platform
{
	// The filesystem functions take UTF-8 paths
	static fs::path to_path(const std::string& s)
	{
		return fs::path(std::u8string(s.begin(), s.end()));
	}

	// UTF-8 text of a path, with forward slashes
	static std::string utf8(const fs::path& p)
	{
		const std::u8string s = p.generic_u8string();
		return std::string(s.begin(), s.end());
	}

	std::string executable_folder()
	{
#ifdef _WIN32
		wchar_t buffer[MAX_PATH * 2];
		const DWORD n = GetModuleFileNameW(nullptr, buffer, MAX_PATH * 2);
		return utf8(fs::path(std::wstring(buffer, n)).parent_path());
#elif defined(__APPLE__)
		char buffer[4096];
		uint32_t size = sizeof(buffer);
		if (_NSGetExecutablePath(buffer, &size) != 0)
			return ".";
		return utf8(fs::weakly_canonical(fs::path(buffer)).parent_path());
#else
		return utf8(fs::read_symlink("/proc/self/exe").parent_path());
#endif
	}

	// Windows: beside the program (a portable folder). Linux and macOS: the folder of the user, the program may be in a folder which cannot be written.
	// Linux uses the name in lower case, as the XDG convention wants.
	std::string data_folder(const std::string& app_name)
	{
#if !defined(_WIN32) && !defined(__APPLE__)
		std::string lower = app_name;
		for (char& c : lower)
			c = (char)std::tolower((unsigned char)c);
#endif
#ifdef _WIN32
		const std::string dir = combine(executable_folder(), "data");
#else
		const char* home = std::getenv("HOME");
		std::string base = home ? home : ".";
#ifdef __APPLE__
		base = combine(base, "Library/Application Support/" + app_name);
#else
		const char* xdg = std::getenv("XDG_DATA_HOME");
		base = xdg && *xdg ? combine(xdg, lower) : combine(base, ".local/share/" + lower);
#endif
		const std::string dir = base;
#endif
		make_directories(dir);
		return dir;
	}

	std::string combine(const std::string& left, const std::string& right)
	{
		if (left.empty())
			return right;
		if (right.empty())
			return left;
		return utf8(to_path(left) / to_path(right));
	}

	std::string file_name(const std::string& path)
	{
		return utf8(to_path(path).filename());
	}

	std::string parent_path(const std::string& path)
	{
		return utf8(to_path(path).parent_path());
	}

	bool exists(const std::string& path)
	{
		std::error_code ec;
		return fs::exists(to_path(path), ec);
	}

	// Calls f(name) for each file of a folder
	template <class F>
	static void each_file(const std::string& folder, F f)
	{
		std::error_code ec;
		for (const fs::directory_entry& e : fs::directory_iterator(to_path(folder), ec))
			if (e.is_regular_file(ec))
				f(e);
	}

	bool is_directory(const std::string& path)
	{
		std::error_code ec;
		return fs::is_directory(to_path(path), ec);
	}

	std::vector<std::string> list_files(const std::string& folder)
	{
		std::vector<std::string> names;
		each_file(folder, [&](const fs::directory_entry& e) { names.push_back(utf8(e.path().filename())); });
		std::sort(names.begin(), names.end());
		return names;
	}

	bool make_directories(const std::string& path)
	{
		std::error_code ec;
		fs::create_directories(to_path(path), ec);
		return !ec;
	}

	static bool matches(const std::string& name, const std::string& prefix, const std::string& suffix)
	{
		return name.size() >= prefix.size() + suffix.size() && name.compare(0, prefix.size(), prefix) == 0 &&
			name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
	}

	void remove_files(const std::string& folder, const std::string& prefix, const std::string& suffix)
	{
		std::vector<fs::path> files;
		each_file(folder, [&](const fs::directory_entry& e) {
			if (matches(utf8(e.path().filename()), prefix, suffix))
				files.push_back(e.path());
		});
		std::error_code ec;
		for (const fs::path& p : files)
			fs::remove(p, ec);
	}

	int count_files(const std::string& folder, const std::string& prefix, const std::string& suffix)
	{
		int n = 0;
		each_file(folder, [&](const fs::directory_entry& e) {
			if (matches(utf8(e.path().filename()), prefix, suffix))
				n++;
		});
		return n;
	}

	bool read_text(const std::string& path, std::string& text)
	{
		std::ifstream in(to_path(path), std::ios::binary);
		if (!in)
			return false;
		std::stringstream ss;
		ss << in.rdbuf();
		text = ss.str();
		if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
			text.erase(0, 3);
		// LF line breaks
		std::string out;
		out.reserve(text.size());
		for (char c : text)
			if (c != '\r')
				out += c;
		text.swap(out);
		return true;
	}

	bool write_text(const std::string& path, const std::string& text)
	{
		make_directories(parent_path(path));
		std::ofstream out(to_path(path), std::ios::binary);
		if (!out)
			return false;
		out << text;
		return (bool)out;
	}

	std::vector<std::string> split_lines(const std::string& text)
	{
		std::vector<std::string> lines;
		size_t start = 0;
		while (start <= text.size())
		{
			const size_t end = text.find('\n', start);
			if (end == std::string::npos)
			{
				if (start < text.size())
					lines.push_back(text.substr(start));
				break;
			}
			lines.push_back(text.substr(start, end - start));
			start = end + 1;
		}
		return lines;
	}

	int run(const std::string& command_line, const std::string& working_folder, std::string& output)
	{
		output.clear();
#ifdef _WIN32
		SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
		HANDLE read_end = nullptr, write_end = nullptr;
		if (!CreatePipe(&read_end, &write_end, &sa, 0))
			return -1;
		SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

		STARTUPINFOW si = {};
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
		si.wShowWindow = SW_HIDE;
		si.hStdOutput = write_end;
		si.hStdError = write_end;
		si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

		auto widen = [](const std::string& s) {
			const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
			std::wstring w(n, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
			return w;
		};
		std::wstring command = widen(command_line);
		const std::wstring folder = widen(working_folder);
		PROCESS_INFORMATION pi = {};
		const BOOL ok = CreateProcessW(nullptr, &command[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
			folder.empty() ? nullptr : folder.c_str(), &si, &pi);
		CloseHandle(write_end);
		if (!ok)
		{
			CloseHandle(read_end);
			return -1;
		}
		char buffer[4096];
		DWORD n = 0;
		while (ReadFile(read_end, buffer, sizeof(buffer), &n, nullptr) && n > 0)
			output.append(buffer, n);
		CloseHandle(read_end);
		WaitForSingleObject(pi.hProcess, INFINITE);
		DWORD code = 0;
		GetExitCodeProcess(pi.hProcess, &code);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		return (int)code;
#else
		// A shell: the folder is entered first, the errors come with the output
		const std::string quoted = working_folder.empty() ? "" : "cd '" + working_folder + "' && ";
		FILE* pipe = popen((quoted + command_line + " 2>&1").c_str(), "r");
		if (!pipe)
			return -1;
		char buffer[4096];
		size_t n;
		while ((n = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
			output.append(buffer, n);
		const int status = pclose(pipe);
		return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
	}

#ifdef _WIN32
	static std::wstring widen(const std::string& s)
	{
		const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
		return w;
	}
#else
	// Single quotes for the shell
	static std::string shell_quote(const std::string& s)
	{
		std::string q = "'";
		for (char c : s)
			q += c == '\'' ? std::string("'\\''") : std::string(1, c);
		return q + "'";
	}
#endif

	bool launch(const std::string& command_line, const std::string& working_folder)
	{
#ifdef _WIN32
		std::wstring command = widen(command_line);
		const std::wstring folder = widen(working_folder);
		STARTUPINFOW si = {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi = {};
		if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr,
			folder.empty() ? nullptr : folder.c_str(), &si, &pi))
			return false;
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		return true;
#else
		const std::string cd = working_folder.empty() ? "" : "cd " + shell_quote(working_folder) + " && ";
		return std::system(("(" + cd + command_line + ") >/dev/null 2>&1 &").c_str()) == 0;
#endif
	}

	bool open_with_system(const std::string& target)
	{
#ifdef _WIN32
		return (INT_PTR)ShellExecuteW(nullptr, L"open", widen(target).c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
#elif defined(__APPLE__)
		return std::system(("open " + shell_quote(target) + " >/dev/null 2>&1 &").c_str()) == 0;
#else
		return std::system(("xdg-open " + shell_quote(target) + " >/dev/null 2>&1 &").c_str()) == 0;
#endif
	}

	std::string open_file_dialog(const char* filter)
	{
#ifdef _WIN32
		wchar_t file[MAX_PATH * 2] = {};
		std::wstring wfilter;
		for (const char* p = filter; *p; p += strlen(p) + 1)
		{
			wfilter.append(std::wstring(p, p + strlen(p)));
			wfilter.push_back(L'\0');
		}
		wfilter.push_back(L'\0');
		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.lpstrFilter = wfilter.c_str();
		ofn.lpstrFile = file;
		ofn.nMaxFile = MAX_PATH * 2;
		ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&ofn))
			return "";
		return utf8(fs::path(file));
#else
		// No dialog library: the one of the desktop. The filter is a list of NUL-separated pairs (name, patterns), as for GetOpenFileName.
		std::string patterns;
		if (*filter)
			patterns = filter + strlen(filter) + 1;
		std::string output;
#ifdef __APPLE__
		std::string types;
		for (size_t at = 0; at < patterns.size();)
		{
			size_t end = patterns.find_first_of(";", at);
			std::string one = patterns.substr(at, end == std::string::npos ? std::string::npos : end - at);
			if (one.compare(0, 2, "*.") == 0 && one.size() > 2 && one != "*.*")
				types += std::string(types.empty() ? "" : ", ") + "\"" + one.substr(2) + "\"";
			if (end == std::string::npos)
				break;
			at = end + 1;
		}
		const std::string script = "POSIX path of (choose file" + (types.empty() ? std::string() : " of type {" + types + "}") + ")";
		if (run("osascript -e '" + script + "'", "", output) != 0)
			return "";
#else
		std::string list;
		for (char c : patterns)
			list += c == ';' ? ' ' : c;
		const std::string command = "zenity --file-selection" + (list.empty() ? std::string() : " --file-filter='" + list + "'") + " 2>/dev/null || kdialog --getopenfilename . '" + list + "' 2>/dev/null";
		if (run(command, "", output) != 0)
			return "";
#endif
		// The output ends with a line break
		while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
			output.pop_back();
		return output;
#endif
	}

	std::string save_file_dialog(const char* filter, const std::string& default_name)
	{
#ifdef _WIN32
		wchar_t file[MAX_PATH * 2] = {};
		std::wstring name(default_name.size() + 1, L' ');
		name.resize(MultiByteToWideChar(CP_UTF8, 0, default_name.c_str(), (int)default_name.size(), &name[0], (int)name.size()));
		wcsncpy_s(file, name.c_str(), _TRUNCATE);
		std::wstring wfilter;
		for (const char* p = filter; *p; p += strlen(p) + 1)
		{
			wfilter.append(std::wstring(p, p + strlen(p)));
			wfilter.push_back(wchar_t(0));
		}
		wfilter.push_back(wchar_t(0));
		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.lpstrFilter = wfilter.c_str();
		ofn.lpstrFile = file;
		ofn.nMaxFile = MAX_PATH * 2;
		ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetSaveFileNameW(&ofn))
			return "";
		return utf8(fs::path(file));
#else
		std::string output;
#ifdef __APPLE__
		if (run("osascript -e 'POSIX path of (choose file name default name \"" + default_name + "\")'", "", output) != 0)
			return "";
#else
		const std::string command = "zenity --file-selection --save --confirm-overwrite --filename='" + default_name + "' 2>/dev/null || kdialog --getsavefilename '" + default_name + "' 2>/dev/null";
		if (run(command, "", output) != 0)
			return "";
#endif
		while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
			output.pop_back();
		return output;
#endif
	}

	std::string open_folder_dialog()
	{
#ifdef _WIN32
		// The common item dialog in folder mode
		std::string result;
		const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		IFileOpenDialog* dialog = nullptr;
		if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dialog))))
		{
			DWORD options = 0;
			dialog->GetOptions(&options);
			dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
			if (SUCCEEDED(dialog->Show(nullptr)))
			{
				IShellItem* item = nullptr;
				if (SUCCEEDED(dialog->GetResult(&item)))
				{
					PWSTR path = nullptr;
					if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
					{
						result = utf8(fs::path(std::wstring(path)));
						CoTaskMemFree(path);
					}
					item->Release();
				}
			}
			dialog->Release();
		}
		if (SUCCEEDED(init))
			CoUninitialize();
		return result;
#else
		std::string output;
#ifdef __APPLE__
		if (run("osascript -e 'POSIX path of (choose folder)'", "", output) != 0)
			return "";
#else
		if (run("zenity --file-selection --directory 2>/dev/null || kdialog --getexistingdirectory . 2>/dev/null", "", output) != 0)
			return "";
#endif
		while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
			output.pop_back();
		return output;
#endif
	}
}
