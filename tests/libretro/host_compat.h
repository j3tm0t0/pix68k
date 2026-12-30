// 試験が使う OS の機能の違い (共有ライブラリの読み込みと、一時ディレクトリの作成) を吸収する。
#pragma once

#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>

#define RTLD_NOW 0
#define RTLD_LOCAL 0
inline void* dlopen(const char* path, int) { return (void*)LoadLibraryA(path); }
inline void* dlsym(void* library, const char* name) { return (void*)GetProcAddress((HMODULE)library, name); }
inline int dlclose(void* library) { return FreeLibrary((HMODULE)library) ? 0 : 1; }
inline const char* dlerror() {
    static std::string message;
    message = "Windows error " + std::to_string(GetLastError());
    return message.c_str();
}

// 作れなければ空のパスを返す
inline std::filesystem::path makeTempDir(const char* name) {
    std::error_code ec;
    const auto base = std::filesystem::temp_directory_path(ec);
    if(ec) return {};
    for(int i = 0; i < 1000; i++) {
        const auto path = base / (std::string(name) + "." + std::to_string(_getpid()) + "." + std::to_string(i));
        if(std::filesystem::create_directory(path, ec)) return path;
    }
    return {};
}
#else
#include <dlfcn.h>
#include <unistd.h>
#include <cstdlib>
#include <vector>

inline std::filesystem::path makeTempDir(const char* name) {
    const std::string pattern = std::string("/tmp/") + name + ".XXXXXX";
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back(0);
    const char* made = mkdtemp(buffer.data());
    return made ? std::filesystem::path(made) : std::filesystem::path();
}
#endif
