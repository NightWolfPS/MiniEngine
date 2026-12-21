#pragma once
#include "Scene.hpp"
#include "Mesh.hpp"
#include <algorithm>
#include <cmath>
#include <cfloat>

// Ориентированная коробка: центр, три оси (повороты объекта) и половины размеров (масштаб объекта).
struct Obb { glm::vec3 c, u[3], h; };

// Выпуклый коллайдер любой формы: центр, поворот, масштаб + данные меша (вершины / эллипсоид).
struct Shape {
    glm::vec3 c{0}; glm::mat3 R{1.f}; glm::vec3 s{1}; const MeshData* md = nullptr; float bound = 1;
    glm::vec3 support(glm::vec3 d) const {            // самая дальняя точка фигуры в направлении d
        glm::vec3 dl = glm::transpose(R) * d;
        if (md->ellipsoid) {
            glm::vec3 h = s * 0.5f, w = h * dl; float l = glm::length(w);
            return l < 1e-12f ? c : c + R * (h * w / l);
        }
        glm::vec3 w = s * dl; float best = -FLT_MAX; const glm::vec3* bp = &md->hull[0];
        for (auto& v : md->hull) { float t = glm::dot(v, w); if (t > best) { best = t; bp = &v; } }
        return c + R * (s * (*bp));
    }
};

// GJK + EPA: пересечение двух выпуклых фигур, нормаль и глубина проникновения.
namespace gjk {
using V = glm::vec3;
struct Simplex { V p[4]; int n = 0; void push(V a) { for (int i = 3; i > 0; i--) p[i] = p[i - 1]; p[0] = a; n = std::min(n + 1, 4); } };
inline V sup(const Shape& A, const Shape& B, V d) { return A.support(d) - B.support(-d); }
inline bool line(Simplex& s, V& d) {
    V a = s.p[0], b = s.p[1], ab = b - a, ao = -a;
    if (glm::dot(ab, ao) > 0) d = glm::cross(glm::cross(ab, ao), ab); else { s.n = 1; d = ao; }
    return false;
}
inline bool triangle(Simplex& s, V& d) {
    V a = s.p[0], b = s.p[1], c = s.p[2], ab = b - a, ac = c - a, ao = -a, abc = glm::cross(ab, ac);
    if (glm::dot(glm::cross(abc, ac), ao) > 0) {
        if (glm::dot(ac, ao) > 0) { s.p[1] = c; s.n = 2; d = glm::cross(glm::cross(ac, ao), ac); }
        else { s.n = 2; return line(s, d); }
    } else if (glm::dot(glm::cross(ab, abc), ao) > 0) { s.n = 2; return line(s, d); }
    else if (glm::dot(abc, ao) > 0) d = abc;
    else { s.p[1] = c; s.p[2] = b; d = -abc; }
    return false;
}
inline bool tetra(Simplex& s, V& d) {
    V a = s.p[0], b = s.p[1], c = s.p[2], dd = s.p[3], ab = b - a, ac = c - a, ad = dd - a, ao = -a;
    V abc = glm::cross(ab, ac), acd = glm::cross(ac, ad), adb = glm::cross(ad, ab);
    if (glm::dot(abc, ao) > 0) { s.n = 3; return triangle(s, d); }
    if (glm::dot(acd, ao) > 0) { s.p[1] = c; s.p[2] = dd; s.n = 3; return triangle(s, d); }
    if (glm::dot(adb, ao) > 0) { s.p[1] = dd; s.p[2] = b; s.n = 3; return triangle(s, d); }
    return true;
}
inline bool run(const Shape& A, const Shape& B, Simplex& s) {
    V d = A.c - B.c; if (glm::dot(d, d) < 1e-12f) d = V(1, 0, 0);
    s.n = 0; s.push(sup(A, B, d)); d = -s.p[0];
    for (int it = 0; it < 64; it++) {
        if (glm::dot(d, d) < 1e-14f) {   // начало координат лежит на симплексе (касание/симметрия) — строим направление, чтобы дорасти до тетраэдра
            if (s.n == 2) { V ab = s.p[1] - s.p[0]; V ax = std::abs(ab.x) < 0.9f * glm::length(ab) ? V(1, 0, 0) : V(0, 1, 0); d = glm::cross(ab, ax); }
            else if (s.n == 3) d = glm::cross(s.p[1] - s.p[0], s.p[2] - s.p[0]);
            else d = V(1, 0, 0);
            if (glm::dot(d, d) < 1e-14f) return false;
        }
        V a = sup(A, B, d); if (glm::dot(a, d) < -1e-6f) return false;
        s.push(a);
        bool r = s.n == 2 ? line(s, d) : s.n == 3 ? triangle(s, d) : tetra(s, d);
        if (r) return true;
    }
    return false;
}
// Нормали граней ориентируются от внутренней точки ip (а не от начала координат) — так EPA устойчив и при касании.
inline void faceNormals(const std::vector<V>& pts, const std::vector<size_t>& faces, V ip, std::vector<glm::vec4>& out, size_t& minFace) {
    out.clear(); float md = FLT_MAX; minFace = 0;
    for (size_t i = 0; i < faces.size(); i += 3) {
        V a = pts[faces[i]], b = pts[faces[i + 1]], c = pts[faces[i + 2]], n = glm::cross(b - a, c - a); float l = glm::length(n);
        float dist = FLT_MAX; if (l > 1e-12f) { n /= l; if (glm::dot(n, a - ip) < 0) n = -n; dist = glm::dot(n, a); } else n = V(0);
        out.push_back(glm::vec4(n, dist)); if (dist < md) { minFace = i / 3; md = dist; }
    }
}
inline void addEdge(std::vector<std::pair<size_t, size_t>>& e, const std::vector<size_t>& f, size_t a, size_t b) {
    auto it = std::find(e.begin(), e.end(), std::make_pair(f[b], f[a]));
    if (it != e.end()) e.erase(it); else e.emplace_back(f[a], f[b]);
}
// normal: нормаль выталкивания от B к A
inline bool epa(const Shape& A, const Shape& B, Simplex sx, V& normal, float& depth) {
    std::vector<V> poly(sx.p, sx.p + 4);
    std::vector<size_t> faces = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};
    V ip = (poly[0] + poly[1] + poly[2] + poly[3]) * 0.25f;
    std::vector<glm::vec4> normals; size_t minFace; faceNormals(poly, faces, ip, normals, minFace);
    V minN(0, 1, 0); float minD = 0;
    for (int iter = 0; iter < 80; iter++) {
        minN = V(normals[minFace]); minD = normals[minFace].w;
        if (minD == FLT_MAX) return false;
        V s = sup(A, B, minN); float sd = glm::dot(minN, s);
        if (std::abs(sd - minD) < 1e-3f) break;
        std::vector<std::pair<size_t, size_t>> edges;
        for (size_t i = 0; i < normals.size(); i++) {
            if (normals[i].w != FLT_MAX && glm::dot(V(normals[i]), s) - normals[i].w > 1e-6f) {
                size_t f = i * 3; addEdge(edges, faces, f, f + 1); addEdge(edges, faces, f + 1, f + 2); addEdge(edges, faces, f + 2, f);
                faces[f + 2] = faces.back(); faces.pop_back(); faces[f + 1] = faces.back(); faces.pop_back(); faces[f] = faces.back(); faces.pop_back();
                normals[i] = normals.back(); normals.pop_back(); i--;
            }
        }
        if (edges.empty()) break;
        std::vector<size_t> nf; for (auto& e : edges) { nf.push_back(e.first); nf.push_back(e.second); nf.push_back(poly.size()); }
        poly.push_back(s);
        std::vector<glm::vec4> nn; size_t nMin; faceNormals(poly, nf, ip, nn, nMin);
        float oldMin = FLT_MAX; for (size_t i = 0; i < normals.size(); i++) if (normals[i].w < oldMin) { oldMin = normals[i].w; minFace = i; }
        if (nn[nMin].w < oldMin) minFace = nMin + normals.size();
        faces.insert(faces.end(), nf.begin(), nf.end()); normals.insert(normals.end(), nn.begin(), nn.end());
    }
    normal = -minN; depth = std::max(minD, 0.f) + 1e-3f; return true;
}
}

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

    // Универсальная коллизия двух сущностей (учитывает форму, поворот и масштаб)
    static bool collide(const Entity& A, const Entity& B, glm::vec3& n, float& depth) {
        if (isBoxShape(A) && isBoxShape(B)) return sat(obbOf(A), obbOf(B), n, depth);
        Shape a = shapeOf(A, A.pos), b = shapeOf(B, B.pos);
        if (glm::length(a.c - b.c) > a.bound + b.bound) return false;
        gjk::Simplex sx;
        if (!gjk::run(a, b, sx) || sx.n < 4) return false;
        return gjk::epa(a, b, sx, n, depth);
    }

    void step(float dt) {
        std::vector<int> ids;
        for (auto& [k, e] : s.ents) if (e.body && e.parent < 0) ids.push_back(k);
        for (int id : ids) {
            Entity& e = s.ents[id]; e.grounded = false;
            if (!e.dynamic) continue;
            e.vel += gravity * dt; e.pos += e.vel * dt;
        }
        for (int it = 0; it < 3; it++)
            for (int a : ids) {
                Entity& A = s.ents[a]; if (!A.dynamic) continue;
                for (int b : ids) {
                    if (a == b) continue;
                    Entity& B = s.ents[b];
                    if (B.dynamic && b < a) continue;                  // пару двух динамических обрабатываем один раз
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
                        float f = 1 - std::min(1.f, 6 * dt); A.vel.x *= f; A.vel.z *= f;
                    }
                }
            }
    }

    // Луч: коробки — по слабам, остальные формы — по треугольникам их меша. Возвращает id попавшей сущности или -1.
    int raycast(glm::vec3 o, glm::vec3 d, float maxd, int ignore, float& tOut) {
        int best = -1; float bt = maxd;
        for (auto& [k, e] : s.ents) {
            if (!e.body || k == ignore || e.parent >= 0) continue;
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
        tOut = bt; return best;
    }
};
