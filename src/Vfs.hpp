#pragma once
// Виртуальная файловая система.
// В редакторе файлы читаются с диска. В собранной игре все ресурсы (scripts, scenes, textures, ui, fonts, project.cfg)
// лежат внутри самого exe: архив дописан в его конец, а в последних 24 байтах — «хвост» с адресом индекса.
//   [exe][файл 1][файл 2]...[индекс: u32 длина пути, путь, u64 смещение, u64 размер, ...][u64 смещение индекса][u64 размер индекса]["MEPACK01"]
#ifdef _WIN32
  #ifndef NOMINMAX
  #define NOMINMAX
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#elif defined(__APPLE__)
  #include <mach-o/dyld.h>
#endif
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <iterator>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <algorithm>

namespace vfs {
namespace fs = std::filesystem;
struct Entry { uint64_t off = 0, size = 0; };
struct State { bool packed = false; fs::path exe; std::unordered_map<std::string, Entry> idx; };
inline State& st() { static State s; return s; }
inline bool packed() { return st().packed; }

inline std::string norm(std::string p) {
    for (auto& c : p) if (c == '\\') c = '/';
    while (p.rfind("./", 0) == 0) p = p.substr(2);
    return p;
}
inline fs::path writablePath(const std::string& path0) {
    const std::string path = norm(path0);
    if (!st().packed) return fs::path(path);
    const fs::path relative = fs::path(path).lexically_normal();
    if (relative.is_absolute()) return {};
    for (const auto& part : relative)
        if (part == "..") return {};
    return st().exe.parent_path() / "user_data" / relative;
}
// Путь к исполняемому файлу, который сейчас запущен
inline fs::path selfPath() {
#ifdef _WIN32
    wchar_t b[32768]; DWORD n = GetModuleFileNameW(nullptr, b, (DWORD)(sizeof b / sizeof b[0]));
    return fs::path(std::wstring(b, n));
#elif defined(__APPLE__)
    char b[4096]; uint32_t sz = sizeof b;
    if (_NSGetExecutablePath(b, &sz) == 0) { std::error_code ec; return fs::weakly_canonical(b, ec); }
    return fs::path();
#else
    std::error_code ec; return fs::read_symlink("/proc/self/exe", ec);
#endif
}
// Если в конце exe есть архив ресурсов — подключаем его
inline bool mount(const fs::path& exe) {
    std::ifstream f(exe, std::ios::binary); if (!f) return false;
    f.seekg(0, std::ios::end); uint64_t sz = (uint64_t)f.tellg(); if (sz < 24) return false;
    char tr[24]; f.seekg((std::streamoff)(sz - 24)); f.read(tr, 24);
    if (std::memcmp(tr + 16, "MEPACK01", 8) != 0) return false;
    uint64_t io, is; std::memcpy(&io, tr, 8); std::memcpy(&is, tr + 8, 8);
    if (io + is + 24 > sz) return false;
    std::string idx((size_t)is, '\0'); f.seekg((std::streamoff)io); f.read(&idx[0], (std::streamsize)is);
    auto& s = st(); size_t p = 0;
    while (p + 4 <= idx.size()) {
        uint32_t len; std::memcpy(&len, &idx[p], 4); p += 4; if (p + len + 16 > idx.size()) break;
        std::string name(&idx[p], len); p += len; Entry e; std::memcpy(&e.off, &idx[p], 8); std::memcpy(&e.size, &idx[p + 8], 8); p += 16;
        s.idx[name] = e;
    }
    s.packed = true; s.exe = exe; return true;
}
inline bool read(const std::string& path0, std::string& out) {
    std::string path = norm(path0); auto& s = st();
    if (s.packed) {
        std::ifstream overrideFile(writablePath(path), std::ios::binary);
        if (overrideFile) {
            out.assign(std::istreambuf_iterator<char>(overrideFile), std::istreambuf_iterator<char>());
            return (bool)overrideFile || overrideFile.eof();
        }
        auto it = s.idx.find(path); if (it == s.idx.end()) return false;
        std::ifstream f(s.exe, std::ios::binary); if (!f) return false;
        f.seekg((std::streamoff)it->second.off); out.resize((size_t)it->second.size); f.read(&out[0], (std::streamsize)it->second.size);
        return (bool)f;
    }
    std::ifstream f(path, std::ios::binary); if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()); return true;
}
inline bool exists(const std::string& path) {
    auto& s = st();
    if (s.packed) {
        std::error_code ec;
        return fs::exists(writablePath(path), ec) || s.idx.count(norm(path)) > 0;
    }
    std::error_code ec; return fs::exists(path, ec);
}
// Файлы папки dir с расширением ext (например ".ui"): пути вида "dir/name.ext", по алфавиту
inline std::vector<std::string> list(const std::string& dir, const std::string& ext) {
    std::vector<std::string> v; auto& s = st(); std::string pre = norm(dir) + "/";
    if (s.packed) { for (auto& [k, e] : s.idx) if (k.rfind(pre, 0) == 0 && k.find('/', pre.size()) == std::string::npos && k.size() > ext.size() && k.compare(k.size() - ext.size(), ext.size(), ext) == 0) v.push_back(k); }
    else { std::error_code ec; if (fs::exists(dir, ec)) for (auto& p : fs::directory_iterator(dir, ec)) if (p.path().extension() == ext) v.push_back(pre + p.path().filename().generic_string()); }
    std::sort(v.begin(), v.end()); return v;
}
}
