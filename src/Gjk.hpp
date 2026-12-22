#pragma once
#include "Scene.hpp"
#include "Mesh.hpp"
#include <algorithm>
#include <cmath>
#include <cfloat>

// Выпуклый коллайдер любой формы: центр, поворот, масштаб + данные меша (вершины / эллипсоид).
struct Shape {
    glm::vec3 c{0}; glm::mat3 R{1.f}; glm::vec3 s{1}; const MeshData* md = nullptr; float bound = 1;
    const glm::vec3* pts = nullptr; int npts = 0;      // если задано — фигура = выпуклая оболочка этих мировых точек (треугольник стены комнаты)
    glm::vec3 support(glm::vec3 d) const {            // самая дальняя точка фигуры в направлении d
        if (pts) { const glm::vec3* bp = pts; float best = glm::dot(pts[0], d); for (int i = 1; i < npts; i++) { float t = glm::dot(pts[i], d); if (t > best) { best = t; bp = pts + i; } } return *bp; }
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

