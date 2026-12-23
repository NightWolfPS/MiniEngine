#pragma once
// Булевы операции над многогранниками (объединение, вычитание) на основе BSP-деревьев.
// Всё считается в double. Точка на ребре при разрезании вычисляется в каноническом порядке концов, поэтому
// соседние полигоны получают бит-в-бит одинаковую вершину — в стенах не остаётся щелей (через них мог бы просочиться свет).
// Каждый полигон несёт тег (откуда он: комната, внешняя/внутренняя поверхность, слот материала) — он сохраняется при разрезании.
#include <glm/glm.hpp>
#include <vector>
#include <memory>
#include <cmath>
#include <algorithm>

namespace csg {
using V3 = glm::dvec3; using V2 = glm::dvec2;
constexpr double EPS = 1e-6;

struct Vtx { V3 p{0}; V3 n{0, 1, 0}; V2 uv{0}; };
struct Poly {
    std::vector<Vtx> v; int tag = 0; int surface = -1; V3 pn{0, 1, 0}; double pw = 0;
    void makePlane() {   // метод Ньюэлла: устойчив даже если первые три вершины почти на одной прямой
        V3 n(0), c(0);
        for (size_t i = 0; i < v.size(); i++) { const V3& a = v[i].p; const V3& b = v[(i + 1) % v.size()].p; n.x += (a.y - b.y) * (a.z + b.z); n.y += (a.z - b.z) * (a.x + b.x); n.z += (a.x - b.x) * (a.y + b.y); c += a; }
        double l = glm::length(n); pn = l > 1e-18 ? n / l : V3(0, 1, 0); pw = glm::dot(pn, c / (double)v.size());
    }
    void flip() { std::reverse(v.begin(), v.end()); for (auto& x : v) x.n = -x.n; pn = -pn; pw = -pw; }
};
using Solid = std::vector<Poly>;

inline bool lessV(const V3& a, const V3& b) { if (a.x != b.x) return a.x < b.x; if (a.y != b.y) return a.y < b.y; return a.z < b.z; }
inline Vtx lerpV(const Vtx& a, const Vtx& b, double t) {
    Vtx r; r.p = a.p + (b.p - a.p) * t; V3 n = a.n + (b.n - a.n) * t; double l = glm::length(n); r.n = l > 1e-12 ? n / l : a.n; r.uv = a.uv + (b.uv - a.uv) * t; return r;
}
// точка пересечения ребра a-b с плоскостью; результат не зависит от того, с какой стороны ребро обходят
inline Vtx edgePoint(const Vtx& a, const Vtx& b, const V3& pn, double pw) {
    bool sw = lessV(b.p, a.p); const Vtx& p0 = sw ? b : a; const Vtx& p1 = sw ? a : b;
    double d0 = glm::dot(pn, p0.p) - pw, d1 = glm::dot(pn, p1.p) - pw; double den = d0 - d1;
    double t = std::abs(den) > 1e-300 ? d0 / den : 0.5; return lerpV(p0, p1, std::min(1.0, std::max(0.0, t)));
}

enum { COPLANAR = 0, FRONT = 1, BACK = 2, SPANNING = 3 };
inline void splitPolygon(const V3& pn, double pw, const Poly& poly, Solid& cf, Solid& cb, Solid& front, Solid& back) {
    int ptype = 0; std::vector<int> types; types.reserve(poly.v.size());
    for (auto& x : poly.v) { double t = glm::dot(pn, x.p) - pw; int ty = t < -EPS ? BACK : t > EPS ? FRONT : COPLANAR; ptype |= ty; types.push_back(ty); }
    switch (ptype) {
    case COPLANAR: (glm::dot(pn, poly.pn) > 0 ? cf : cb).push_back(poly); break;
    case FRONT: front.push_back(poly); break;
    case BACK: back.push_back(poly); break;
    default: {
        std::vector<Vtx> f, b; size_t n = poly.v.size();
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n; int ti = types[i], tj = types[j]; const Vtx& vi = poly.v[i]; const Vtx& vj = poly.v[j];
            if (ti != BACK) f.push_back(vi);
            if (ti != FRONT) b.push_back(vi);
            if ((ti | tj) == SPANNING) { Vtx m = edgePoint(vi, vj, pn, pw); f.push_back(m); b.push_back(m); }
        }
        if (f.size() >= 3) { Poly p; p.v = f; p.tag = poly.tag; p.surface = poly.surface; p.makePlane(); front.push_back(p); }
        if (b.size() >= 3) { Poly p; p.v = b; p.tag = poly.tag; p.surface = poly.surface; p.makePlane(); back.push_back(p); }
    }
    }
}

struct Node {
    Solid polys; std::unique_ptr<Node> front, back; V3 pn{0, 1, 0}; double pw = 0; bool has = false;
    Node() = default; explicit Node(const Solid& s) { build(s); }
    void invert() {
        for (auto& p : polys) p.flip(); pn = -pn; pw = -pw;
        if (front) front->invert(); if (back) back->invert(); std::swap(front, back);
    }
    Solid clipPolygons(const Solid& in) const {
        if (!has) return in;
        Solid f, b; for (auto& p : in) splitPolygon(pn, pw, p, f, b, f, b);
        if (front) f = front->clipPolygons(f); if (back) b = back->clipPolygons(b); else b.clear();
        f.insert(f.end(), b.begin(), b.end()); return f;
    }
    void clipTo(const Node& bsp) { polys = bsp.clipPolygons(polys); if (front) front->clipTo(bsp); if (back) back->clipTo(bsp); }
    void allPolygons(Solid& out) const { out.insert(out.end(), polys.begin(), polys.end()); if (front) front->allPolygons(out); if (back) back->allPolygons(out); }
    // Выбираем разделяющую плоскость среди нескольких кандидатов: меньше разрезов и баланс — неглубокое дерево
    static size_t chooseSplitter(const Solid& s) {
        if (s.size() < 6) return 0; size_t best = 0; double bestCost = 1e300; int cand = 8;
        for (int c = 0; c < cand; c++) {
            size_t k = (s.size() * (size_t)(2 * c + 1)) / (size_t)(2 * cand); int nf = 0, nb = 0, sp = 0;
            for (auto& p : s) { int ptype = 0; for (auto& x : p.v) { double t = glm::dot(s[k].pn, x.p) - s[k].pw; ptype |= t < -EPS ? BACK : t > EPS ? FRONT : COPLANAR; }
                if (ptype == SPANNING) sp++; else if (ptype == FRONT) nf++; else if (ptype == BACK) nb++; }
            double cost = std::abs(nf - nb) + 6.0 * sp; if (cost < bestCost) { bestCost = cost; best = k; }
        }
        return best;
    }
    void build(const Solid& in) {
        if (in.empty()) return;
        if (!has) { size_t k = chooseSplitter(in); pn = in[k].pn; pw = in[k].pw; has = true; }
        Solid f, b; for (auto& p : in) splitPolygon(pn, pw, p, polys, polys, f, b);
        if (!f.empty()) { if (!front) front = std::make_unique<Node>(); front->build(f); }
        if (!b.empty()) { if (!back) back = std::make_unique<Node>(); back->build(b); }
    }
};

inline Solid unite(const Solid& A, const Solid& B) {
    Node a(A), b(B); a.clipTo(b); b.clipTo(a); b.invert(); b.clipTo(a); b.invert();
    Solid bp; b.allPolygons(bp); a.build(bp); Solid out; a.allPolygons(out); return out;
}
inline Solid subtract(const Solid& A, const Solid& B) {
    Node a(A), b(B); a.invert(); a.clipTo(b); b.clipTo(a); b.invert(); b.clipTo(a); b.invert();
    Solid bp; b.allPolygons(bp); a.build(bp); a.invert(); Solid out; a.allPolygons(out); return out;
}
inline Solid intersect(const Solid& A, const Solid& B) {
    Node a(A), b(B); a.invert(); b.clipTo(a); b.invert(); a.clipTo(b); b.clipTo(a);
    Solid bp; b.allPolygons(bp); a.build(bp); a.invert(); Solid out; a.allPolygons(out); return out;
}

// Объём замкнутого тела по теореме о дивергенции (для проверок)
inline double volume(const Solid& s) {
    double v = 0; for (auto& p : s) for (size_t i = 1; i + 1 < p.v.size(); i++) v += glm::dot(p.v[0].p, glm::cross(p.v[i].p, p.v[i + 1].p)) / 6.0; return v;
}
}
