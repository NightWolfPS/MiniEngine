#pragma once
#include "Scene.hpp"
#include "Mesh.hpp"
#include "Gjk.hpp"
#include "Rooms.hpp"
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

// Ориентированная коробка: центр, три оси (повороты объекта) и половины размеров (масштаб объекта).
struct Obb { glm::vec3 c, u[3], h; };

struct PhysicsCell {
    int x = 0, y = 0, z = 0;
    bool operator==(const PhysicsCell& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct PhysicsCellHash {
    size_t operator()(const PhysicsCell& c) const {
        size_t h = std::hash<int>{}(c.x);
        h ^= std::hash<int>{}(c.y) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(c.z) + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};

// Физика: гравитация + коллизии выпуклых форм (коробки — SAT, остальное — GJK/EPA), импульсы, отскок, трение, рейкаст.
// Ограничения: нет вращательной динамики (тела скользят, а не катятся/кувыркаются); тор сталкивается как выпуклая оболочка.
struct Physics {
    Scene& s;
    glm::vec3 gravity{0, -20, 0};
    explicit Physics(Scene& sc) : s(sc) {}

    static Obb obbOf(const Entity& e, glm::vec3 center) {
        Obb b; b.c = center; glm::mat3 R = e.lockrot ? glm::mat3(1.f) : Scene::rotMat(e);
        for (int i = 0; i < 3; i++) b.u[i] = R[i];
        b.h = glm::abs(e.scale) * 0.5f; return b;
    }
    static Obb obbOf(const Entity& e) { return obbOf(e, e.pos); }
    static Shape shapeOf(const Entity& e, glm::vec3 center) {
        Shape sh; sh.md = &getMesh(e); sh.c = center; sh.R = e.lockrot ? glm::mat3(1.f) : Scene::rotMat(e);
        sh.s = glm::max(glm::abs(e.scale), glm::vec3(1e-4f)); sh.bound = sh.md->bound * std::max(sh.s.x, std::max(sh.s.y, sh.s.z)); return sh;
    }

    // Тест пересечения двух OBB по 15 осям. n = нормаль выталкивания от B к A, depth = глубина проникновения.
    static bool sat(const Obb& A, const Obb& B, glm::vec3& nOut, float& depth) {
        glm::vec3 t = A.c - B.c; float best = 1e30f, bestPen = 0; glm::vec3 bestL(0, 1, 0);
        auto test = [&](glm::vec3 L, bool cross) -> bool {
            float ra = 0, rb = 0;
            for (int i = 0; i < 3; i++) { ra += A.h[i] * std::abs(glm::dot(A.u[i], L)); rb += B.h[i] * std::abs(glm::dot(B.u[i], L)); }
            float d = glm::dot(t, L), pen = ra + rb - std::abs(d);
            if (pen <= 0) return false;
            float score = cross ? pen * 1.05f + 0.001f : pen;      // предпочитаем оси граней осям рёбер
            if (score < best) { best = score; bestPen = pen; bestL = d >= 0 ? L : -L; }
            return true;
        };
        for (int i = 0; i < 3; i++) if (!test(A.u[i], false)) return false;
        for (int i = 0; i < 3; i++) if (!test(B.u[i], false)) return false;
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
            glm::vec3 c = glm::cross(A.u[i], B.u[j]); float len = glm::length(c);
            if (len < 1e-4f) continue;
            if (!test(c / len, true)) return false;
        }
        nOut = bestL; depth = bestPen; return true;
    }

    // Swept SAT for a translating OBB against a fixed OBB.
    static bool sweepObb(const Obb& moving, const Obb& fixed, glm::vec3 velocity, float maxTime, float& timeOut, glm::vec3& normalOut) {
        const glm::vec3 delta = moving.c - fixed.c;
        float enter = -FLT_MAX, leave = maxTime; glm::vec3 enterNormal(0.f);
        auto testAxis = [&](glm::vec3 axis) -> bool {
            const float len2 = glm::dot(axis, axis); if (len2 < 1e-10f) return true;
            axis /= std::sqrt(len2); float ra = 0.f, rb = 0.f;
            for (int i = 0; i < 3; ++i) { ra += moving.h[i] * std::abs(glm::dot(moving.u[i], axis)); rb += fixed.h[i] * std::abs(glm::dot(fixed.u[i], axis)); }
            const float radius = ra + rb, distance = glm::dot(delta, axis), speed = glm::dot(velocity, axis);
            if (std::abs(speed) < 1e-8f) return std::abs(distance) <= radius;
            float t0 = (-radius - distance) / speed, t1 = (radius - distance) / speed;
            if (t0 > t1) std::swap(t0, t1);
            glm::vec3 n0 = distance + speed * t0 < 0.f ? -axis : axis;
            if (t0 > enter) { enter = t0; enterNormal = n0; }
            leave = std::min(leave, t1); return enter <= leave;
        };
        for (int i = 0; i < 3; ++i) if (!testAxis(moving.u[i])) return false;
        for (int i = 0; i < 3; ++i) if (!testAxis(fixed.u[i])) return false;
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) if (!testAxis(glm::cross(moving.u[i], fixed.u[j]))) return false;
        if (leave < 0.f || enter < 0.f || enter > maxTime || glm::dot(enterNormal, enterNormal) < 1e-10f) return false;
        if (enter < 1e-6f && glm::dot(velocity, enterNormal) >= 0.f) return false;
        timeOut = std::max(0.f, enter); normalOut = enterNormal; return true;
    }

    // Универсальная коллизия двух сущностей (учитывает форму, поворот и масштаб)
    static bool collide(const Entity& A, const Entity& B, glm::vec3& n, float& depth) {
        if (isBoxShape(A) && isBoxShape(B)) return sat(obbOf(A), obbOf(B), n, depth);
        Shape a = shapeOf(A, A.pos), b = shapeOf(B, B.pos);
        if (glm::length(a.c - b.c) > a.bound + b.bound) return false;
        gjk::Simplex sx;
        if (!gjk::run(a, b, sx) || sx.n < 4) return false;
        return gjk::epa(a, b, sx, n, depth);
    }

    // Столкновение тела со стенами комнат: каждый треугольник стены — плоская выпуклая фигура (GJK/EPA)
    void collideRooms(Entity& A, float dt) {
        if (!s.rooms || s.rooms->tris.empty()) return;
        Shape a = shapeOf(A, A.pos); static thread_local std::vector<int> cand;
        s.rooms->query(a.c - glm::vec3(a.bound + 0.05f), a.c + glm::vec3(a.bound + 0.05f), cand);
        for (int id : cand) {
            const RoomTri& t = s.rooms->tris[id]; glm::vec3 c = (t.p[0] + t.p[1] + t.p[2]) / 3.f;
            float tr = std::max(glm::length(t.p[0] - c), std::max(glm::length(t.p[1] - c), glm::length(t.p[2] - c)));
            if (glm::length(c - A.pos) > a.bound + tr) continue;
            Shape tri; tri.pts = t.p; tri.npts = 3; tri.c = c; a.c = A.pos;
            gjk::Simplex sx; if (!gjk::run(a, tri, sx) || sx.n < 4) continue;
            glm::vec3 n; float d; if (!gjk::epa(a, tri, sx, n, d) || d > 2.f * a.bound) continue;
            A.pos += n * d;
            float rel = glm::dot(A.vel, n);
            if (rel < 0) A.vel -= n * rel * (1.f + (rel < -1.5f ? 0.2f : 0.f));
            if (n.y > 0.5f) { A.grounded = true; float f = 1 - std::min(1.f, 6 * dt); A.vel.x *= f; A.vel.z *= f; }
        }
    }

    void step(float dt) {
        if (!std::isfinite(dt) || dt <= 0.f) return;
        ensureRooms(s);
        std::vector<int> ids;
        for (auto& [k, e] : s.ents) if (e.body && e.parent < 0 && !e.room) ids.push_back(k);   // комнаты — не выпуклые тела (см. collideRooms)
        float maxTravel = 0.f;
        for (int id : ids) {
            Entity& e = s.ents[id]; e.grounded = false;
            if (!e.dynamic) continue;
            e.mass = std::isfinite(e.mass) ? std::clamp(e.mass, 1e-4f, 1e6f) : 1.f;
            const float travel = (glm::length(e.vel) + glm::length(gravity) * dt) * dt;
            if (std::isfinite(travel)) maxTravel = std::max(maxTravel, travel);
        }
        constexpr float MAX_TRAVEL_PER_SUBSTEP = 0.10f;
        constexpr int MAX_PHYSICS_SUBSTEPS = 256;
        const float requestedSubsteps = maxTravel / MAX_TRAVEL_PER_SUBSTEP;
        const int substeps = requestedSubsteps >= (float)MAX_PHYSICS_SUBSTEPS
            ? MAX_PHYSICS_SUBSTEPS : std::max(1, (int)std::ceil(requestedSubsteps));
        const float subDt = dt / (float)substeps;
        std::unordered_map<int, float> bodyRadii;
        bodyRadii.reserve(ids.size());
        std::vector<int> staticIds;
        for (int id : ids) {
            const Entity& e = s.ents[id];
            const MeshData& md = getMesh(e);
            const glm::vec3 sc = glm::abs(e.scale);
            bodyRadii.emplace(id, md.bound * std::max(sc.x, std::max(sc.y, sc.z)));
            if (!e.dynamic) staticIds.push_back(id);
        }
        auto bodyRadius = [&](int id) { return bodyRadii[id]; };
        for (int substep = 0; substep < substeps; ++substep) {
            for (int id : ids) {
                Entity& e = s.ents[id]; if (!e.dynamic) continue;
                e.vel += gravity * subDt; float remaining = subDt;
                for (int sweep = 0; isBoxShape(e) && sweep < 3 && remaining > 1e-6f; ++sweep) {
                    float earliest = remaining; glm::vec3 hitNormal(0.f); bool hit = false;
                    for (int otherId : staticIds) {
                        const Entity& obstacle = s.ents[otherId];
                        if (!isBoxShape(obstacle)) continue;
                        const glm::vec3 path = obstacle.pos - e.pos;
                        const float speed2 = glm::dot(e.vel, e.vel);
                        const float closestT = speed2 > 1e-10f ? std::clamp(glm::dot(path, e.vel) / speed2, 0.f, remaining) : 0.f;
                        const glm::vec3 closest = e.pos + e.vel * closestT;
                        const float broad = bodyRadius(id) + bodyRadius(otherId) + 0.05f;
                        const glm::vec3 offset = obstacle.pos - closest;
                        if (glm::dot(offset, offset) > broad * broad) continue;
                        float toi = 0.f; glm::vec3 n(0.f);
                        if (sweepObb(obbOf(e, e.pos), obbOf(obstacle), e.vel, remaining, toi, n) && toi <= earliest) { earliest = toi; hitNormal = n; hit = true; }
                    }
                    if (!hit) { e.pos += e.vel * remaining; remaining = 0.f; break; }
                    const float safeTime = std::max(0.f, earliest - 1e-4f); e.pos += e.vel * safeTime; remaining -= earliest;
                    const float vn = glm::dot(e.vel, hitNormal);
                    if (vn < 0.f) { const float restitution = vn < -1.5f ? 0.25f : 0.f; e.vel -= hitNormal * ((1.f + restitution) * vn); }
                    if (hitNormal.y > 0.5f) e.grounded = true;
                    if (earliest <= 1e-6f && std::abs(vn) < 1e-5f) break;
                }
                if (remaining > 1e-6f) e.pos += e.vel * remaining;
            }
        // Пространственная сетка тел: вместо полного перебора всех пар проверяем
        // только тела, чьи ограничивающие сферы попадают в общие ячейки.
        constexpr float GRID_CELL = 4.f;
        constexpr size_t MAX_BODY_CELLS = 4096;
        auto cellRange = [GRID_CELL](glm::vec3 p, float radius, int& x0, int& y0, int& z0, int& x1, int& y1, int& z1) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(radius)) return false;
            x0 = (int)std::floor((p.x - radius) / GRID_CELL);
            y0 = (int)std::floor((p.y - radius) / GRID_CELL);
            z0 = (int)std::floor((p.z - radius) / GRID_CELL);
            x1 = (int)std::floor((p.x + radius) / GRID_CELL);
            y1 = (int)std::floor((p.y + radius) / GRID_CELL);
            z1 = (int)std::floor((p.z + radius) / GRID_CELL);
            return true;
        };
        for (int it = 0; it < 3; it++) {
            std::unordered_map<PhysicsCell, std::vector<int>, PhysicsCellHash> grid;
            std::vector<int> oversized;
            grid.reserve(ids.size() * 2);
            for (int id : ids) {
                const Entity& e = s.ents[id];
                float radius = bodyRadius(id) + 0.05f;
                int x0, y0, z0, x1, y1, z1;
                if (!cellRange(e.pos, radius, x0, y0, z0, x1, y1, z1)) { oversized.push_back(id); continue; }
                size_t nx = (size_t)(x1 - x0 + 1), ny = (size_t)(y1 - y0 + 1), nz = (size_t)(z1 - z0 + 1);
                if (nx > MAX_BODY_CELLS || ny > MAX_BODY_CELLS || nz > MAX_BODY_CELLS ||
                    nx * ny > MAX_BODY_CELLS || nx * ny * nz > MAX_BODY_CELLS) {
                    oversized.push_back(id);
                    continue;
                }
                for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) for (int z = z0; z <= z1; z++)
                    grid[PhysicsCell{x, y, z}].push_back(id);
            }

            for (int a : ids) {
                Entity& A = s.ents[a]; if (!A.dynamic) continue;
                float radiusA = bodyRadius(a) + 0.05f;
                int x0, y0, z0, x1, y1, z1;
                std::unordered_set<int> candidates;
                if (!cellRange(A.pos, radiusA, x0, y0, z0, x1, y1, z1)) {
                    candidates.insert(ids.begin(), ids.end());
                } else {
                    size_t nx = (size_t)(x1 - x0 + 1), ny = (size_t)(y1 - y0 + 1), nz = (size_t)(z1 - z0 + 1);
                    if (nx > MAX_BODY_CELLS || ny > MAX_BODY_CELLS || nz > MAX_BODY_CELLS ||
                        nx * ny > MAX_BODY_CELLS || nx * ny * nz > MAX_BODY_CELLS) {
                        candidates.insert(ids.begin(), ids.end());
                    } else {
                        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) for (int z = z0; z <= z1; z++) {
                            auto itCell = grid.find(PhysicsCell{x, y, z});
                            if (itCell != grid.end()) candidates.insert(itCell->second.begin(), itCell->second.end());
                        }
                        candidates.insert(oversized.begin(), oversized.end());
                    }
                }
                std::vector<int> orderedCandidates(candidates.begin(), candidates.end());
                std::sort(orderedCandidates.begin(), orderedCandidates.end());
                for (int b : orderedCandidates) {
                    if (a == b) continue;
                    Entity& B = s.ents[b];
                    if (B.dynamic && b < a) continue;                  // пару двух динамических обрабатываем один раз
                    float radiusB = bodyRadius(b) + 0.05f;
                    glm::vec3 delta = A.pos - B.pos;
                    float broadRadius = radiusA + radiusB;
                    if (glm::dot(delta, delta) > broadRadius * broadRadius) continue;
                    glm::vec3 n; float depth;
                    if (!collide(A, B, n, depth)) continue;
                    float wa = B.dynamic ? B.mass / (A.mass + B.mass) : 1.f;
                    A.pos += n * depth * wa;
                    if (B.dynamic) B.pos -= n * depth * (1.f - wa);
                    float rel = glm::dot(A.vel, n) - (B.dynamic ? glm::dot(B.vel, n) : 0.f);
                    if (rel < 0) {
                        float e = rel < -1.5f ? 0.25f : 0.f;           // отскок только при сильном ударе
                        float j = -(1 + e) * rel;
                        if (B.dynamic) { j /= (1 / A.mass + 1 / B.mass); A.vel += n * j / A.mass; B.vel -= n * j / B.mass; }
                        else A.vel += n * j;
                    }
                    if (n.y > 0.5f) {                                   // стоим на поверхности (в т.ч. на наклонной)
                        A.grounded = true;
                        float f = 1 - std::min(1.f, 6 * subDt); A.vel.x *= f; A.vel.z *= f;
                    }
                }
                collideRooms(A, subDt);
            }
        }
        }
    }

    // Луч: коробки — по слабам, остальные формы — по треугольникам их меша. Возвращает id попавшей сущности или -1.
    int raycast(glm::vec3 o, glm::vec3 d, float maxd, int ignore, float& tOut) {
        int best = -1; float bt = maxd;
        for (auto& [k, e] : s.ents) {
            if (!e.body || k == ignore || e.parent >= 0 || e.room) continue;
            Obb b = obbOf(e); glm::mat3 Rt = glm::transpose(glm::mat3(b.u[0], b.u[1], b.u[2]));
            if (isBoxShape(e)) {
                glm::vec3 lo = Rt * (o - b.c), ld = Rt * d; float t0 = 0, t1 = bt; bool ok = true;
                for (int i = 0; i < 3 && ok; i++) {
                    if (std::abs(ld[i]) < 1e-8f) { if (lo[i] < -b.h[i] || lo[i] > b.h[i]) ok = false; }
                    else {
                        float a = (-b.h[i] - lo[i]) / ld[i], c = (b.h[i] - lo[i]) / ld[i]; if (a > c) std::swap(a, c);
                        t0 = std::max(t0, a); t1 = std::min(t1, c); if (t0 > t1) ok = false;
                    }
                }
                if (ok && t0 < bt) { bt = t0; best = k; }
                continue;
            }
            const MeshData& md = getMesh(e); glm::vec3 sc = glm::max(glm::abs(e.scale), glm::vec3(1e-4f));
            glm::vec3 lo = (Rt * (o - e.pos)) / sc, ld = (Rt * d) / sc;      // луч в единичном пространстве меша
            for (size_t i = 0; i + 23 < md.v.size(); i += 24) {              // 3 вершины * 8 float
                glm::vec3 p0(md.v[i], md.v[i + 1], md.v[i + 2]), p1(md.v[i + 8], md.v[i + 9], md.v[i + 10]), p2(md.v[i + 16], md.v[i + 17], md.v[i + 18]);
                glm::vec3 e1 = p1 - p0, e2 = p2 - p0, pv = glm::cross(ld, e2); float det = glm::dot(e1, pv);
                if (std::abs(det) < 1e-12f) continue;
                float inv = 1.f / det; glm::vec3 tv = lo - p0; float u = glm::dot(tv, pv) * inv; if (u < 0 || u > 1) continue;
                glm::vec3 qv = glm::cross(tv, e1); float v = glm::dot(ld, qv) * inv; if (v < 0 || u + v > 1) continue;
                float t = glm::dot(e2, qv) * inv; if (t > 0 && t < bt) { bt = t; best = k; }
            }
        }
        if (s.rooms && !s.rooms->tris.empty()) {
            // RoomData уже содержит сетку треугольников для физики; используем её и для raycast.
            glm::vec3 end = o + d * maxd;
            glm::vec3 lo = glm::min(o, end), hi = glm::max(o, end);
            static thread_local std::vector<int> roomCandidates;
            s.rooms->query(lo, hi, roomCandidates);
            for (int id : roomCandidates) {
                const RoomTri& t = s.rooms->tris[id];
                if (t.ent == ignore) continue;
                glm::vec3 e1 = t.p[1] - t.p[0], e2 = t.p[2] - t.p[0], pv = glm::cross(d, e2); float det = glm::dot(e1, pv);
                if (std::abs(det) < 1e-12f) continue;
                float inv = 1.f / det; glm::vec3 tv = o - t.p[0]; float u = glm::dot(tv, pv) * inv; if (u < 0 || u > 1) continue;
                glm::vec3 qv = glm::cross(tv, e1); float v = glm::dot(d, qv) * inv; if (v < 0 || u + v > 1) continue;
                float tt = glm::dot(e2, qv) * inv; if (tt > 0 && tt < bt) { bt = tt; best = t.ent; }
            }
        }
        tOut = bt; return best;
    }
};
