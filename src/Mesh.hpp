#pragma once
#include "Scene.hpp"
#include <map>
#include <tuple>
#include <cmath>
#include <cstdint>
#include <cstring>

// Процедурные меши: cube(призма/цилиндр) / cone(пирамида/конус) / sphere / torus.
// Геометрия строится в «единичном» пространстве (габарит ~ [-0.5, 0.5]) и масштабируется Scale объекта.
// Для каждой формы материалы разбиты на слоты (0..5), см. slotsOf().
// Groups triangles into connected coplanar polygon surfaces.
// Triangles must use the standard 8-float vertex layout.
inline std::vector<int> groupCoplanarTriangleSurfaces(const std::vector<float>& vertices) {
    const size_t triangleCount = vertices.size() / 24;
    std::vector<int> result(triangleCount, -1);
    if (!triangleCount) return result;

    // A surface is a geometric plane, not merely a pair of triangles sharing
    // an identical edge. This also joins CSG triangulations, T-junctions and
    // disconnected coplanar patches into one selectable/material surface.
    using PlaneKey = std::tuple<int64_t, int64_t, int64_t, int64_t>;
    constexpr double normalScale = 1000.0;
    constexpr double distanceScale = 10000.0;
    constexpr float planeTolerance = 1e-4f;
    constexpr float normalDotTolerance = 0.9995f;

    struct Plane {
        glm::vec3 normal{0.f};
        float distance = 0.f;
        bool valid = false;
    };
    std::vector<Plane> planes(triangleCount);
    std::map<PlaneKey, std::vector<size_t>> buckets;

    auto keyFor = [&](const glm::vec3& n, float d) -> PlaneKey {
        return {
            (int64_t)std::llround(n.x * normalScale),
            (int64_t)std::llround(n.y * normalScale),
            (int64_t)std::llround(n.z * normalScale),
            (int64_t)std::llround(d * distanceScale)
        };
    };

    std::vector<size_t> parent(triangleCount);
    for (size_t i = 0; i < triangleCount; ++i) parent[i] = i;
    auto findRoot = [&](size_t x) {
        size_t root = x;
        while (parent[root] != root) root = parent[root];
        while (parent[x] != x) {
            size_t next = parent[x];
            parent[x] = root;
            x = next;
        }
        return root;
    };

    for (size_t tri = 0; tri < triangleCount; ++tri) {
        const size_t i = tri * 24;
        const glm::vec3 a(vertices[i], vertices[i + 1], vertices[i + 2]);
        const glm::vec3 b(vertices[i + 8], vertices[i + 9], vertices[i + 10]);
        const glm::vec3 c(vertices[i + 16], vertices[i + 17], vertices[i + 18]);
        glm::vec3 n = glm::cross(b - a, c - a);
        const float len = glm::length(n);
        if (!std::isfinite(len) || len <= 1e-8f) continue;
        n /= len;

        // Canonicalize the normal so opposite triangle winding has one plane key.
        if (n.x < -1e-7f || (std::abs(n.x) <= 1e-7f &&
            (n.y < -1e-7f || (std::abs(n.y) <= 1e-7f && n.z < 0.f))))
            n = -n;
        const float d = glm::dot(n, a);
        planes[tri] = {n, d, true};
        const PlaneKey key = keyFor(n, d);

        // Check adjacent quantization buckets too, avoiding splits exactly at
        // a rounding boundary while keeping the grouping near O(n log n).
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dd = -1; dd <= 1; ++dd) {
                        PlaneKey candidate{
                            std::get<0>(key) + dx, std::get<1>(key) + dy,
                            std::get<2>(key) + dz, std::get<3>(key) + dd
                        };
                        auto found = buckets.find(candidate);
                        if (found == buckets.end()) continue;
                        for (size_t other : found->second) {
                            const Plane& p = planes[other];
                            if (!p.valid || glm::dot(n, p.normal) < normalDotTolerance ||
                                std::abs(d - p.distance) > planeTolerance) continue;
                            size_t aRoot = findRoot(tri), bRoot = findRoot(other);
                            if (aRoot != bRoot) parent[bRoot] = aRoot;
                        }
                    }
        buckets[key].push_back(tri);
    }

    std::map<size_t, int> ids;
    int nextId = 0;
    for (size_t tri = 0; tri < triangleCount; ++tri) {
        const size_t root = findRoot(tri);
        auto inserted = ids.emplace(root, nextId);
        if (inserted.second) ++nextId;
        result[tri] = inserted.first->second;
    }
    return result;
}

struct MeshData {
    std::string key;
    std::vector<float> v;                     // вершины: pos(3) normal(3) uv(2); каждые 3 вершины = треугольник
    int first[6] = {0, 0, 0, 0, 0, 0}, count[6] = {0, 0, 0, 0, 0, 0};   // диапазон вершин каждого слота
    std::vector<int> triangleSurface;           // surface id for each triangle, in vertex-array order
    glm::vec3 wU[6], wV[6];                   // размер грани в метрах = dot(abs(scale), wU/wV) (для "Tile per meter")
    std::vector<glm::vec3> hull;              // вершины для коллайдера
    float bound = 0.9f;                       // радиус описанной сферы (единичное пространство)
    bool box = false;                         // обычный куб (sides = 4) -> быстрый коллайдер-коробка
    bool ellipsoid = false;                   // сфера -> аналитический коллайдер-эллипсоид
};

inline bool isBoxShape(const Entity& e) { return e.mesh != "sphere" && e.mesh != "cone" && e.mesh != "torus" && e.mesh != "stairs" && !(e.mesh == "cube" && e.sides != 4); }

// Какие слоты материала есть у формы: (индекс слота, название)
inline std::vector<std::pair<int, const char*>> slotsOf(const Entity& e) {
    if (e.mesh == "sphere") return {{0, "Surface"}};
    if (e.mesh == "torus")  return {{0, "Surface"}};
    if (e.mesh == "stairs") return {{0, "Generated surfaces"}};
    if (e.mesh == "cone")   return {{0, "Sides (all)"}, {3, "Base"}};
    if (e.mesh == "cube" && e.sides != 4) return {{0, "Sides (all)"}, {2, "Top"}, {3, "Bottom"}};
    return {{0, "+X (right)"}, {1, "-X (left)"}, {2, "+Y (top)"}, {3, "-Y (bottom)"}, {4, "+Z (back)"}, {5, "-Z (front)"}};
}

namespace meshgen {
struct Vtx { glm::vec3 p, n; glm::vec2 uv; };
struct Builder {
    std::vector<float> slot[6];
    std::vector<int> surface[6];
    int nextSurface = 0;
    bool flat = true;
    void tri(int sl, Vtx a, Vtx b, Vtx c, glm::vec3 outFrom = glm::vec3(0), int surfaceId = -1) {
        if (surfaceId < 0) surfaceId = nextSurface++;
        else nextSurface = std::max(nextSurface, surfaceId + 1);

        // Keep triangle winding consistent with the supplied interior/reference
        // point. Normals alone are not enough: BSP CSG determines inside/outside
        // from polygon winding. Several generated caps (cone/prism) previously
        // had outward normals but inward vertex order.
        glm::vec3 fn = glm::cross(b.p - a.p, c.p - a.p);
        const glm::vec3 outward = (a.p + b.p + c.p) / 3.f - outFrom;
        if (glm::dot(fn, outward) < 0.f) {
            std::swap(b, c);
            fn = -fn;
        }
        if (flat) {
            const float l = glm::length(fn);
            if (l > 1e-9f) {
                fn /= l;
                a.n = b.n = c.n = fn;
            }
        }
        for (Vtx* q : {&a, &b, &c})
            slot[sl].insert(slot[sl].end(), {q->p.x, q->p.y, q->p.z, q->n.x, q->n.y, q->n.z, q->uv.x, q->uv.y});
        surface[sl].push_back(surfaceId);
    }
};
}

inline MeshData buildMesh(const Entity& e) {
    using namespace meshgen;
    MeshData m; Builder B; B.flat = !e.smooth;
    const float PI = 3.14159265358979f;
    if (e.mesh == "custom" && !e.geometry.empty()) {
        for (int i = 0; i < 6; ++i) {
            m.wU[i] = glm::vec3(1, 0, 0);
            m.wV[i] = glm::vec3(0, 1, 0);
        }
        m.v = e.geometry;
        for (int i = 0; i < 6; ++i) {
            m.first[i] = e.geometryFirst[i];
            m.count[i] = e.geometryCount[i];
        }
        const size_t triangleCount = m.v.size() / 24;
        m.triangleSurface.resize(triangleCount);
        if (!e.geometrySurface.empty()) {
            for (size_t tri = 0; tri < triangleCount; ++tri)
                m.triangleSurface[tri] = tri < e.geometrySurface.size() ? e.geometrySurface[tri] : static_cast<int>(tri);
        } else {
            // Always derive geometric plane IDs, including old scenes that still
            // contain legacy per-triangle material entries.
            m.triangleSurface = groupCoplanarTriangleSurfaces(m.v);
        }
        std::map<std::tuple<int, int, int>, int> seen;
        m.bound = 0.f;
        for (size_t i = 0; i + 7 < m.v.size(); i += 8) {
            glm::vec3 p(m.v[i], m.v[i + 1], m.v[i + 2]);
            m.bound = std::max(m.bound, glm::length(p));
            auto key = std::make_tuple((int)std::lround(p.x * 100000),
                                       (int)std::lround(p.y * 100000),
                                       (int)std::lround(p.z * 100000));
            if (seen.emplace(key, 1).second) m.hull.push_back(p);
        }
        return m;
    }
    int N = std::max(3, std::min(64, e.sides)), M = std::max(2, std::min(32, e.rings));
    for (int i = 0; i < 6; i++) { m.wU[i] = glm::vec3(1, 0, 0); m.wV[i] = glm::vec3(0, 1, 0); }

    if (e.mesh == "stairs") {
        const int steps = std::clamp(e.stairSteps, 1, 64);
        const float rise = std::clamp(e.stairStepHeight, 0.005f, 1.f / (float)steps);
        const float depth = 1.f / (float)steps;
        const float baseY = -0.5f;
        B.flat = true;

        auto addQuad = [&](glm::vec3 p0, glm::vec3 p1, glm::vec3 p2, glm::vec3 p3,
                           glm::vec3 outward, glm::vec2 uvScale) {
            glm::vec3 center = (p0 + p1 + p2 + p3) * 0.25f;
            const glm::vec3 reference = center - outward;
            B.tri(0, Vtx{p0, outward, {0.f, 0.f}},
                     Vtx{p1, outward, {uvScale.x, 0.f}},
                     Vtx{p2, outward, {uvScale.x, uvScale.y}}, reference);
            B.tri(0, Vtx{p0, outward, {0.f, 0.f}},
                     Vtx{p2, outward, {uvScale.x, uvScale.y}},
                     Vtx{p3, outward, {0.f, uvScale.y}}, reference);
        };

        std::vector<glm::vec2> profile;
        profile.reserve((size_t)steps * 2 + 3);
        const float topY = baseY + rise * (float)steps;
        const float undersideBackY = e.stairSlantedUnderside ? baseY + rise * (float)(steps - 1) : baseY;
        profile.push_back({-0.5f, baseY});
        profile.push_back({-0.5f, baseY + rise});
        if (e.stairRamp) {
            profile.push_back({0.5f, topY});
        } else {
            for (int i = 1; i <= steps; ++i) {
                const float z = -0.5f + depth * (float)i;
                const float y = baseY + rise * (float)i;
                profile.push_back({z, y});
                if (i < steps) profile.push_back({z, y + rise});
            }
        }
        profile.push_back({0.5f, undersideBackY});

        if (e.stairRamp) {
            const float slope = rise * (float)(steps - 1);
            const glm::vec3 rampNormal = glm::normalize(glm::vec3(0.f, 1.f, -slope));
            addQuad({-0.5f, baseY + rise, -0.5f}, {0.5f, baseY + rise, -0.5f},
                    {0.5f, topY, 0.5f}, {-0.5f, topY, 0.5f}, rampNormal, {1.f, 1.f});
            // The ramp replaces the individual risers, but its front end still
            // needs a vertical cap connecting the ramp surface to the underside.
            // Without this face the solid has four boundary edges along its front.
            addQuad({-0.5f, baseY, -0.5f}, {0.5f, baseY, -0.5f},
                    {0.5f, baseY + rise, -0.5f}, {-0.5f, baseY + rise, -0.5f},
                    {0.f, 0.f, -1.f}, {1.f, rise});
        } else {
            // Горизонтальные проступи.
            for (int i = 0; i < steps; ++i) {
                const float z0 = -0.5f + depth * (float)i;
                const float z1 = z0 + depth;
                const float y = baseY + rise * (float)(i + 1);
                addQuad({-0.5f, y, z0}, {0.5f, y, z0},
                        {0.5f, y, z1}, {-0.5f, y, z1}, {0.f, 1.f, 0.f}, {1.f, depth});
            }
            // Вертикальные подступенки.
            for (int i = 0; i < steps; ++i) {
                const float z = -0.5f + depth * (float)i;
                const float y0 = baseY + rise * (float)i;
                const float y1 = y0 + rise;
                addQuad({-0.5f, y0, z}, {0.5f, y0, z},
                        {0.5f, y1, z}, {-0.5f, y1, z}, {0.f, 0.f, -1.f}, {1.f, rise});
            }
        }

        // Задняя стенка и нижняя грань замыкают объём для корректного CSG.
        addQuad({-0.5f, undersideBackY, 0.5f}, {0.5f, undersideBackY, 0.5f},
                {0.5f, topY, 0.5f}, {-0.5f, topY, 0.5f}, {0.f, 0.f, 1.f}, {1.f, 1.f});
        const glm::vec3 undersideNormal = glm::normalize(glm::vec3(0.f, -1.f, undersideBackY - baseY));
        addQuad({-0.5f, baseY, -0.5f}, {0.5f, baseY, -0.5f},
                {0.5f, undersideBackY, 0.5f}, {-0.5f, undersideBackY, 0.5f}, undersideNormal, {1.f, 1.f});

        // Боковые стенки — вогнутый профиль триангулируется ear clipping,
        // а не веером из центра (центр симметричной лестницы лежит на изломе профиля).
        auto cross2 = [](glm::vec2 a, glm::vec2 b, glm::vec2 p) {
            return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        };
        float signedArea = 0.f;
        for (size_t i = 0; i < profile.size(); ++i) {
            const auto& a = profile[i];
            const auto& b = profile[(i + 1) % profile.size()];
            signedArea += a.x * b.y - b.x * a.y;
        }
        const float orientation = signedArea >= 0.f ? 1.f : -1.f;
        std::vector<int> polygon;
        polygon.reserve(profile.size());
        for (int i = 0; i < (int)profile.size(); ++i) polygon.push_back(i);
        std::vector<std::array<int, 3>> sideTriangles;
        sideTriangles.reserve(profile.size() - 2);
        while (polygon.size() > 3) {
            bool clipped = false;
            for (size_t i = 0; i < polygon.size(); ++i) {
                const int ia = polygon[(i + polygon.size() - 1) % polygon.size()];
                const int ib = polygon[i];
                const int ic = polygon[(i + 1) % polygon.size()];
                const glm::vec2 a = profile[(size_t)ia], b = profile[(size_t)ib], c = profile[(size_t)ic];
                if (cross2(a, b, c) * orientation <= 1e-7f) continue;
                bool containsVertex = false;
                for (int candidate : polygon) {
                    if (candidate == ia || candidate == ib || candidate == ic) continue;
                    const glm::vec2 p = profile[(size_t)candidate];
                    const float ab = cross2(a, b, p) * orientation;
                    const float bc = cross2(b, c, p) * orientation;
                    const float ca = cross2(c, a, p) * orientation;
                    if (ab >= -1e-7f && bc >= -1e-7f && ca >= -1e-7f) {
                        containsVertex = true;
                        break;
                    }
                }
                if (containsVertex) continue;
                sideTriangles.push_back({ia, ib, ic});
                polygon.erase(polygon.begin() + (std::ptrdiff_t)i);
                clipped = true;
                break;
            }
            if (!clipped) break;
        }
        if (polygon.size() == 3)
            sideTriangles.push_back({polygon[0], polygon[1], polygon[2]});

        for (int side = 0; side < 2; ++side) {
            const float x = side == 0 ? -0.5f : 0.5f;
            const glm::vec3 normal = side == 0 ? glm::vec3(-1.f, 0.f, 0.f) : glm::vec3(1.f, 0.f, 0.f);
            for (const auto& tri : sideTriangles) {
                const auto& a = profile[(size_t)tri[0]];
                const auto& b = profile[(size_t)tri[1]];
                const auto& c = profile[(size_t)tri[2]];
                glm::vec3 p0(x, a.y, a.x), p1(x, b.y, b.x), p2(x, c.y, c.x);
                const glm::vec3 center = (p0 + p1 + p2) / 3.f;
                const glm::vec3 reference = center - normal;
                B.tri(0, Vtx{p0, normal, {a.x + 0.5f, a.y + 0.5f}},
                         Vtx{p1, normal, {b.x + 0.5f, b.y + 0.5f}},
                         Vtx{p2, normal, {c.x + 0.5f, c.y + 0.5f}}, reference);
            }
        }
    }
    else if (e.mesh == "sphere") {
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
            if (e.smooth) B.tri(0, Vtx{apex, Nrm(pc), {(f + 0.5f) / N, 0}}, Vtx{Pb(a), Nrm(a), {f / (float)N, 1}}, Vtx{Pb(b), Nrm(b), {(f + 1) / (float)N, 1}}, glm::vec3(0), f);
            else B.tri(0, Vtx{apex, {}, {0.5f, 0}}, Vtx{Pb(a), {}, {0, 1}}, Vtx{Pb(b), {}, {1, 1}}, glm::vec3(0), f);
            B.tri(3, Vtx{glm::vec3(0, -0.5f, 0), {0, -1, 0}, {0.5f, 0.5f}}, Vtx{Pb(a), {0, -1, 0}, {Pb(a).x + 0.5f, 0.5f - Pb(a).z}}, Vtx{Pb(b), {0, -1, 0}, {Pb(b).x + 0.5f, 0.5f - Pb(b).z}}, glm::vec3(0), N);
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
            B.tri(0, at, bt, bb, glm::vec3(0), f); B.tri(0, at, bb, ab, glm::vec3(0), f);
            B.tri(2, Vtx{glm::vec3(0, .5f, 0), {0, 1, 0}, {.5f, .5f}}, Vtx{at.p, {0, 1, 0}, {at.p.x + .5f, at.p.z + .5f}}, Vtx{bt.p, {0, 1, 0}, {bt.p.x + .5f, bt.p.z + .5f}}, glm::vec3(0), N);
            B.tri(3, Vtx{glm::vec3(0, -.5f, 0), {0, -1, 0}, {.5f, .5f}}, Vtx{ab.p, {0, -1, 0}, {ab.p.x + .5f, .5f - ab.p.z}}, Vtx{bb.p, {0, -1, 0}, {bb.p.x + .5f, .5f - bb.p.z}}, glm::vec3(0), N + 1);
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
            B.tri(f, Vtx{c[0], n, uv[0]}, Vtx{c[1], n, uv[1]}, Vtx{c[2], n, uv[2]}, glm::vec3(0), f);
            B.tri(f, Vtx{c[0], n, uv[0]}, Vtx{c[2], n, uv[2]}, Vtx{c[3], n, uv[3]}, glm::vec3(0), f);
        }
        for (int x = -1; x <= 1; x += 2) for (int y = -1; y <= 1; y += 2) for (int z = -1; z <= 1; z += 2) m.hull.push_back(glm::vec3(x, y, z) * 0.5f);
    }
    // склеиваем слоты в один массив
    for (int i = 0; i < 6; i++) {
        m.first[i] = (int)m.v.size() / 8; m.count[i] = (int)B.slot[i].size() / 8;
        m.v.insert(m.v.end(), B.slot[i].begin(), B.slot[i].end());
        m.triangleSurface.insert(m.triangleSurface.end(), B.surface[i].begin(), B.surface[i].end());
    }
    // Re-group the final, slot-concatenated geometry as a whole. Builder IDs
    // are useful while generating primitives, but the final surface identity
    // must be determined by the actual planes, including across split quads.
    m.triangleSurface = groupCoplanarTriangleSurfaces(m.v);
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

// Кэш мешей по параметрам формы
inline const MeshData& getMesh(const Entity& e) {
    static std::map<std::string, MeshData> cache;
    int N = std::max(3, std::min(64, e.sides)), M = std::max(2, std::min(32, e.rings));
    char key[160];
    if (e.mesh == "custom" && !e.geometry.empty()) {
        uint64_t hash = 1469598103934665603ull;
        for (float value : e.geometry) {
            uint32_t bits = 0; std::memcpy(&bits, &value, sizeof(bits));
            hash ^= bits; hash *= 1099511628211ull;
        }
        for (int i = 0; i < 6; ++i) {
            hash ^= static_cast<uint32_t>(e.geometryFirst[i]); hash *= 1099511628211ull;
            hash ^= static_cast<uint32_t>(e.geometryCount[i]); hash *= 1099511628211ull;
        }
        for (int surface : e.geometrySurface) {
            hash ^= static_cast<uint32_t>(surface); hash *= 1099511628211ull;
        }
        std::snprintf(key, sizeof key, "custom|%016llx", static_cast<unsigned long long>(hash));
    } else {
        // Every parameter that changes generated stair geometry must participate
        // in the cache key; otherwise toggling either option reuses the old mesh.
        std::snprintf(key, sizeof key, "%s|%d|%d|%.4f|%d|%.4f|%d|%.5f|%d|%d",
                      e.mesh.c_str(), N, M, e.inner, (int)e.smooth, e.ringR,
                      e.stairSteps, e.stairStepHeight,
                      (int)e.stairRamp, (int)e.stairSlantedUnderside);
    }
    auto it = cache.find(key);
    if (it == cache.end()) { MeshData m = buildMesh(e); m.key = key; it = cache.emplace(key, std::move(m)).first; }
    return it->second;
}
