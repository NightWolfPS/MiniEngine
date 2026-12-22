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

struct RoomBucket {            // часть геометрии комнаты с одним материалом: (комната, снаружи/внутри, слот) в одной зоне
    int ent = 0, kind = 0, slot = 0, zone = 0;   // kind: 0 = наружная поверхность, 1 = внутренняя
    std::vector<float> v;                        // вершины в МИРОВЫХ координатах: pos(3) normal(3) uv(2)
    uint64_t cacheKey = 0, geometryHash = 0;
    glm::vec3 lo{1e30f}, hi{-1e30f};
};
struct RoomTri { glm::vec3 p[3]; glm::vec3 n; int ent; };
struct RoomInfo {              // полость комнаты — для проверки «точка внутри»
    int ent = 0, zone = 0; Entity cav; glm::mat3 R{1.f}; glm::vec3 center{0}; float volume = 0, bound = 0; std::vector<glm::vec2> facets; float ringR = 0.35f, tubeR = 0.15f;
};
struct RoomData {
    uint64_t version = 0;
    std::vector<RoomBucket> buckets; std::vector<RoomTri> tris; std::vector<RoomInfo> rooms; int zones = 0;
    // Неизменившиеся группы CSG переживают пересборку RoomData без повторных boolean-операций.
    std::unordered_map<uint64_t, std::shared_ptr<const csg::Solid>> csgGroups;
    float cell = 2.f; std::unordered_map<long long, std::vector<int>> grid;

    // Отдельный более крупный индекс для поиска комнат, содержащих точку.
    // Индексы за пределами упаковываемого диапазона и чрезмерно большие комнаты
    // проверяются через zoneLargeRooms, чтобы не терять корректность.
    static constexpr float zoneCell = 8.f;
    std::unordered_map<uint64_t, std::vector<int>> zoneGrid;
    std::vector<int> zoneLargeRooms;

    static long long key(int x, int y, int z) { return ((long long)(x + 4096) << 40) ^ ((long long)(y + 4096) << 20) ^ (long long)(z + 4096); }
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

        const int x = (int)std::floor(p.x / zoneCell);
        const int y = (int)std::floor(p.y / zoneCell);
        const int zz = (int)std::floor(p.z / zoneCell);
        uint64_t k = 0;
        if (zoneKey(x, y, zz, k)) {
            auto it = zoneGrid.find(k);
            if (it != zoneGrid.end()) for (int index : it->second) testRoom(index);
        }
        for (int index : zoneLargeRooms) testRoom(index);
        return z;
    }
};

// ---------------------------------------------------------------------------------------------------------------
inline Entity innerEntityOf(const Entity& e) {              // полость = тот же примитив, уменьшенный на толщину стены
    Entity i = e; i.room = false; i.faces = Faces{}; i.innerFaces = Faces{}; float w = std::max(0.02f, e.wall);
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
    if (glm::length(a.c - b.c) > a.bound + b.bound) return false;
    gjk::Simplex sx; return gjk::run(a, b, sx) && sx.n == 4;
}
struct DSU { std::vector<int> p; explicit DSU(int n) : p(n) { for (int i = 0; i < n; i++) p[i] = i; } int f(int x) { return p[x] == x ? x : p[x] = f(p[x]); } void u(int a, int b) { p[f(a)] = f(b); } };

// Поверхность примитива в мировых координатах как набор треугольников с тегами; обход выровнен по нормалям (наружу)
inline csg::Solid surface(const Entity& src, const glm::mat4& W, int tag0) {
    const MeshData& m = getMesh(src); csg::Solid out; glm::mat4 M = W * glm::scale(glm::mat4(1), glm::abs(src.scale)); glm::mat3 NM = glm::transpose(glm::inverse(glm::mat3(M)));
    for (size_t i = 0; i + 23 < m.v.size(); i += 24) {
        int vi = (int)(i / 8), slot = 0; for (int s = 0; s < 6; s++) if (vi >= m.first[s] && vi < m.first[s] + m.count[s]) slot = s;
        csg::Poly p; p.tag = tag0 + slot; glm::dvec3 nsum(0);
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
    }
    return h;
}

inline std::shared_ptr<RoomData> buildRooms(Scene& s) {
    using namespace roomsdetail;
    auto rd = std::make_shared<RoomData>(); static uint64_t ver = 0; rd->version = ++ver;
    std::vector<int> ids; for (auto& [k, e] : s.ents) if (e.room && e.type == "mesh" && e.mesh != "none") ids.push_back(k);
    std::sort(ids.begin(), ids.end()); int n = (int)ids.size(); if (n == 0) return rd;
    std::vector<glm::mat4> W(n); std::vector<Entity> cav(n);
    for (int i = 0; i < n; i++) { W[i] = s.worldNoAlloc(s.ents[ids[i]]); cav[i] = innerEntityOf(s.ents[ids[i]]); }

    // Группы сшивки и зоны света. Сначала sweep-and-prune по X:
    // пары с непересекающимися интервалами ограничивающих сфер заведомо
    // не могут пройти исходную проверку overlap() и не требуют запуска GJK.
    DSU csgG(n), zoneG(n);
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
            if (overlap(innerShapes[i], innerShapes[j])) zoneG.u(i, j);
        }
    }
    std::map<int, int> zoneId; rd->zones = 0;
    for (int i = 0; i < n; i++) { int r = zoneG.f(i); if (!zoneId.count(r)) zoneId[r] = ++rd->zones; }
    for (int i = 0; i < n; i++) {
        RoomInfo ri; ri.ent = ids[i]; ri.zone = zoneId[zoneG.f(i)]; ri.cav = cav[i]; ri.R = glm::mat3(W[i]); ri.center = glm::vec3(W[i][3]);
        glm::vec3 sc = glm::abs(cav[i].scale); ri.volume = sc.x * sc.y * sc.z;
        ri.bound = shapeFor(cav[i], W[i], 0.f).bound;
        int N = std::max(3, std::min(64, cav[i].sides)); const float PI = 3.14159265358979f;
        for (int k = 0; k < N; k++) { float ph = 2 * PI * k / N; ri.facets.push_back(glm::vec2(std::sin(ph), std::cos(ph))); }
        if (cav[i].mesh == "torus") { ri.tubeR = 0.5f * std::max(0.05f, std::min(0.95f, cav[i].inner)); ri.ringR = cav[i].ringR > 0 ? cav[i].ringR : 0.5f - ri.tubeR; }
        rd->rooms.push_back(ri);
    }

    // Индексируем консервативные AABB ограничивающих сфер полостей.
    // Точка внутри комнаты обязательно попадает в одну из этих ячеек.
    // Ограничение числа ячеек защищает от гигантских комнат и плохих сцен.
    constexpr uint64_t MAX_ZONE_CELLS_PER_ROOM = 4096;
    for (int i = 0; i < (int)rd->rooms.size(); ++i) {
        const RoomInfo& room = rd->rooms[i];
        const glm::vec3 radius(room.bound);
        const glm::vec3 lo = room.center - radius;
        const glm::vec3 hi = room.center + radius;
        const int x0 = (int)std::floor(lo.x / RoomData::zoneCell);
        const int x1 = (int)std::floor(hi.x / RoomData::zoneCell);
        const int y0 = (int)std::floor(lo.y / RoomData::zoneCell);
        const int y1 = (int)std::floor(hi.y / RoomData::zoneCell);
        const int z0 = (int)std::floor(lo.z / RoomData::zoneCell);
        const int z1 = (int)std::floor(hi.z / RoomData::zoneCell);
        const uint64_t nx = (uint64_t)(x1 - (int64_t)x0 + 1);
        const uint64_t ny = (uint64_t)(y1 - (int64_t)y0 + 1);
        const uint64_t nz = (uint64_t)(z1 - (int64_t)z0 + 1);
        if (nx == 0 || ny == 0 || nz == 0 ||
            nx > MAX_ZONE_CELLS_PER_ROOM ||
            ny > MAX_ZONE_CELLS_PER_ROOM / nx ||
            nz > MAX_ZONE_CELLS_PER_ROOM / (nx * ny)) {
            rd->zoneLargeRooms.push_back(i);
            continue;
        }

        bool valid = true;
        for (int x = x0; x <= x1 && valid; ++x)
            for (int y = y0; y <= y1 && valid; ++y)
                for (int z = z0; z <= z1; ++z) {
                    uint64_t key = 0;
                    if (!RoomData::zoneKey(x, y, z, key)) { valid = false; break; }
                    rd->zoneGrid[key].push_back(i);
                }
        if (!valid) {
            // При выходе за диапазон удаляем частичные записи и проверяем комнату
            // через отдельный список, не допуская пропуска зоны.
            for (auto it = rd->zoneGrid.begin(); it != rd->zoneGrid.end();) {
                auto& entries = it->second;
                entries.erase(std::remove(entries.begin(), entries.end(), i), entries.end());
                if (entries.empty()) it = rd->zoneGrid.erase(it);
                else ++it;
            }
            rd->zoneLargeRooms.push_back(i);
        }
    }

    // Геометрия каждой группы. Ключ зависит от состава группы и всех данных,
    // влияющих на CSG. При движении одной комнаты пересчитывается только её группа.
    std::map<int, std::vector<int>> groups; for (int i = 0; i < n; i++) groups[csgG.f(i)].push_back(i);
    const auto previousRooms = s.rooms;
    auto groupSignature = [&](const std::vector<int>& mem) {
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
            mix(&W[i], sizeof(W[i]));
        }
        return h;
    };
    std::vector<std::shared_ptr<const csg::Solid>> allGroups;
    allGroups.reserve(groups.size());
    for (auto& [root, mem] : groups) {
        const uint64_t key = groupSignature(mem);
        if (previousRooms) {
            auto cached = previousRooms->csgGroups.find(key);
            if (cached != previousRooms->csgGroups.end()) {
                rd->csgGroups.emplace(key, cached->second);
                allGroups.push_back(cached->second);
                continue;
            }
        }

        auto outerOf = [&](int i) { return surface(s.ents[ids[i]], W[i], ids[i] * 16 + 0); };
        auto innerOf = [&](int i) { return surface(cav[i], W[i], ids[i] * 16 + 8); };
        csg::Solid result;
        if (mem.size() == 1) {   // одна комната: наружная поверхность + перевёрнутая внутренняя
            csg::Solid o = outerOf(mem[0]), in = innerOf(mem[0]); for (auto& p : in) p.flip();
            result.insert(result.end(), o.begin(), o.end()); result.insert(result.end(), in.begin(), in.end());
        } else {                 // сшивка: тело = (объединение внешних) − (объединение полостей)
            csg::Solid A = outerOf(mem[0]), B = innerOf(mem[0]);
            for (size_t k = 1; k < mem.size(); k++) { A = csg::unite(A, outerOf(mem[k])); B = csg::unite(B, innerOf(mem[k])); }
            result = csg::subtract(A, B);
        }
        auto shared = std::make_shared<const csg::Solid>(std::move(result));
        rd->csgGroups.emplace(key, shared);
        allGroups.push_back(std::move(shared));
    }

    // треугольники -> корзины по (комната, поверхность, слот, зона) + коллизионные треугольники
    std::map<std::tuple<int, int, int, int>, size_t> bidx;
    for (const auto& group : allGroups) for (const auto& p : *group) for (size_t i = 1; i + 1 < p.v.size(); i++) {
        const csg::Vtx* tv[3] = {&p.v[0], &p.v[i], &p.v[i + 1]};
        glm::dvec3 g = glm::cross(tv[1]->p - tv[0]->p, tv[2]->p - tv[0]->p); double area2 = glm::length(g); if (area2 < 1e-9) continue;
        int ent = p.tag >> 4, kind = (p.tag >> 3) & 1, slot = p.tag & 7; glm::dvec3 gn = g / area2;
        glm::vec3 cen = glm::vec3((tv[0]->p + tv[1]->p + tv[2]->p) / 3.0);
        int zone = rd->zoneAt(cen + glm::vec3(gn) * 0.03f);                  // зона = воздух перед поверхностью
        auto kk = std::make_tuple(ent, kind, slot, zone); auto it = bidx.find(kk);
        if (it == bidx.end()) { it = bidx.emplace(kk, rd->buckets.size()).first; RoomBucket b; b.ent = ent; b.kind = kind; b.slot = slot; b.zone = zone; rd->buckets.push_back(b); }
        RoomBucket& b = rd->buckets[it->second];
        for (int k = 0; k < 3; k++) {
            glm::vec3 pos = glm::vec3(tv[k]->p); glm::vec3 nn = glm::vec3(tv[k]->n);
            if (glm::dot(nn, glm::vec3(gn)) < 0) nn = -nn;                       // нормали согласуем с обходом (после булевых операций)
            b.v.insert(b.v.end(), {pos.x, pos.y, pos.z, nn.x, nn.y, nn.z, (float)tv[k]->uv.x, (float)tv[k]->uv.y});
            b.lo = glm::min(b.lo, pos); b.hi = glm::max(b.hi, pos);
        }
        const Entity* ee = s.get(ent);
        if (ee && ee->body) { RoomTri t; for (int k = 0; k < 3; k++) t.p[k] = glm::vec3(tv[k]->p); t.n = glm::vec3(gn); t.ent = ent; rd->tris.push_back(t); }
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
        mixIdentity(&b.slot, sizeof(b.slot)); mixIdentity(&b.zone, sizeof(b.zone));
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
