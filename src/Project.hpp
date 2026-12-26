#pragma once
#include "Vfs.hpp"
#include <algorithm>
#include <sstream>
#include <cctype>
#include <cstdlib>

// Настройки проекта (project.cfg). В собранной игре читается из архива внутри exe.
struct Project {
    std::string name = "My Game", start = "scenes/main.scene", mainMenu = "main_menu", pauseMenu = "pause_menu";
    int width = 1280, height = 720; bool fullscreen = false, console = false;   // console: оставить окно консоли (Windows)
    float audioMasterVolume = 1.f, audioEnvironmentVolume = 1.f;
    float audioEffectsVolume = 1.f, audioMusicVolume = 1.f;

    void load() {
        std::string d; if (!vfs::read("project.cfg", d)) return;
        std::istringstream in(d); std::string line; bool first = true;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto p = line.find('=');
            if (p == std::string::npos) { if (first && !line.empty()) start = line; first = false; continue; }   // старый формат: одна строка = стартовая сцена
            first = false; std::string k = line.substr(0, p), v = line.substr(p + 1);
            if (k == "name") name = v; else if (k == "start") start = v; else if (k == "mainmenu") mainMenu = v; else if (k == "pausemenu") pauseMenu = v;
            else if (k == "width") width = std::max(320, std::atoi(v.c_str())); else if (k == "height") height = std::max(240, std::atoi(v.c_str()));
            else if (k == "fullscreen") fullscreen = v == "1"; else if (k == "console") console = v == "1";
            else if (k == "audio_master") audioMasterVolume = std::clamp((float)std::atof(v.c_str()), 0.f, 1.f);
            else if (k == "audio_environment") audioEnvironmentVolume = std::clamp((float)std::atof(v.c_str()), 0.f, 1.f);
            else if (k == "audio_effects") audioEffectsVolume = std::clamp((float)std::atof(v.c_str()), 0.f, 1.f);
            else if (k == "audio_music") audioMusicVolume = std::clamp((float)std::atof(v.c_str()), 0.f, 1.f);
        }
    }
    void save() const {
        std::ofstream f("project.cfg");
        f << "name=" << name << "\nstart=" << start << "\nmainmenu=" << mainMenu << "\npausemenu=" << pauseMenu << "\nwidth=" << width
          << "\nheight=" << height << "\nfullscreen=" << (int)fullscreen << "\nconsole=" << (int)console
          << "\naudio_master=" << audioMasterVolume << "\naudio_environment=" << audioEnvironmentVolume
          << "\naudio_effects=" << audioEffectsVolume << "\naudio_music=" << audioMusicVolume << "\n";
    }
};

namespace packer {
namespace fs = std::filesystem;

inline std::string safeName(std::string n) {
    for (auto& c : n) if (!(std::isalnum((unsigned char)c) || c == '-' || c == '_')) c = '_';
    return n.empty() ? "Game" : n;
}
// Windows: переключает exe из «консольного» в «оконное» приложение (без чёрного окна консоли)
inline void patchSubsystemGui(std::string& b) {
    if (b.size() < 0x40 || b[0] != 'M' || b[1] != 'Z') return;
    uint32_t pe; std::memcpy(&pe, &b[0x3C], 4);
    if ((size_t)pe + 24 + 70 > b.size() || std::memcmp(&b[pe], "PE\0\0", 4) != 0) return;
    uint16_t gui = 2; std::memcpy(&b[(size_t)pe + 24 + 68], &gui, 2);          // OptionalHeader.Subsystem = WINDOWS_GUI
}
template <class T> inline void put(std::string& s, T v) { s.append((const char*)&v, sizeof(T)); }

// Собирает одиночный exe: копия движка + все ресурсы проекта внутри. Возвращает true и путь/сообщение в msg.
inline bool buildGame(const Project& p, const fs::path& self, const fs::path& outDir, std::string& msg) {
    std::error_code ec; fs::create_directories(outDir, ec);
    std::string exe; { std::ifstream in(self, std::ios::binary); if (!in) { msg = "Cannot read engine executable: " + self.string(); return false; }
                       exe.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }
    if (!p.console) patchSubsystemGui(exe);
    std::string base = safeName(p.name); fs::path out = outDir / (base + self.extension().string());
    std::ofstream o(out, std::ios::binary | std::ios::trunc);
    if (!o) { msg = "Cannot write " + out.string() + " (is the game running?)"; return false; }
    o.write(exe.data(), (std::streamsize)exe.size());

    std::vector<std::string> files; uint64_t total = 0;
    for (const char* d : {"scripts", "scenes", "textures", "ui", "fonts", "audio"})
        if (fs::exists(d, ec)) for (auto& e : fs::recursive_directory_iterator(d, ec))
            if (e.is_regular_file() && e.path().filename().string()[0] != '.') files.push_back(vfs::norm(e.path().generic_string()));
    if (fs::exists("project.cfg", ec)) files.push_back("project.cfg");
    std::sort(files.begin(), files.end());

    std::string idx;
    for (auto& f : files) {
        std::string data; if (!vfs::read(f, data)) continue;
        uint64_t off = (uint64_t)o.tellp(); o.write(data.data(), (std::streamsize)data.size()); total += data.size();
        put<uint32_t>(idx, (uint32_t)f.size()); idx += f; put<uint64_t>(idx, off); put<uint64_t>(idx, data.size());
    }
    uint64_t io = (uint64_t)o.tellp(), is = idx.size();
    o.write(idx.data(), (std::streamsize)idx.size());
    o.write((const char*)&io, 8); o.write((const char*)&is, 8); o.write("MEPACK01", 8);
    o.close(); if (!o) { msg = "Write error while building"; return false; }
#ifndef _WIN32
    fs::permissions(out, fs::perms::owner_all | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
#endif
    // удобные запускалки сервера
    std::string fn = out.filename().string();
    std::ofstream((outDir / (base + "_server.bat")).string()) << "@echo off\r\n\"%~dp0" << fn << "\" --server\r\n";
    std::ofstream((outDir / (base + "_server.sh")).string()) << "#!/bin/sh\ncd \"$(dirname \"$0\")\"\n./" << fn << " --server\n";
    char b[64]; std::snprintf(b, sizeof b, "%.1f MB", (exe.size() + total) / 1048576.0);
    msg = "Built " + out.string() + "  (" + std::to_string(files.size()) + " files inside, " + b + ")"; return true;
}
}
