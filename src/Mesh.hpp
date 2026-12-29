#pragma once
#include "Scene.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// Процедурные меши: cube(призма/цилиндр) / cone(пирамида/конус) / sphere / torus.
// Геометрия строится в «единичном» пространстве (габарит ~ [-0.5, 0.5]) и масштабируется Scale объекта.
// Для каждой формы материалы разбиты на слоты (0..5), см. slotsOf().
struct MeshData {
    std::string key;
    std::vector<float> v;                     // вершины: pos(3) normal(3) uv(2); каждые 3 вершины = треугольник
    int first[6] = {0, 0, 0, 0, 0, 0}, count[6] = {0, 0, 0, 0, 0, 0};   // диапазон вершин каждого слота
    glm::vec3 wU[6], wV[6];                   // размер грани в метрах = dot(abs(scale), wU/wV) (для "Tile per meter")
    std::vector<glm::vec3> hull;              // вершины для коллайдера
    float bound = 0.9f;                       // радиус описанной сферы (единичное пространство)
    bool box = false;                         // обычный куб (sides = 4) -> быстрый коллайдер-коробка
    bool ellipsoid = false;                   // сфера -> аналитический коллайдер-эллипсоид
};

inline bool isBoxShape(const Entity& e) { return e.mesh != "sphere" && e.mesh != "cone" && e.mesh != "torus" && !(e.mesh == "cube" && e.sides != 4); }

// Какие слоты материала есть у формы: (индекс слота, название)
inline std::vector<std::pair<int, const char*>> slotsOf(const Entity& e) {
    if (e.mesh == "sphere") return {{0, "Surface"}};
    if (e.mesh == "torus")  return {{0, "Surface"}};
    if (e.mesh == "cone")   return {{0, "Sides (all)"}, {3, "Base"}};
    if (e.mesh == "cube" && e.sides != 4) return {{0, "Sides (all)"}, {2, "Top"}, {3, "Bottom"}};
    return {{0, "+X (right)"}, {1, "-X (left)"}, {2, "+Y (top)"}, {3, "-Y (bottom)"}, {4, "+Z (back)"}, {5, "-Z (front)"}};
}

namespace meshgen {
struct Vtx { glm::vec3 p, n; glm::vec2 uv; };
struct Builder {
    std::vector<float> slot[6]; bool flat = true;
    void tri(int sl, Vtx a, Vtx b, Vtx c, glm::vec3 outFrom = glm::vec3(0)) {
        if (flat) {
            glm::vec3 fn = glm::cross(b.p - a.p, c.p - a.p); float l = glm::length(fn);
            if (l > 1e-9f) { fn /= l; if (glm::dot(fn, (a.p + b.p + c.p) / 3.f - outFrom) < 0) fn = -fn; a.n = b.n = c.n = fn; }
        }
        for (Vtx* q : {&a, &b, &c}) slot[sl].insert(slot[sl].end(), {q->p.x, q->p.y, q->p.z, q->n.x, q->n.y, q->n.z, q->uv.x, q->uv.y});
    }
};
}

inline MeshData buildMesh(const Entity& e) {
    using namespace meshgen;
    MeshData m; Builder B; B.flat = !e.smooth;
    const float PI = 3.14159265358979f;
    int N = std::max(3, std::min(64, e.sides)), M = std::max(2, std::min(32, e.rings));
    for (int i = 0; i < 6; i++) { m.wU[i] = glm::vec3(1, 0, 0); m.wV[i] = glm::vec3(0, 1, 0); }

    if (e.mesh == "sphere") {
        B.flat = !e.smooth;
        auto P = [&](int i, int j) {   // полюса и шов считаются точно (индексы по модулю): сетка замкнута без микро-щелей
            if (i <= 0) return glm::vec3(0, 0.5f, 0); if (i >= M) return glm::vec3(0, -0.5f, 0);
            float th = PI * i / M, ph = 2 * PI * (j % N) / N; return glm::vec3(0.5f * std::sin(th) * std::sin(ph), 0.5f * std::cos(th), 0.5f * std::sin(th) * std::cos(ph)); };
        auto V = [&](int i, int j, float uOff = 0) { glm::vec3 p = P(i, j); return Vtx{p, glm::normalize(p), {(j + uOff) / (float)N, i / (float)M}}; };
        for (int i = 0; i < M; i++) for (int j = 0; j < N; j++) {
            if (i == 0) B.tri(0, V(0, j, 0.5f), V(1, j), V(1, j + 1));
            else if (i == M - 1) B.tri(0, V(i, j), V(M, j, 0.5f), V(i, j + 1));
            else { B.tri(0, V(i, j), V(i + 1, j), V(i + 1, j + 1)); B.tri(0, V(i, j), V(i + 1, j + 1), V(i, j + 1)); }
        }
        m.ellipsoid = true; m.wU[0] = glm::vec3(PI / 2, 0, PI / 2); m.wV[0] = glm::vec3(0, PI / 2, 0);
    }
    else if (e.mesh == "torus") {
        float r = 0.5f * std::max(0.05f, std::min(0.95f, e.inner)), R = e.ringR > 0 ? e.ringR : 0.5f - r;
        auto P = [&](int i, int j, glm::vec3& n) {
            float u = 2 * PI * (i % N) / N, v = 2 * PI * (j % M) / M;
            n = glm::vec3(std::cos(v) * std::sin(u), std::sin(v), std::cos(v) * std::cos(u));
            return glm::vec3((R + r * std::cos(v)) * std::sin(u), r * std::sin(v), (R + r * std::cos(v)) * std::cos(u));
        };
        auto V = [&](int i, int j) { glm::vec3 n; glm::vec3 p = P(i, j, n); return Vtx{p, n, {i / (float)N, j / (float)M}}; };
        for (int i = 0; i < N; i++) for (int j = 0; j < M; j++) {
            float um = 2 * PI * (i + 0.5f) / N; glm::vec3 c(R * std::sin(um), 0, R * std::cos(um));   // центр трубки — для ориентации плоских нормалей
            B.tri(0, V(i, j), V(i + 1, j), V(i + 1, j + 1), c); B.tri(0, V(i, j), V(i + 1, j + 1), V(i, j + 1), c);
        }
        m.wU[0] = glm::vec3(PI * R, 0, PI * R); m.wV[0] = glm::vec3(0, 2 * PI * r, 0);
    }
    else if (e.mesh == "cone") {
        float rc = 0.5f / std::cos(PI / N), k = rc * std::sin(PI / N); glm::vec3 apex(0, 0.5f, 0);
        auto Pb = [&](float ph) { return glm::vec3(rc * std::sin(ph), -0.5f, rc * std::cos(ph)); };
        auto Nrm = [&](float ph) { return glm::normalize(glm::vec3(std::sin(ph), rc, std::cos(ph))); };
        for (int f = 0; f < N; f++) {
            float pc = 2 * PI * f / N, a = 2 * PI * (f % N) / N - PI / N, b = 2 * PI * ((f + 1) % N) / N - PI / N;
            if (e.smooth) B.tri(0, Vtx{apex, Nrm(pc), {(f + 0.5f) / N, 0}}, Vtx{Pb(a), Nrm(a), {f / (float)N, 1}}, Vtx{Pb(b), Nrm(b), {(f + 1) / (float)N, 1}});
            else B.tri(0, Vtx{apex, {}, {0.5f, 0}}, Vtx{Pb(a), {}, {0, 1}}, Vtx{Pb(b), {}, {1, 1}});
            B.tri(3, Vtx{glm::vec3(0, -0.5f, 0), {0, -1, 0}, {0.5f, 0.5f}}, Vtx{Pb(a), {0, -1, 0}, {Pb(a).x + 0.5f, 0.5f - Pb(a).z}}, Vtx{Pb(b), {0, -1, 0}, {Pb(b).x + 0.5f, 0.5f - Pb(b).z}});
        }
        m.hull.push_back(apex); for (int f = 0; f < N; f++) m.hull.push_back(Pb(2 * PI * f / N - PI / N));
        float kk = e.smooth ? N * k : k; m.wU[0] = glm::vec3(kk, 0, kk); m.wU[3] = glm::vec3(1, 0, 0); m.wV[3] = glm::vec3(0, 0, 1);
    }
    else if (e.mesh == "cube" && e.sides != 4) {   // призма / цилиндр
        float rc = 0.5f / std::cos(PI / N), k = rc * std::sin(PI / N);
        auto P = [&](float ph, float y) { return glm::vec3(rc * std::sin(ph), y, rc * std::cos(ph)); };
        auto Nrm = [&](float ph) { return glm::vec3(std::sin(ph), 0, std::cos(ph)); };
        for (int f = 0; f < N; f++) {
            float pc = 2 * PI * f / N, a = 2 * PI * (f % N) / N - PI / N, b = 2 * PI * ((f + 1) % N) / N - PI / N;
            float ua = e.smooth ? f / (float)N : 0.f, ub = e.smooth ? (f + 1) / (float)N : 1.f;
            Vtx at{P(a, .5f), Nrm(a), {ua, 0}}, bt{P(b, .5f), Nrm(b), {ub, 0}}, bb{P(b, -.5f), Nrm(b), {ub, 1}}, ab{P(a, -.5f), Nrm(a), {ua, 1}};
            B.tri(0, at, bt, bb); B.tri(0, at, bb, ab);
            B.tri(2, Vtx{glm::vec3(0, .5f, 0), {0, 1, 0}, {.5f, .5f}}, Vtx{at.p, {0, 1, 0}, {at.p.x + .5f, at.p.z + .5f}}, Vtx{bt.p, {0, 1, 0}, {bt.p.x + .5f, bt.p.z + .5f}});
            B.tri(3, Vtx{glm::vec3(0, -.5f, 0), {0, -1, 0}, {.5f, .5f}}, Vtx{ab.p, {0, -1, 0}, {ab.p.x + .5f, .5f - ab.p.z}}, Vtx{bb.p, {0, -1, 0}, {bb.p.x + .5f, .5f - bb.p.z}});
            m.hull.push_back(at.p); m.hull.push_back(ab.p);
        }
        float kk = e.smooth ? N * k : k; m.wU[0] = glm::vec3(kk, 0, kk);
        m.wU[2] = m.wU[3] = glm::vec3(1, 0, 0); m.wV[2] = m.wV[3] = glm::vec3(0, 0, 1);
    }
    else {   // обычный куб: 6 граней
        m.box = true; B.flat = false;
        glm::vec3 Nn[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        glm::vec2 uv[4] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        for (int f = 0; f < 6; f++) {
            glm::vec3 n = Nn[f];
            glm::vec3 U = std::abs(n.y) > 0.5f ? glm::vec3(0, 0, n.y > 0 ? -1.f : 1.f) : glm::vec3(0, 1, 0);
            glm::vec3 R = glm::cross(U, n); m.wU[f] = glm::abs(R); m.wV[f] = glm::abs(U);
            glm::vec3 c[4] = {n*.5f - R*.5f - U*.5f, n*.5f + R*.5f - U*.5f, n*.5f + R*.5f + U*.5f, n*.5f - R*.5f + U*.5f};
            B.tri(f, Vtx{c[0], n, uv[0]}, Vtx{c[1], n, uv[1]}, Vtx{c[2], n, uv[2]});
            B.tri(f, Vtx{c[0], n, uv[0]}, Vtx{c[2], n, uv[2]}, Vtx{c[3], n, uv[3]});
        }
        for (int x = -1; x <= 1; x += 2) for (int y = -1; y <= 1; y += 2) for (int z = -1; z <= 1; z += 2) m.hull.push_back(glm::vec3(x, y, z) * 0.5f);
    }
    // склеиваем слоты в один массив
    for (int i = 0; i < 6; i++) { m.first[i] = (int)m.v.size() / 8; m.count[i] = (int)B.slot[i].size() / 8; m.v.insert(m.v.end(), B.slot[i].begin(), B.slot[i].end()); }
    float bd = 0.f; for (size_t i = 0; i + 2 < m.v.size(); i += 8) bd = std::max(bd, glm::length(glm::vec3(m.v[i], m.v[i + 1], m.v[i + 2])));
    m.bound = bd;
    if (m.hull.empty()) {   // уникальные вершины меша (для выпуклой оболочки коллайдера)
        std::map<std::tuple<int, int, int>, int> seen;
        for (size_t i = 0; i + 2 < m.v.size(); i += 8) {
            glm::vec3 p(m.v[i], m.v[i + 1], m.v[i + 2]);
            if (seen.emplace(std::make_tuple((int)std::lround(p.x * 10000), (int)std::lround(p.y * 10000), (int)std::lround(p.z * 10000)), 1).second) m.hull.push_back(p);
        }
    }
    return m;
}

// CPU-side procedural mesh cache. Entries are only evicted at the end of a render
// frame, after renderer/physics call sites have finished using getMesh() references.
struct MeshCache {
    struct Entry {
        MeshData data;
        std::uint64_t lastUsedFrame = 0;
    };

    std::map<std::string, Entry> entries;
    std::uint64_t frame = 0;
    std::size_t maxEntries = 512;
    std::uint64_t unusedFrameLimit = 600;

    void beginFrame() { ++frame; }

    const MeshData& get(const Entity& e) {
        int N = std::max(3, std::min(64, e.sides));
        int M = std::max(2, std::min(32, e.rings));
        char key[160];
        std::snprintf(key, sizeof key, "%s|%d|%d|%.4f|%d|%.4f",
                      e.mesh.c_str(), N, M, e.inner, (int)e.smooth, e.ringR);

        auto it = entries.find(key);
        if (it == entries.end()) {
            MeshData data = buildMesh(e);
            data.key = key;
            Entry entry;
            entry.data = std::move(data);
            entry.lastUsedFrame = frame;
            it = entries.emplace(key, std::move(entry)).first;
        } else {
            it->second.lastUsedFrame = frame;
        }
        return it->second.data;
    }

    void collectUnused() {
        if (entries.empty()) return;
        if (entries.size() <= maxEntries && frame % 120 != 0) return;

        std::vector<std::pair<std::uint64_t, std::string>> candidates;
        candidates.reserve(entries.size());
        const bool overCapacity = entries.size() > maxEntries;
        for (const auto& [key, entry] : entries) {
            if (entry.lastUsedFrame == frame) continue;
            const std::uint64_t age = frame >= entry.lastUsedFrame ? frame - entry.lastUsedFrame : 0;
            if (age > unusedFrameLimit || overCapacity)
                candidates.emplace_back(entry.lastUsedFrame, key);
        }

        std::sort(candidates.begin(), candidates.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        for (const auto& candidate : candidates) {
            if (entries.size() <= maxEntries &&
                frame - entries.at(candidate.second).lastUsedFrame <= unusedFrameLimit)
                break;
            entries.erase(candidate.second);
        }
    }

    void clear() { entries.clear(); }
};

inline MeshCache& proceduralMeshCache() {
    static MeshCache cache;
    return cache;
}

inline void beginMeshCacheFrame() { proceduralMeshCache().beginFrame(); }
inline void collectMeshCache() { proceduralMeshCache().collectUnused(); }
inline void clearMeshCache() { proceduralMeshCache().clear(); }

inline const MeshData& getMesh(const Entity& e) {
    return proceduralMeshCache().get(e);
}
