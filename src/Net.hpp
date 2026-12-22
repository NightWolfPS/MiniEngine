#pragma once
#include <enet/enet.h>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <type_traits>
#include <utility>
#include <unordered_set>
#include "Scene.hpp"

// Модель: авторитетный сервер. Клиент шлёт только ввод, сервер считает физику и Lua, рассылает снимки сцены.
// Типы пакетов: 1 = ввод (клиент->сервер), 2 = снимок мира (сервер->клиенты), 3 = твой entity id (reliable).
struct Buf {
    std::vector<uint8_t> d;
    size_t r = 0;
    bool ok = true;

    template <class T> void put(const T& v) {
        static_assert(std::is_trivially_copyable<T>::value, "packet fields must be trivially copyable");
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        d.insert(d.end(), p, p + sizeof(T));
    }
    template <class T> T get() {
        static_assert(std::is_trivially_copyable<T>::value, "packet fields must be trivially copyable");
        T value{};
        if (!ok || r > d.size() || sizeof(T) > d.size() - r) { ok = false; return value; }
        std::memcpy(&value, d.data() + r, sizeof(T));
        r += sizeof(T);
        return value;
    }
    void str(const std::string& value) {
        const size_t n = std::min<size_t>(value.size(), 255);
        put<uint8_t>((uint8_t)n);
        d.insert(d.end(), value.begin(), value.begin() + n);
    }
    std::string getstr() {
        const size_t n = get<uint8_t>();
        if (!ok || r > d.size() || n > d.size() - r) { ok = false; return {}; }
        std::string value((const char*)d.data() + r, n);
        r += n;
        return value;
    }
    bool finished() const { return ok && r == d.size(); }
};

inline bool validInput(const Input& input) {
    return std::isfinite(input.fx) && std::isfinite(input.fz) &&
           std::isfinite(input.yaw) && std::isfinite(input.pitch) &&
           std::abs(input.fx) <= 1.f && std::abs(input.fz) <= 1.f &&
           std::abs(input.yaw) <= 1000000.f && std::abs(input.pitch) <= 1000000.f;
}

inline ENetPacket* pktInput(const Input& i) {
    Buf b; b.put<uint8_t>(1); b.put(i.fx); b.put(i.fz); b.put(i.yaw); b.put(i.pitch); b.put<uint8_t>(i.jump); b.put<uint8_t>(i.fire);
    return enet_packet_create(b.d.data(), b.d.size(), 0);
}
inline bool readInput(Buf& b, Input& input) {
    input.fx = b.get<float>();
    input.fz = b.get<float>();
    input.yaw = b.get<float>();
    input.pitch = b.get<float>();
    const uint8_t jump = b.get<uint8_t>();
    const uint8_t fire = b.get<uint8_t>();
    if (!b.finished() || jump > 1 || fire > 1) return false;
    input.jump = jump != 0;
    input.fire = fire != 0;
    return validInput(input);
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
inline bool finiteVec3(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool readSnapshot(Scene& scene, Buf& b) {
    Scene next = scene; // не меняем активную сцену, пока весь пакет не прошёл проверку
    next.ambient = b.get<glm::vec3>();
    next.sun = b.get<float>();
    next.sunYaw = b.get<float>();
    next.sunPitch = b.get<float>();
    const uint8_t shadows = b.get<uint8_t>();
    next.shadowRes = b.get<uint16_t>();
    next.shadowDist = b.get<float>();
    const uint8_t isolation = b.get<uint8_t>();
    next.roomAmbient = b.get<float>();
    const uint16_t count = b.get<uint16_t>();
    if (!b.ok || shadows > 1 || isolation > 1 ||
        !finiteVec3(next.ambient) || !std::isfinite(next.sun) ||
        !std::isfinite(next.sunYaw) || !std::isfinite(next.sunPitch) ||
        !std::isfinite(next.shadowDist) || !std::isfinite(next.roomAmbient))
        return false;
    next.shadows = shadows != 0;
    next.lightIsolation = isolation != 0;

    std::unordered_set<int> seen;
    seen.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        const int id = b.get<int32_t>();
        if (!b.ok || id <= 0 || !seen.insert(id).second) return false;
        const bool isNew = !next.ents.count(id);
        Entity& e = next.ents[id];
        e.id = id;
        if (isNew) {
            auto mt = next.mats.find(id); if (mt != next.mats.end()) e.faces = mt->second;
            auto jt = next.imats.find(id); if (jt != next.imats.end()) e.innerFaces = jt->second;
        }
        e.parent = b.get<int32_t>();
        e.type = b.getstr();
        e.mesh = b.getstr();
        e.sides = b.get<uint8_t>();
        e.rings = b.get<uint8_t>();
        e.inner = b.get<float>();
        const uint8_t smooth = b.get<uint8_t>();
        e.pos = b.get<glm::vec3>();
        e.rot = b.get<glm::vec3>();
        e.scale = b.get<glm::vec3>();
        e.color = b.get<glm::vec3>();
        e.intensity = b.get<float>();
        e.range = b.get<float>();
        const uint8_t shadow = b.get<uint8_t>();
        const uint8_t room = b.get<uint8_t>();
        e.wall = b.get<float>();
        const uint8_t stitch = b.get<uint8_t>();
        e.innerColor = b.get<glm::vec3>();
        const uint8_t body = b.get<uint8_t>();

        if (!b.ok || (e.type != "mesh" && e.type != "light") ||
            smooth > 1 || shadow > 1 || room > 1 || stitch > 1 || body > 1 ||
            !finiteVec3(e.pos) || !finiteVec3(e.rot) || !finiteVec3(e.scale) ||
            !finiteVec3(e.color) || !finiteVec3(e.innerColor) ||
            !std::isfinite(e.inner) || !std::isfinite(e.intensity) ||
            !std::isfinite(e.range) || !std::isfinite(e.wall) ||
            e.sides < 3 || e.rings < 2)
            return false;

        e.smooth = smooth != 0;
        e.shadow = shadow != 0;
        e.room = room != 0;
        e.stitch = stitch != 0;
        e.body = body != 0;
    }
    if (!b.finished()) return false;

    for (auto it = next.ents.begin(); it != next.ents.end();)
        it = seen.count(it->first) ? std::next(it) : next.ents.erase(it);
    next.validateHierarchy();
    scene = std::move(next);
    return true;
}

// ---- Материалы (слои текстур): отправляются надёжно при входе игрока и после смены сцены (тип пакета 4) ----
inline void putFaces(Buf& b, const Faces& f) {
    for (auto& fl : f) {
        b.put<uint8_t>((uint8_t)fl.size());
        for (auto& l : fl) { b.str(l.tex); b.put(l.tint); b.put(l.scale); b.put(l.offset); b.put(l.opacity); b.put<uint8_t>((uint8_t)l.mode); b.put<uint8_t>(l.world); }
    }
}
inline Faces getFaces(Buf& b) {
    Faces faces;
    for (auto& face : faces) {
        const uint8_t count = b.get<uint8_t>();
        if (!b.ok || count > 4) { b.ok = false; return {}; }
        for (uint8_t i = 0; i < count; ++i) {
            Layer layer;
            layer.tex = b.getstr();
            layer.tint = b.get<glm::vec3>();
            layer.scale = b.get<glm::vec2>();
            layer.offset = b.get<glm::vec2>();
            layer.opacity = b.get<float>();
            layer.mode = b.get<uint8_t>();
            const uint8_t world = b.get<uint8_t>();
            if (!b.ok || world > 1 || layer.mode > 2 ||
                !finiteVec3(layer.tint) ||
                !std::isfinite(layer.scale.x) || !std::isfinite(layer.scale.y) ||
                !std::isfinite(layer.offset.x) || !std::isfinite(layer.offset.y) ||
                !std::isfinite(layer.opacity)) {
                b.ok = false;
                return {};
            }
            layer.world = world != 0;
            face.push_back(std::move(layer));
        }
    }
    return faces;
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
inline bool readMaterials(Scene& scene, Buf& b) {
    Scene next = scene;
    next.mats.clear();
    next.imats.clear();
    const uint16_t count = b.get<uint16_t>();
    if (!b.ok || count > 4096) return false;
    for (uint16_t i = 0; i < count; ++i) {
        const int id = b.get<int32_t>();
        if (!b.ok || id <= 0 || next.mats.count(id)) return false;
        Faces outer = getFaces(b);
        Faces inner = getFaces(b);
        if (!b.ok) return false;
        next.mats.emplace(id, std::move(outer));
        next.imats.emplace(id, std::move(inner));
    }
    if (!b.finished()) return false;
    for (auto& [id, entity] : next.ents) {
        auto outer = next.mats.find(id);
        entity.faces = outer != next.mats.end() ? outer->second : Faces{};
        auto inner = next.imats.find(id);
        entity.innerFaces = inner != next.imats.end() ? inner->second : Faces{};
    }
    scene = std::move(next);
    return true;
}
