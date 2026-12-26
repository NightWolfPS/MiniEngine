#pragma once
// Комнаты: любой примитив (куб/призма, конус, шар, тор) становится полым одним параметром (Entity::room, толщина стены wall).
//
// Геометрия:   снаружи — оболочка примитива, внутри — полость (тот же примитив, уменьшенный на толщину стены).
// Сшивка:      комнаты со stitch=true, чьи внешние объёмы пересекаются, образуют группу. Для группы считается
//              тело = (объединение внешних объёмов) − (объединение полостей). Стена одной комнаты, пересекающая полость
//              другой, вырезается — получается проход ровно по форме пересечения.
// Зоны света:  полость комнаты (или группы сшитых комнат) — отдельная зона. Снаружи зона 0. Свет и солнце действуют
//              только внутри своей зоны, поэтому свет не проходит сквозь стены ни внутрь, ни наружу (см. Renderer).
// Коллизии:    стены — набор треугольников в мировых координатах + сетка для быстрого поиска (см. Physics).
#include "Scene.hpp"
#include "Mesh.hpp"
#include "Csg.hpp"
#include "Gjk.hpp"
#include <chrono>
#include <unordered_map>
#include <map>

struct RoomBucket {            // часть геометрии комнаты одной поверхности/материала в одной зоне
    int ent = 0, kind = 0, slot = 0, zone = 0, surface = -1;   // kind: 0 = снаружи, 1 = внутри
    std::vector<float> v;                        // вершины в МИРОВЫХ координатах: pos(3) normal(3) uv(2)
    uint64_t cacheKey = 0, geometryHash = 0;
    glm::vec3 lo{1e30f}, hi{-1e30f};
};
struct RoomTri { glm::vec3 p[3]; glm::vec3 n; int ent; };
struct RoomSourceTri {
    glm::dvec3 p[3], n[3];
    glm::dvec2 uv[3];
    glm::dvec3 geometricNormal;
    int ent = 0, kind = 0, slot = 0, surface = -1;
};
struct RoomInfo {              // полость комнаты — для проверки «точка внутри»
    int ent = 0, zone = 0; Entity cav; glm::mat3 R{1.f}; glm::vec3 center{0}; float volume = 0, bound = 0; std::vector<glm::vec2> facets; float ringR = 0.35f, tubeR = 0.15f;
};
struct RoomData {
    uint64_t version = 0;
    std::vector<RoomBucket> buckets; std::vector<RoomTri> tris; std::vector<RoomInfo> rooms; int zones = 0;
    // Неизменившиеся группы CSG переживают пересборку RoomData без повторных boolean-операций.
    std::unordered_map<uint64_t, std::shared_ptr<const csg::Solid>> csgGroups;
    // Триангуляция неизменившихся CSG-групп также переиспользуется между сборками.
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<RoomSourceTri>>> groupTriangles;
    float cell = 2.f; std::unordered_map<long long, std::vector<int>> grid;

    // Отдельный более крупный индекс для поиска комнат, содержащих точку.
    // Индексы за пределами упаковываемого диапазона и чрезмерно большие комнаты
    // проверяются через zoneLargeRooms, чтобы не терять корректность.
    static constexpr float zoneCell = 8.f;
    std::unordered_map<uint64_t, std::vector<int>> zoneGrid;
    std::vector<int> zoneLargeRooms;

    static long long key(int x, int y, int z) { return ((long long)(x + 4096) << 40) ^ ((long long)(y + 4096) << 20) ^ (long long)(z + 4096); }
    static bool zoneCoord(float value, int& out) {
        const double cell = std::floor((double)value / (double)zoneCell);
        constexpr int limit = 1 << 20;
        if (!std::isfinite(cell) || cell < -limit || cell >= limit) return false;
        out = (int)cell;
        return true;
    }
    static bool zoneKey(int x, int y, int z, uint64_t& out) {
        constexpr int bias = 1 << 20;
        constexpr int limit = 1 << 20;
        if (x < -limit || x >= limit || y < -limit || y >= limit || z < -limit || z >= limit) return false;
        out = (uint64_t)(x + bias) | ((uint64_t)(y + bias) << 21) | ((uint64_t)(z + bias) << 42);
        return true;
    }
    void query(glm::vec3 lo, glm::vec3 hi, std::vector<int>& out) const {   // треугольники, чьи ячейки сетки пересекают коробку
        out.clear(); if (tris.empty()) return;
        int x0 = (int)std::floor(lo.x / cell), x1 = (int)std::floor(hi.x / cell), y0 = (int)std::floor(lo.y / cell), y1 = (int)std::floor(hi.y / cell), z0 = (int)std::floor(lo.z / cell), z1 = (int)std::floor(hi.z / cell);
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) for (int z = z0; z <= z1; z++) { auto it = grid.find(key(x, y, z)); if (it != grid.end()) out.insert(out.end(), it->second.begin(), it->second.end()); }
        std::sort(out.begin(), out.end()); out.erase(std::unique(out.begin(), out.end()), out.end());
    }
    static bool inside(const RoomInfo& r, glm::vec3 p) {   // точка p внутри полости комнаты?
        const Entity& e = r.cav; glm::vec3 sc = glm::max(glm::abs(e.scale), glm::vec3(1e-4f)); glm::vec3 u = (glm::transpose(r.R) * (p - r.center)) / sc;
        if (e.mesh == "custom") {
            const MeshData& mesh = getMesh(e);
            if (mesh.v.empty()) return false;
            const glm::vec3 direction = glm::normalize(glm::vec3(1.f, 0.37139067f, 0.127831f));
            thread_local std::vector<float> hits;
            hits.clear();
            if (hits.capacity() < mesh.v.size() / 24) hits.reserve(mesh.v.size() / 24);
            auto rayHit = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, float& t) {
                const glm::vec3 e1 = b - a, e2 = c - a;
                const glm::vec3 pvec = glm::cross(direction, e2);
                const float det = glm::dot(e1, pvec);
                if (std::abs(det) < 1e-7f) return false;
                const float invDet = 1.f / det;
                const glm::vec3 tvec = u - a;
                const float baryU = glm::dot(tvec, pvec) * invDet;
                if (baryU < -1e-6f || baryU > 1.f + 1e-6f) return false;
                const glm::vec3 qvec = glm::cross(tvec, e1);
                const float baryV = glm::dot(direction, qvec) * invDet;
                if (baryV < -1e-6f || baryU + baryV > 1.f + 1e-6f) return false;
                t = glm::dot(e2, qvec) * invDet;
                return t > 1e-5f;
            };
            for (size_t i = 0; i + 23 < mesh.v.size(); i += 24) {
                const glm::vec3 a(mesh.v[i], mesh.v[i + 1], mesh.v[i + 2]);
                const glm::vec3 b(mesh.v[i + 8], mesh.v[i + 9], mesh.v[i + 10]);
                const glm::vec3 c(mesh.v[i + 16], mesh.v[i + 17], mesh.v[i + 18]);
                float t = 0.f;
                if (rayHit(a, b, c, t)) hits.push_back(t);
            }
            std::sort(hits.begin(), hits.end());
            size_t uniqueHits = 0;
            float previous = -1.f;
            for (float hit : hits) {
                if (uniqueHits == 0 || std::abs(hit - previous) > 1e-4f) {
                    ++uniqueHits;
                    previous = hit;
                }
            }
            return (uniqueHits & 1u) != 0;
        }
        if (e.mesh == "sphere") return glm::dot(u, u) <= 0.25f;
        if (e.mesh == "torus") return std::hypot(std::hypot(u.x, u.z) - r.ringR, u.y) <= r.tubeR;
        if (std::abs(u.y) > 0.5f) return false;
        float a = e.mesh == "cone" ? 0.5f * (0.5f - u.y) : 0.5f;                  // конус: допустимый «апофем» уменьшается к вершине
        for (auto& f : r.facets) if (u.x * f.x + u.z * f.y > a) return false;
        return true;
    }
    int zoneAt(glm::vec3 p) const {                        // 0 = снаружи; иначе зона самой маленькой полости, содержащей точку
        int z = 0; float best = 1e30f;
        auto testRoom = [&](int index) {
            const RoomInfo& r = rooms[index];
            if (r.volume >= best) return;
            const glm::vec3 delta = p - r.center;
            if (glm::dot(delta, delta) > r.bound * r.bound) return;
            if (inside(r, p)) { best = r.volume; z = r.zone; }
        };

        if (zoneGrid.empty()) {
            for (int i = 0; i < (int)rooms.size(); ++i) testRoom(i);
            return z;
        }

        int x = 0, y = 0, zz = 0;
        uint64_t k = 0;
        if (zoneCoord(p.x, x) && zoneCoord(p.y, y) && zoneCoord(p.z, zz) &&
            zoneKey(x, y, zz, k)) {
            auto it = zoneGrid.find(k);
            if (it != zoneGrid.end()) for (int index : it->second) testRoom(index);
        }
        for (int index : zoneLargeRooms) testRoom(index);
        return z;
    }
};

// ---------------------------------------------------------------------------------------------------------------
inline Entity innerEntityOf(const Entity& e) {              // полость = примитив, уменьшенный на толщину стены, либо сохранённая CSG-геометрия
    Entity i = e; i.room = false; i.faces = Faces{}; i.innerFaces = Faces{};
    if (e.roomBooleanGeometry) {
        i.mesh = "custom";
        i.geometry = e.roomInnerGeometry;
        i.geometrySurface = e.roomInnerGeometrySurface;
        i.geometryFirst = e.roomInnerGeometryFirst;
        i.geometryCount = e.roomInnerGeometryCount;
        return i;
    }
    float w = std::max(0.02f, e.wall);
    if (e.mesh == "torus") {
        float r = 0.5f * std::max(0.05f, std::min(0.95f, e.inner)), R = 0.5f - r, sav = (std::abs(e.scale.x) + std::abs(e.scale.y) + std::abs(e.scale.z)) / 3.f;
        float r2 = std::max(0.025f, r - w / std::max(sav, 1e-3f)); i.ringR = R; i.inner = 2.f * r2;
    } else i.scale = glm::max(glm::abs(e.scale) - glm::vec3(2.f * w), glm::vec3(0.02f));
    return i;
}

namespace roomsdetail {
inline Shape shapeFor(const Entity& e, const glm::mat4& W, float margin) {
    Shape sh; sh.md = &getMesh(e); sh.c = glm::vec3(W[3]); sh.R = glm::mat3(W);
    sh.s = glm::max(glm::abs(e.scale), glm::vec3(1e-4f)) + glm::vec3(2.f * margin); sh.bound = sh.md->bound * std::max(sh.s.x, std::max(sh.s.y, sh.s.z)); return sh;
}
inline bool overlap(const Shape& a, const Shape& b) {
    const glm::vec3 d = glm::abs(a.c - b.c);
    const float radius = a.bound + b.bound;
    // Дешёвый AABB broadphase по трём осям до сферической проверки и GJK.
    if (d.x > radius || d.y > radius || d.z > radius) return false;
    if (glm::dot(d, d) > radius * radius) return false;
    gjk::Simplex sx; return gjk::run(a, b, sx) && sx.n == 4;
}
struct DSU { std::vector<int> p; explicit DSU(int n) : p(n) { for (int i = 0; i < n; i++) p[i] = i; } int f(int x) { return p[x] == x ? x : p[x] = f(p[x]); } void u(int a, int b) { p[f(a)] = f(b); } };

// Поверхность примитива в мировых координатах как набор треугольников с тегами; обход выровнен по нормалям (наружу)
inline csg::Solid surface(const Entity& src, const glm::mat4& W, int tag0) {
    const MeshData& m = getMesh(src); csg::Solid out; glm::mat4 M = W * glm::scale(glm::mat4(1), glm::abs(src.scale)); glm::mat3 NM = glm::transpose(glm::inverse(glm::mat3(M)));
    for (size_t i = 0; i + 23 < m.v.size(); i += 24) {
        int vi = (int)(i / 8), slot = 0; for (int s = 0; s < 6; s++) if (vi >= m.first[s] && vi < m.first[s] + m.count[s]) slot = s;
        csg::Poly p; p.tag = tag0 + slot; const size_t triangleIndex = i / 24; p.surface = triangleIndex < m.triangleSurface.size() ? m.triangleSurface[triangleIndex] : static_cast<int>(triangleIndex); glm::dvec3 nsum(0);
        for (int k = 0; k < 3; k++) {
            const float* f = &m.v[i + k * 8]; csg::Vtx v; glm::vec4 w = M * glm::vec4(f[0], f[1], f[2], 1.f);
            glm::vec3 n = glm::normalize(NM * glm::vec3(f[3], f[4], f[5])); v.p = csg::V3(w.x, w.y, w.z); v.n = csg::V3(n.x, n.y, n.z); v.uv = csg::V2(f[6], f[7]); nsum += v.n; p.v.push_back(v);
        }
        glm::dvec3 g = glm::cross(p.v[1].p - p.v[0].p, p.v[2].p - p.v[0].p); if (glm::length(g) < 1e-10) continue;   // вырожденный треугольник
        if (glm::dot(g, nsum) < 0) std::swap(p.v[1], p.v[2]);                                                      // обход должен смотреть наружу
        p.makePlane(); out.push_back(p);
    }
    return out;
}
}

inline uint64_t roomSignature(Scene& s) {
    uint64_t h = 1469598103934665603ull; auto mix = [&](const void* p, size_t n) { const unsigned char* b = (const unsigned char*)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; } };
    // Повторно используем буфер между проверками: roomSignature вызывается
    // часто, но список комнат обычно имеет стабильный размер.
    thread_local std::vector<int> ids;
    ids.clear();
    if (ids.capacity() < s.ents.size()) ids.reserve(s.ents.size());
    for (auto& [k, e] : s.ents) if (e.room && e.type == "mesh" && e.mesh != "none") ids.push_back(k);
    std::sort(ids.begin(), ids.end());
    for (int id : ids) {
        const Entity& e = s.ents[id]; glm::mat4 W = s.worldNoAlloc(e);
        mix(&id, sizeof id); mix(e.mesh.data(), e.mesh.size()); mix(&e.sides, sizeof e.sides); mix(&e.rings, sizeof e.rings); mix(&e.inner, sizeof e.inner);
        mix(&e.smooth, sizeof e.smooth); mix(&e.wall, sizeof e.wall); mix(&e.stitch, sizeof e.stitch); mix(&e.body, sizeof e.body); mix(&e.scale, sizeof e.scale); mix(&W, sizeof W);
        mix(&e.roomBooleanGeometry, sizeof e.roomBooleanGeometry);
        const size_t outerSize = e.geometry.size(), innerSize = e.roomInnerGeometry.size();
        mix(&outerSize, sizeof(outerSize)); mix(&innerSize, sizeof(innerSize));
    }
    return h;
}

inline RoomInfo makeRoomInfo(int ent, int zone, const Entity& cavity, const glm::mat4& world) {
    RoomInfo ri;
    ri.ent = ent; ri.zone = zone; ri.cav = cavity;
    ri.R = glm::mat3(world); ri.center = glm::vec3(world[3]);
    const glm::vec3 sc = glm::abs(cavity.scale);
    if (cavity.mesh == "custom") {
        const MeshData& cavityMesh = getMesh(cavity);
        double signedVolume = 0.0;
        for (size_t ti = 0; ti + 23 < cavityMesh.v.size(); ti += 24) {
            const glm::dvec3 a(cavityMesh.v[ti], cavityMesh.v[ti + 1], cavityMesh.v[ti + 2]);
            const glm::dvec3 b(cavityMesh.v[ti + 8], cavityMesh.v[ti + 9], cavityMesh.v[ti + 10]);
            const glm::dvec3 c(cavityMesh.v[ti + 16], cavityMesh.v[ti + 17], cavityMesh.v[ti + 18]);
            signedVolume += glm::dot(a, glm::cross(b, c)) / 6.0;
        }
        ri.volume = std::abs(signedVolume) * (double)sc.x * sc.y * sc.z;
    } else ri.volume = sc.x * sc.y * sc.z;
    ri.bound = roomsdetail::shapeFor(cavity, world, 0.f).bound;
    const int N = std::max(3, std::min(64, cavity.sides));
    const float PI = 3.14159265358979f;
    for (int k = 0; k < N; ++k) {
        const float ph = 2.f * PI * (float)k / (float)N;
        ri.facets.push_back(glm::vec2(std::sin(ph), std::cos(ph)));
    }
    if (cavity.mesh == "torus") {
        ri.tubeR = 0.5f * std::max(0.05f, std::min(0.95f, cavity.inner));
        ri.ringR = cavity.ringR > 0 ? cavity.ringR : 0.5f - ri.tubeR;
    }
    return ri;
}

inline void indexRoomZone(
    const RoomInfo& room, int index,
    std::unordered_map<uint64_t, std::vector<int>>& zoneGrid,
    std::vector<int>& zoneLargeRooms) {
    constexpr uint64_t MAX_ZONE_CELLS_PER_ROOM = 4096;
    const glm::vec3 radius(room.bound);
    const glm::vec3 lo = room.center - radius;
    const glm::vec3 hi = room.center + radius;
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0, z0 = 0, z1 = 0;
    if (!RoomData::zoneCoord(lo.x, x0) || !RoomData::zoneCoord(hi.x, x1) ||
        !RoomData::zoneCoord(lo.y, y0) || !RoomData::zoneCoord(hi.y, y1) ||
        !RoomData::zoneCoord(lo.z, z0) || !RoomData::zoneCoord(hi.z, z1)) {
        zoneLargeRooms.push_back(index);
        return;
    }
    const uint64_t nx = (uint64_t)((int64_t)x1 - x0 + 1);
    const uint64_t ny = (uint64_t)((int64_t)y1 - y0 + 1);
    const uint64_t nz = (uint64_t)((int64_t)z1 - z0 + 1);
    if (nx == 0 || ny == 0 || nz == 0 ||
        nx > MAX_ZONE_CELLS_PER_ROOM ||
        ny > MAX_ZONE_CELLS_PER_ROOM / nx ||
        nz > MAX_ZONE_CELLS_PER_ROOM / (nx * ny)) {
        zoneLargeRooms.push_back(index);
        return;
    }
    for (int x = x0; x <= x1; ++x)
        for (int y = y0; y <= y1; ++y)
            for (int z = z0; z <= z1; ++z) {
                uint64_t key = 0;
                RoomData::zoneKey(x, y, z, key);
                zoneGrid[key].push_back(index);
            }
}

inline void indexRoomZone(RoomData& rd, int index) {
    indexRoomZone(rd.rooms[index], index, rd.zoneGrid, rd.zoneLargeRooms);
}

inline uint64_t roomGroupSignature(Scene& s, const std::vector<int>& ids,
                                    const std::vector<glm::mat4>& W,
                                    const std::vector<int>& mem) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t bytes) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t k = 0; k < bytes; ++k) { h ^= b[k]; h *= 1099511628211ull; }
    };
    for (int i : mem) {
        const Entity& e = s.ents[ids[i]];
        mix(&ids[i], sizeof(ids[i]));
        mix(e.mesh.data(), e.mesh.size());
        mix(&e.sides, sizeof(e.sides)); mix(&e.rings, sizeof(e.rings));
        mix(&e.inner, sizeof(e.inner)); mix(&e.smooth, sizeof(e.smooth));
        mix(&e.wall, sizeof(e.wall)); mix(&e.scale, sizeof(e.scale));
        mix(&e.roomBooleanGeometry, sizeof(e.roomBooleanGeometry));
        if (!e.geometry.empty()) mix(e.geometry.data(), e.geometry.size() * sizeof(float));
        if (!e.roomInnerGeometry.empty()) mix(e.roomInnerGeometry.data(), e.roomInnerGeometry.size() * sizeof(float));
        if (!e.geometrySurface.empty()) mix(e.geometrySurface.data(), e.geometrySurface.size() * sizeof(int));
        if (!e.roomInnerGeometrySurface.empty()) mix(e.roomInnerGeometrySurface.data(), e.roomInnerGeometrySurface.size() * sizeof(int));
        mix(e.geometryFirst.data(), e.geometryFirst.size() * sizeof(int));
        mix(e.geometryCount.data(), e.geometryCount.size() * sizeof(int));
        mix(e.roomInnerGeometryFirst.data(), e.roomInnerGeometryFirst.size() * sizeof(int));
        mix(e.roomInnerGeometryCount.data(), e.roomInnerGeometryCount.size() * sizeof(int));
        mix(&W[i], sizeof(W[i]));
    }
    return h;
}

inline std::shared_ptr<const csg::Solid> buildRoomCsgGroup(
    Scene& s, const std::vector<int>& ids, const std::vector<glm::mat4>& W,
    const std::vector<Entity>& cav, const std::vector<int>& mem) {
    auto outerOf = [&](int i) { return roomsdetail::surface(s.ents[ids[i]], W[i], ids[i] * 16 + 0); };
    auto innerOf = [&](int i) { return roomsdetail::surface(cav[i], W[i], ids[i] * 16 + 8); };
    csg::Solid result;
    if (mem.size() == 1) {
        csg::Solid o = outerOf(mem[0]), in = innerOf(mem[0]);
        const Entity& roomEntity = s.ents[ids[mem[0]]];
        if (roomEntity.roomBooleanGeometry) result = csg::subtract(o, in);
        else {
            for (auto& p : in) p.flip();
            result.insert(result.end(), o.begin(), o.end());
            result.insert(result.end(), in.begin(), in.end());
        }
    } else {
        csg::Solid A = outerOf(mem[0]), B = innerOf(mem[0]);
        for (size_t k = 1; k < mem.size(); ++k) {
            A = csg::unite(A, outerOf(mem[k]));
            B = csg::unite(B, innerOf(mem[k]));
        }
        result = csg::subtract(A, B);
    }
    return std::make_shared<const csg::Solid>(std::move(result));
}

inline std::shared_ptr<RoomData> buildRoomsPrepared(
    Scene& s, std::vector<int> ids, std::vector<glm::mat4> W, std::vector<Entity> cav,
    const std::vector<int>& preparedCsgParents = {}, const std::vector<int>& preparedZoneParents = {},
    std::vector<RoomInfo> preparedRoomInfos = {},
    std::unordered_map<uint64_t, std::vector<int>> preparedZoneGrid = {},
    std::vector<int> preparedZoneLargeRooms = {}, int preparedZoneCount = -1,
    std::unordered_map<uint64_t, std::shared_ptr<const csg::Solid>> preparedCsgGroups = {}) {
    using namespace roomsdetail;
    auto rd = std::make_shared<RoomData>(); static uint64_t ver = 0; rd->version = ++ver;
    const int n = (int)ids.size(); if (n == 0) return rd;

    // Группы сшивки и зоны света рассчитаны RoomBuildJob поэтапно.
    // Синхронный buildRooms() передаёт пустые массивы и использует прежний fallback.
    DSU csgG(n), zoneG(n);
    if (preparedCsgParents.size() == (size_t)n && preparedZoneParents.size() == (size_t)n) {
        csgG.p = preparedCsgParents;
        zoneG.p = preparedZoneParents;
    } else {
        std::vector<Shape> outerShapes(n), innerShapes(n);
        std::vector<int> sweep(n);
        for (int i = 0; i < n; ++i) {
            const Entity& e = s.ents[ids[i]];
            outerShapes[i] = shapeFor(e, W[i], 0.f);
            innerShapes[i] = shapeFor(cav[i], W[i], 0.02f);
            sweep[i] = i;
        }
        std::sort(sweep.begin(), sweep.end(), [&](int a, int b) {
            return outerShapes[a].c.x - outerShapes[a].bound <
                   outerShapes[b].c.x - outerShapes[b].bound;
        });
        for (int oi = 0; oi < n; ++oi) {
            const int i = sweep[oi];
            const float maxX = outerShapes[i].c.x + outerShapes[i].bound;
            const Entity& a = s.ents[ids[i]];
            if (!a.stitch) continue;
            for (int oj = oi + 1; oj < n; ++oj) {
                const int j = sweep[oj];
                if (outerShapes[j].c.x - outerShapes[j].bound > maxX) break;
                const Entity& b = s.ents[ids[j]];
                if (!b.stitch) continue;
                if (overlap(outerShapes[i], outerShapes[j])) csgG.u(i, j);
                if (overlap(innerShapes[i], innerShapes[j])) {
                    bool actualCavityOverlap = true;
                    if (cav[i].mesh == "custom" || cav[j].mesh == "custom") {
                        const csg::Solid cavityA = surface(cav[i], W[i], 0);
                        const csg::Solid cavityB = surface(cav[j], W[j], 0);
                        const csg::Solid common = csg::intersect(cavityA, cavityB);
                        actualCavityOverlap = !common.empty() && std::abs(csg::volume(common)) > 1e-8;
                    }
                    if (actualCavityOverlap) zoneG.u(i, j);
                }
            }
        }
    }
    if (preparedRoomInfos.size() == (size_t)n && preparedZoneCount >= 0) {
        rd->rooms = std::move(preparedRoomInfos);
        rd->zones = preparedZoneCount;
        rd->zoneGrid = std::move(preparedZoneGrid);
        rd->zoneLargeRooms = std::move(preparedZoneLargeRooms);
    } else {
        std::map<int, int> zoneId;
        rd->zones = 0;
        for (int i = 0; i < n; ++i) {
            const int root = zoneG.f(i);
            auto it = zoneId.find(root);
            if (it == zoneId.end()) it = zoneId.emplace(root, ++rd->zones).first;
            rd->rooms.push_back(makeRoomInfo(ids[i], it->second, cav[i], W[i]));
        }
        for (int i = 0; i < (int)rd->rooms.size(); ++i) indexRoomZone(*rd, i);
    }

    // Геометрия каждой группы. При staged-загрузке Boolean-операции уже
    // выполнены RoomBuildJob; синхронный путь сохраняет прежнее поведение.
    std::map<int, std::vector<int>> groups;
    for (int i = 0; i < n; ++i) groups[csgG.f(i)].push_back(i);
    const auto previousRooms = s.rooms;
    struct CachedGroup { uint64_t key = 0; std::shared_ptr<const csg::Solid> solid; };
    std::vector<CachedGroup> allGroups;
    allGroups.reserve(groups.size());
    if (preparedCsgGroups.size() == groups.size()) {
        for (const auto& entry : groups) {
            const uint64_t key = roomGroupSignature(s, ids, W, entry.second);
            auto found = preparedCsgGroups.find(key);
            if (found == preparedCsgGroups.end()) {
                preparedCsgGroups.clear();
                break;
            }
            rd->csgGroups.emplace(key, found->second);
            allGroups.push_back({key, found->second});
        }
    }
    if (allGroups.size() != groups.size()) {
        allGroups.clear();
        rd->csgGroups.clear();
        for (const auto& [root, mem] : groups) {
            const uint64_t key = roomGroupSignature(s, ids, W, mem);
            if (previousRooms) {
                auto cached = previousRooms->csgGroups.find(key);
                if (cached != previousRooms->csgGroups.end()) {
                    rd->csgGroups.emplace(key, cached->second);
                    allGroups.push_back({key, cached->second});
                    continue;
                }
            }
            auto shared = buildRoomCsgGroup(s, ids, W, cav, mem);
            rd->csgGroups.emplace(key, shared);
            allGroups.push_back({key, std::move(shared)});
        }
    }

    // Триангуляция CSG-контуров кэшируется отдельно от зон и корзин:
    // при изменении соседней комнаты неизменившиеся группы не разбирают полигоны повторно.
    for (const CachedGroup& group : allGroups) {
        if (previousRooms) {
            auto cached = previousRooms->groupTriangles.find(group.key);
            if (cached != previousRooms->groupTriangles.end()) {
                rd->groupTriangles.emplace(group.key, cached->second);
                continue;
            }
        }

        auto triangles = std::make_shared<std::vector<RoomSourceTri>>();
        for (const auto& poly : *group.solid) {
            for (size_t i = 1; i + 1 < poly.v.size(); ++i) {
                const csg::Vtx* v[3] = {&poly.v[0], &poly.v[i], &poly.v[i + 1]};
                const glm::dvec3 cross = glm::cross(v[1]->p - v[0]->p, v[2]->p - v[0]->p);
                const double area = glm::length(cross);
                if (area < 1e-9) continue;
                RoomSourceTri tri;
                tri.geometricNormal = cross / area;
                tri.ent = poly.tag >> 4;
                tri.kind = (poly.tag >> 3) & 1;
                tri.slot = poly.tag & 7;
                tri.surface = poly.surface;
                for (int k = 0; k < 3; ++k) {
                    tri.p[k] = v[k]->p;
                    tri.n[k] = v[k]->n;
                    tri.uv[k] = v[k]->uv;
                }
                triangles->push_back(std::move(tri));
            }
        }
        std::shared_ptr<const std::vector<RoomSourceTri>> shared = triangles;
        rd->groupTriangles.emplace(group.key, shared);
    }

    // треугольники -> корзины по (комната, поверхность, слот, зона) + коллизионные треугольники.
    // Для поиска корзины используем hash map вместо дерева std::map: на больших мешах
    // это убирает логарифмический поиск для каждого треугольника.
    struct BucketKey {
        int ent, kind, slot, zone, surface;
        bool operator==(const BucketKey& other) const noexcept {
            return ent == other.ent && kind == other.kind &&
                   slot == other.slot && zone == other.zone && surface == other.surface;
        }
    };
    struct BucketKeyHash {
        size_t operator()(const BucketKey& key) const noexcept {
            size_t h = std::hash<int>{}(key.ent);
            auto combine = [&](int value) {
                h ^= std::hash<int>{}(value) + (size_t)0x9e3779b9 + (h << 6) + (h >> 2);
            };
            combine(key.kind); combine(key.slot); combine(key.zone); combine(key.surface);
            return h;
        }
    };
    std::unordered_map<BucketKey, size_t, BucketKeyHash> bidx;
    // Идентичность поверхности наследуется от исходного MeshData и проходит через CSG.
    // Нормали и плоскости здесь не участвуют: разрезание полигона не меняет его surface ID.
    using RoomSourceSurfaceKey = std::tuple<int, int, int>;
    std::map<RoomSourceSurfaceKey, int> roomSurfaceIds;
    std::unordered_map<int, int> nextRoomSurfaceId;
    for (const CachedGroup& group : allGroups) {
        const auto found = rd->groupTriangles.find(group.key);
        if (found == rd->groupTriangles.end()) continue;
        for (const RoomSourceTri& tri : *found->second) {
            const int ent = tri.ent, kind = tri.kind, slot = tri.slot;
            const glm::dvec3& gn = tri.geometricNormal;
            const RoomSourceSurfaceKey sourceKey{ent, kind, tri.surface};
            auto surfaceIt = roomSurfaceIds.find(sourceKey);
            if (surfaceIt == roomSurfaceIds.end()) {
                const int surfaceId = nextRoomSurfaceId[ent]++;
                surfaceIt = roomSurfaceIds.emplace(sourceKey, surfaceId).first;
            }
            const int surfaceId = surfaceIt->second;
            const glm::vec3 cen = glm::vec3((tri.p[0] + tri.p[1] + tri.p[2]) / 3.0);
            const int zone = rd->zoneAt(cen + glm::vec3(gn) * 0.03f);       // зона = воздух перед поверхностью
            const BucketKey kk{ent, kind, slot, zone, surfaceId};
            auto it = bidx.find(kk);
            if (it == bidx.end()) {
                it = bidx.emplace(kk, rd->buckets.size()).first;
                RoomBucket bucket; bucket.ent = ent; bucket.kind = kind; bucket.slot = slot; bucket.zone = zone; bucket.surface = surfaceId;
                rd->buckets.push_back(std::move(bucket));
            }
            RoomBucket& bucket = rd->buckets[it->second];
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 pos = glm::vec3(tri.p[k]);
                glm::vec3 normal = glm::vec3(tri.n[k]);
                if (glm::dot(normal, glm::vec3(gn)) < 0) normal = -normal;
                bucket.v.insert(bucket.v.end(), {pos.x, pos.y, pos.z, normal.x, normal.y, normal.z,
                                                  (float)tri.uv[k].x, (float)tri.uv[k].y});
                bucket.lo = glm::min(bucket.lo, pos);
                bucket.hi = glm::max(bucket.hi, pos);
            }
            const Entity* entity = s.get(ent);
            if (entity && entity->body) {
                RoomTri roomTri;
                for (int k = 0; k < 3; ++k) roomTri.p[k] = glm::vec3(tri.p[k]);
                roomTri.n = glm::vec3(gn);
                roomTri.ent = ent;
                rd->tris.push_back(roomTri);
            }
        }
    }
    // Стабильная идентичность корзины отделена от её содержимого:
    // при следующей сборке можно переиспользовать неизменившийся GPU-буфер.
    for (RoomBucket& b : rd->buckets) {
        uint64_t identity = 1469598103934665603ull;
        auto mixIdentity = [&](const void* data, size_t size) {
            const auto* bytes = static_cast<const unsigned char*>(data);
            for (size_t k = 0; k < size; ++k) { identity ^= bytes[k]; identity *= 1099511628211ull; }
        };
        mixIdentity(&b.ent, sizeof(b.ent)); mixIdentity(&b.kind, sizeof(b.kind));
        mixIdentity(&b.slot, sizeof(b.slot)); mixIdentity(&b.zone, sizeof(b.zone)); mixIdentity(&b.surface, sizeof(b.surface));
        b.cacheKey = identity;

        uint64_t geometry = 1469598103934665603ull;
        for (float value : b.v) {
            const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
            for (size_t k = 0; k < sizeof(value); ++k) { geometry ^= bytes[k]; geometry *= 1099511628211ull; }
        }
        b.geometryHash = geometry;
    }

    // сетка для поиска треугольников
    for (int i = 0; i < (int)rd->tris.size(); i++) {
        glm::vec3 lo = glm::min(rd->tris[i].p[0], glm::min(rd->tris[i].p[1], rd->tris[i].p[2])), hi = glm::max(rd->tris[i].p[0], glm::max(rd->tris[i].p[1], rd->tris[i].p[2]));
        int x0 = (int)std::floor(lo.x / rd->cell), x1 = (int)std::floor(hi.x / rd->cell), y0 = (int)std::floor(lo.y / rd->cell), y1 = (int)std::floor(hi.y / rd->cell), z0 = (int)std::floor(lo.z / rd->cell), z1 = (int)std::floor(hi.z / rd->cell);
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) for (int z = z0; z <= z1; z++) rd->grid[RoomData::key(x, y, z)].push_back(i);
    }
    return rd;
}


inline std::shared_ptr<RoomData> buildRooms(Scene& s) {
    std::vector<int> ids;
    ids.reserve(s.ents.size());
    for (const auto& [id, entity] : s.ents)
        if (entity.room && entity.type == "mesh" && entity.mesh != "none")
            ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    std::vector<glm::mat4> world(ids.size());
    std::vector<Entity> cavities(ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        const Entity* entity = s.get(ids[i]);
        if (!entity) continue;
        world[i] = s.worldNoAlloc(*entity);
        cavities[i] = innerEntityOf(*entity);
    }
    return buildRoomsPrepared(s, std::move(ids), std::move(world), std::move(cavities));
}

// Поэтапная подготовка комнат. Входные данные, формы, пары пересечений,
// зоны и индекс полостей обрабатываются порциями. CSG-поверхности,
// триангуляция и сборка корзин пока остаются в финальной стадии.
struct RoomBuildJob {
    enum class Stage { Idle, Inputs, Shapes, PairSetup, Pairs, ZoneIds, RoomInfos, ZoneGrid, CsgGroups, Finalize, Complete };

    Scene* scene = nullptr;
    std::vector<int> ids;
    std::vector<glm::mat4> world;
    std::vector<Entity> cavities;
    std::vector<Shape> outerShapes, innerShapes;
    std::vector<int> sweep;
    std::vector<int> roomZones;
    std::vector<RoomInfo> roomInfos;
    std::unordered_map<uint64_t, std::vector<int>> preparedZoneGrid;
    std::vector<int> preparedZoneLargeRooms;
    std::unordered_map<int, int> zoneIds;
    std::vector<std::vector<int>> csgGroupMembers;
    std::unordered_map<uint64_t, std::shared_ptr<const csg::Solid>> preparedCsgGroups;
    size_t csgGroupCursor = 0;
    int preparedZoneCount = 0;
    std::unique_ptr<roomsdetail::DSU> csgGroups, zoneGroups;
    size_t cursor = 0;
    size_t pairCursor = 0;
    size_t outerCursor = 0;
    size_t innerCursor = 0;
    Stage stage = Stage::Idle;
    std::shared_ptr<RoomData> result;

    void begin(Scene& target) {
        reset();
        scene = &target;
        ids.reserve(target.ents.size());
        for (const auto& [id, entity] : target.ents)
            if (entity.room && entity.type == "mesh" && entity.mesh != "none")
                ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        world.resize(ids.size());
        cavities.resize(ids.size());
        stage = Stage::Inputs;
    }

    bool step(size_t maxRooms = 8, size_t maxPairs = 64) {
        if (stage == Stage::Complete) return true;
        if (!scene || stage == Stage::Idle) return false;
        maxRooms = std::max<size_t>(1, maxRooms);
        maxPairs = std::max<size_t>(1, maxPairs);

        if (stage == Stage::Inputs) {
            const size_t end = std::min(ids.size(), cursor + maxRooms);
            for (; cursor < end; ++cursor) {
                const Entity* entity = scene->get(ids[cursor]);
                if (!entity) continue;
                world[cursor] = scene->worldNoAlloc(*entity);
                cavities[cursor] = innerEntityOf(*entity);
            }
            if (cursor < ids.size()) return false;
            if (ids.empty()) {
                result = std::make_shared<RoomData>();
                stage = Stage::Complete;
                return true;
            }
            cursor = 0;
            outerShapes.resize(ids.size());
            innerShapes.resize(ids.size());
            stage = Stage::Shapes;
        }

        if (stage == Stage::Shapes) {
            const size_t end = std::min(ids.size(), cursor + maxRooms);
            for (; cursor < end; ++cursor) {
                const Entity* entity = scene->get(ids[cursor]);
                if (!entity) continue;
                outerShapes[cursor] = roomsdetail::shapeFor(*entity, world[cursor], 0.f);
                innerShapes[cursor] = roomsdetail::shapeFor(cavities[cursor], world[cursor], 0.02f);
            }
            if (cursor < ids.size()) return false;
            stage = Stage::PairSetup;
        }

        if (stage == Stage::PairSetup) {
            sweep.resize(ids.size());
            for (size_t i = 0; i < sweep.size(); ++i) sweep[i] = (int)i;
            std::sort(sweep.begin(), sweep.end(), [&](int a, int b) {
                return outerShapes[a].c.x - outerShapes[a].bound <
                       outerShapes[b].c.x - outerShapes[b].bound;
            });
            csgGroups = std::make_unique<roomsdetail::DSU>((int)ids.size());
            zoneGroups = std::make_unique<roomsdetail::DSU>((int)ids.size());
            outerCursor = 0;
            innerCursor = 1;
            pairCursor = 0;
            stage = Stage::Pairs;
        }

        if (stage == Stage::Pairs) {
            size_t processed = 0;
            while (outerCursor < sweep.size() && processed < maxPairs) {
                const int i = sweep[outerCursor];
                const Entity* a = scene->get(ids[i]);
                if (!a || !a->stitch) {
                    ++outerCursor;
                    innerCursor = outerCursor + 1;
                    continue;
                }
                const float maxX = outerShapes[i].c.x + outerShapes[i].bound;
                if (innerCursor <= outerCursor) innerCursor = outerCursor + 1;
                if (innerCursor >= sweep.size()) {
                    ++outerCursor;
                    innerCursor = outerCursor + 1;
                    continue;
                }
                const int j = sweep[innerCursor];
                if (outerShapes[j].c.x - outerShapes[j].bound > maxX) {
                    ++outerCursor;
                    innerCursor = outerCursor + 1;
                    continue;
                }
                ++innerCursor;
                ++processed;
                ++pairCursor;
                const Entity* b = scene->get(ids[j]);
                if (!b || !b->stitch) continue;
                if (roomsdetail::overlap(outerShapes[i], outerShapes[j]))
                    csgGroups->u(i, j);
                if (roomsdetail::overlap(innerShapes[i], innerShapes[j])) {
                    bool actualCavityOverlap = true;
                    if (cavities[i].mesh == "custom" || cavities[j].mesh == "custom") {
                        const csg::Solid cavityA = roomsdetail::surface(cavities[i], world[i], 0);
                        const csg::Solid cavityB = roomsdetail::surface(cavities[j], world[j], 0);
                        const csg::Solid common = csg::intersect(cavityA, cavityB);
                        actualCavityOverlap = !common.empty() && std::abs(csg::volume(common)) > 1e-8;
                    }
                    if (actualCavityOverlap) zoneGroups->u(i, j);
                }
            }
            if (outerCursor < sweep.size()) return false;
            cursor = 0;
            roomZones.resize(ids.size());
            stage = Stage::ZoneIds;
        }

        if (stage == Stage::ZoneIds) {
            const size_t end = std::min(ids.size(), cursor + maxRooms);
            for (; cursor < end; ++cursor) {
                const int root = zoneGroups->f((int)cursor);
                auto it = zoneIds.find(root);
                if (it == zoneIds.end())
                    it = zoneIds.emplace(root, ++preparedZoneCount).first;
                roomZones[cursor] = it->second;
            }
            if (cursor < ids.size()) return false;
            cursor = 0;
            roomInfos.reserve(ids.size());
            stage = Stage::RoomInfos;
        }

        if (stage == Stage::RoomInfos) {
            const size_t end = std::min(ids.size(), cursor + maxRooms);
            for (; cursor < end; ++cursor)
                roomInfos.push_back(makeRoomInfo(ids[cursor], roomZones[cursor],
                                                 cavities[cursor], world[cursor]));
            if (cursor < ids.size()) return false;
            cursor = 0;
            stage = Stage::ZoneGrid;
        }

        if (stage == Stage::ZoneGrid) {
            const size_t end = std::min(roomInfos.size(), cursor + maxRooms);
            // Один объект добавляет не более 4096 ячеек; остальные комнаты
            // обрабатываются отдельными кадрами.
            for (; cursor < end; ++cursor)
                indexRoomZone(roomInfos[cursor], (int)cursor,
                              preparedZoneGrid, preparedZoneLargeRooms);
            if (cursor < roomInfos.size()) return false;
            std::map<int, std::vector<int>> grouped;
            for (int i = 0; i < (int)ids.size(); ++i) grouped[csgGroups->f(i)].push_back(i);
            csgGroupMembers.reserve(grouped.size());
            for (auto& entry : grouped) csgGroupMembers.push_back(std::move(entry.second));
            csgGroupCursor = 0;
            stage = Stage::CsgGroups;
        }

        if (stage == Stage::CsgGroups) {
            if (csgGroupCursor < csgGroupMembers.size()) {
                const std::vector<int>& members = csgGroupMembers[csgGroupCursor++];
                const uint64_t key = roomGroupSignature(*scene, ids, world, members);
                std::shared_ptr<const csg::Solid> solid;
                if (scene->rooms) {
                    auto cached = scene->rooms->csgGroups.find(key);
                    if (cached != scene->rooms->csgGroups.end()) solid = cached->second;
                }
                if (!solid) solid = buildRoomCsgGroup(*scene, ids, world, cavities, members);
                preparedCsgGroups.emplace(key, std::move(solid));
                if (csgGroupCursor < csgGroupMembers.size()) return false;
            }
            stage = Stage::Finalize;
        }

        if (stage == Stage::Finalize) {
            result = buildRoomsPrepared(*scene, std::move(ids), std::move(world),
                                        std::move(cavities), csgGroups->p, zoneGroups->p,
                                        std::move(roomInfos), std::move(preparedZoneGrid),
                                        std::move(preparedZoneLargeRooms), preparedZoneCount,
                                        std::move(preparedCsgGroups));
            stage = Stage::Complete;
            return true;
        }
        return stage == Stage::Complete;
    }

    bool complete() const { return stage == Stage::Complete; }

    float progress() const {
        const float count = (float)std::max<size_t>(1, ids.size());
        switch (stage) {
            case Stage::Inputs: return 0.15f * (float)cursor / count;
            case Stage::Shapes: return 0.15f + 0.20f * (float)cursor / count;
            case Stage::PairSetup: return 0.35f;
            case Stage::Pairs: return 0.35f + 0.45f * (float)outerCursor / (float)std::max<size_t>(1, sweep.size());
            case Stage::ZoneIds: return 0.80f + 0.04f * (float)cursor / count;
            case Stage::RoomInfos: return 0.84f + 0.04f * (float)cursor / count;
            case Stage::ZoneGrid: return 0.88f + 0.06f * (float)cursor / count;
            case Stage::CsgGroups: return 0.94f + 0.04f * (float)csgGroupCursor / (float)std::max<size_t>(1, csgGroupMembers.size());
            case Stage::Finalize: return 0.99f;
            case Stage::Complete: return 1.f;
            default: return 0.f;
        }
    }

    void reset() {
        scene = nullptr;
        ids.clear(); world.clear(); cavities.clear();
        outerShapes.clear(); innerShapes.clear(); sweep.clear();
        roomZones.clear(); roomInfos.clear(); preparedZoneGrid.clear();
        preparedZoneLargeRooms.clear(); zoneIds.clear(); preparedZoneCount = 0;
        csgGroupMembers.clear(); preparedCsgGroups.clear(); csgGroupCursor = 0;
        csgGroups.reset(); zoneGroups.reset();
        cursor = 0; pairCursor = 0; outerCursor = 0; innerCursor = 0;
        stage = Stage::Idle;
        result.reset();
    }
};

// Пересобирает комнаты, если они изменились (по хэшу). throttle: в редакторе при перетаскивании не чаще раза в 250 мс.
inline void ensureRooms(Scene& s, bool throttle = false) {
    static std::chrono::steady_clock::time_point last{};
    const auto now = std::chrono::steady_clock::now();

    // Проверку сигнатуры тоже ограничиваем по частоте: она обходит все комнаты
    // и вычисляет мировые матрицы. Physics и Renderer вызывают эту функцию
    // независимо, поэтому throttle должен срабатывать до roomSignature().
    if (throttle && s.rooms && last.time_since_epoch().count() &&
        now - last < std::chrono::milliseconds(250))
        return;

    if (throttle && s.rooms) last = now;

    const uint64_t sig = roomSignature(s);
    static const uint64_t emptySig = 1469598103934665603ull;
    if (sig == s.roomSig && (s.rooms || sig == emptySig)) return;
    if (sig == emptySig) { s.rooms.reset(); s.roomSig = sig; return; }

    s.rooms = buildRooms(s);
    s.roomSig = sig;
    last = now;
}
