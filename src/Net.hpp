#pragma once
#include <enet/enet.h>
#include <cstring>
#include <cstdint>
#include <unordered_set>
#include "Scene.hpp"

// Модель: авторитетный сервер. Клиент шлёт только ввод, сервер считает физику и Lua, рассылает снимки сцены.
// Типы пакетов: 1 = ввод (клиент->сервер), 2 = снимок мира (сервер->клиенты), 3 = твой entity id (reliable).
struct Buf {
    std::vector<uint8_t> d; size_t r = 0;
    template <class T> void put(const T& v) { auto p = (const uint8_t*)&v; d.insert(d.end(), p, p + sizeof(T)); }
    template <class T> T get() { T v{}; if (r + sizeof(T) <= d.size()) { std::memcpy(&v, &d[r], sizeof(T)); r += sizeof(T); } return v; }
    void str(const std::string& s) { put<uint8_t>((uint8_t)s.size()); d.insert(d.end(), s.begin(), s.end()); }
    std::string getstr() { size_t n = get<uint8_t>(); if (r + n > d.size()) return ""; std::string s((const char*)&d[r], n); r += n; return s; }
};

inline ENetPacket* pktInput(const Input& i) {
    Buf b; b.put<uint8_t>(1); b.put(i.fx); b.put(i.fz); b.put(i.yaw); b.put(i.pitch); b.put<uint8_t>(i.jump); b.put<uint8_t>(i.fire);
    return enet_packet_create(b.d.data(), b.d.size(), 0);
}
inline Input readInput(Buf& b) {
    Input i; i.fx = b.get<float>(); i.fz = b.get<float>(); i.yaw = b.get<float>(); i.pitch = b.get<float>();
    i.jump = b.get<uint8_t>(); i.fire = b.get<uint8_t>(); return i;
}
inline ENetPacket* pktSnapshot(Scene& s) {   // spawn/trigger клиентам не нужны — не отправляем
    Buf b; b.put<uint8_t>(2); b.put(s.ambient); b.put(s.sun);
    b.put(s.sunYaw); b.put(s.sunPitch); b.put<uint8_t>(s.shadows); b.put<uint16_t>((uint16_t)s.shadowRes); b.put(s.shadowDist);
    b.put<uint8_t>(s.lightIsolation); b.put(s.roomAmbient);
    uint16_t n = 0; for (auto& [k, e] : s.ents) if (e.type == "mesh" || e.type == "light") n++;
    b.put<uint16_t>(n);
    for (auto& [k, e] : s.ents) {
        if (e.type != "mesh" && e.type != "light") continue;
        b.put<int32_t>(e.id); b.put<int32_t>(e.parent); b.str(e.type); b.str(e.mesh);
        b.put<uint8_t>((uint8_t)e.sides); b.put<uint8_t>((uint8_t)e.rings); b.put(e.inner); b.put<uint8_t>(e.smooth);
        b.put(e.pos); b.put(e.rot); b.put(e.scale); b.put(e.color); b.put(e.intensity); b.put(e.range); b.put<uint8_t>(e.shadow);
        b.put<uint8_t>(e.room); b.put(e.wall); b.put<uint8_t>(e.stitch); b.put(e.innerColor); b.put<uint8_t>(e.body);
    }
    return enet_packet_create(b.d.data(), b.d.size(), 0);
}
inline void readSnapshot(Scene& s, Buf& b) {
    s.ambient = b.get<glm::vec3>(); s.sun = b.get<float>();
    s.sunYaw = b.get<float>(); s.sunPitch = b.get<float>(); s.shadows = b.get<uint8_t>(); s.shadowRes = b.get<uint16_t>(); s.shadowDist = b.get<float>();
    s.lightIsolation = b.get<uint8_t>(); s.roomAmbient = b.get<float>();
    int n = b.get<uint16_t>(); std::unordered_set<int> seen;
    for (int i = 0; i < n; i++) {
        int id = b.get<int32_t>(); bool isNew = !s.ents.count(id); Entity& e = s.ents[id]; e.id = id;
        if (isNew) { auto mt = s.mats.find(id); if (mt != s.mats.end()) e.faces = mt->second; auto jt = s.imats.find(id); if (jt != s.imats.end()) e.innerFaces = jt->second; } e.parent = b.get<int32_t>(); e.type = b.getstr(); e.mesh = b.getstr();
        e.sides = b.get<uint8_t>(); e.rings = b.get<uint8_t>(); e.inner = b.get<float>(); e.smooth = b.get<uint8_t>();
        e.pos = b.get<glm::vec3>(); e.rot = b.get<glm::vec3>(); e.scale = b.get<glm::vec3>(); e.color = b.get<glm::vec3>();
        e.intensity = b.get<float>(); e.range = b.get<float>(); e.shadow = b.get<uint8_t>();
        e.room = b.get<uint8_t>(); e.wall = b.get<float>(); e.stitch = b.get<uint8_t>(); e.innerColor = b.get<glm::vec3>(); e.body = b.get<uint8_t>();
        seen.insert(id);
    }
    for (auto it = s.ents.begin(); it != s.ents.end();) it = seen.count(it->first) ? std::next(it) : s.ents.erase(it);
}

// ---- Материалы (слои текстур): отправляются надёжно при входе игрока и после смены сцены (тип пакета 4) ----
inline void putFaces(Buf& b, const Faces& f) {
    for (auto& fl : f) {
        b.put<uint8_t>((uint8_t)fl.size());
        for (auto& l : fl) { b.str(l.tex); b.put(l.tint); b.put(l.scale); b.put(l.offset); b.put(l.opacity); b.put<uint8_t>((uint8_t)l.mode); b.put<uint8_t>(l.world); }
    }
}
inline Faces getFaces(Buf& b) {
    Faces f;
    for (auto& fl : f) {
        int n = b.get<uint8_t>();
        for (int i = 0; i < n; i++) {
            Layer l; l.tex = b.getstr(); l.tint = b.get<glm::vec3>(); l.scale = b.get<glm::vec2>(); l.offset = b.get<glm::vec2>();
            l.opacity = b.get<float>(); l.mode = b.get<uint8_t>(); l.world = b.get<uint8_t>(); fl.push_back(l);
        }
    }
    return f;
}
inline ENetPacket* pktMaterials(Scene& s) {
    Buf b; b.put<uint8_t>(4); uint16_t n = 0;
    for (auto& [k, e] : s.ents) { bool any = false; for (auto& f : e.faces) if (!f.empty()) any = true; for (auto& f : e.innerFaces) if (!f.empty()) any = true; if (any) n++; }
    b.put<uint16_t>(n);
    for (auto& [k, e] : s.ents) {
        bool any = false; for (auto& f : e.faces) if (!f.empty()) any = true; for (auto& f : e.innerFaces) if (!f.empty()) any = true;
        if (any) { b.put<int32_t>(e.id); putFaces(b, e.faces); putFaces(b, e.innerFaces); }
    }
    return enet_packet_create(b.d.data(), b.d.size(), ENET_PACKET_FLAG_RELIABLE);
}
inline void readMaterials(Scene& s, Buf& b) {
    s.mats.clear(); s.imats.clear(); int n = b.get<uint16_t>();
    for (int i = 0; i < n; i++) { int id = b.get<int32_t>(); s.mats[id] = getFaces(b); s.imats[id] = getFaces(b); }
    for (auto& [id, e] : s.ents) { auto it = s.mats.find(id); e.faces = it != s.mats.end() ? it->second : Faces{}; auto jt = s.imats.find(id); e.innerFaces = jt != s.imats.end() ? jt->second : Faces{}; }
}
