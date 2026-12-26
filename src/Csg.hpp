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
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <sstream>
#include <iomanip>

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

inline void cleanPolygonVertices(std::vector<Vtx>& vertices) {
    if (vertices.size() < 3) return;
    const double eps2 = EPS * EPS;
    std::vector<Vtx> clean;
    clean.reserve(vertices.size());
    for (const Vtx& vertex : vertices) {
        if (clean.empty() || glm::dot(vertex.p - clean.back().p, vertex.p - clean.back().p) > eps2)
            clean.push_back(vertex);
    }
    if (clean.size() > 2 && glm::dot(clean.front().p - clean.back().p, clean.front().p - clean.back().p) <= eps2)
        clean.pop_back();

    bool changed = true;
    while (changed && clean.size() >= 3) {
        changed = false;
        for (size_t i = 0; i < clean.size(); ++i) {
            const V3 a = clean[(i + clean.size() - 1) % clean.size()].p;
            const V3 b = clean[i].p;
            const V3 c = clean[(i + 1) % clean.size()].p;
            const V3 ab = b - a, bc = c - b;
            const double abLen = glm::length(ab), bcLen = glm::length(bc);
            if (abLen <= EPS || bcLen <= EPS) {
                clean.erase(clean.begin() + i);
                changed = true;
                break;
            }
            if (glm::length(glm::cross(ab, bc)) <= EPS * (abLen + bcLen) &&
                glm::dot(ab, bc) >= -eps2) {
                clean.erase(clean.begin() + i);
                changed = true;
                break;
            }
        }
    }
    vertices.swap(clean);
}

inline double polygonAreaVectorLength(const std::vector<Vtx>& vertices) {
    if (vertices.size() < 3) return 0.0;
    V3 normal(0.0);
    for (size_t i = 0; i < vertices.size(); ++i) {
        const V3& a = vertices[i].p;
        const V3& b = vertices[(i + 1) % vertices.size()].p;
        normal.x += (a.y - b.y) * (a.z + b.z);
        normal.y += (a.z - b.z) * (a.x + b.x);
        normal.z += (a.x - b.x) * (a.y + b.y);
    }
    return glm::length(normal);
}

enum { COPLANAR = 0, FRONT = 1, BACK = 2, SPANNING = 3 };
inline void splitPolygon(const V3& pn, double pw, const Poly& poly, Solid& cf, Solid& cb, Solid& front, Solid& back) {
    int ptype = 0;
    for (const Vtx& x : poly.v) {
        const double t = glm::dot(pn, x.p) - pw;
        ptype |= t < -EPS ? BACK : t > EPS ? FRONT : COPLANAR;
        if (ptype == SPANNING) break;
    }
    switch (ptype) {
    case COPLANAR: (glm::dot(pn, poly.pn) > 0 ? cf : cb).push_back(poly); break;
    case FRONT: front.push_back(poly); break;
    case BACK: back.push_back(poly); break;
    default: {
        const size_t n = poly.v.size();
        std::vector<Vtx> f, b;
        f.reserve(n + 1);
        b.reserve(n + 1);
        for (size_t i = 0; i < n; i++) {
            const size_t j = (i + 1) % n;
            const Vtx& vi = poly.v[i];
            const Vtx& vj = poly.v[j];
            const double ti = glm::dot(pn, vi.p) - pw;
            const double tj = glm::dot(pn, vj.p) - pw;
            const int typeI = ti < -EPS ? BACK : ti > EPS ? FRONT : COPLANAR;
            const int typeJ = tj < -EPS ? BACK : tj > EPS ? FRONT : COPLANAR;
            if (typeI != BACK) f.push_back(vi);
            if (typeI != FRONT) b.push_back(vi);
            if ((typeI | typeJ) == SPANNING) {
                Vtx m = edgePoint(vi, vj, pn, pw);
                f.push_back(m);
                b.push_back(m);
            }
        }
        cleanPolygonVertices(f);
        cleanPolygonVertices(b);
        if (f.size() >= 3 && polygonAreaVectorLength(f) > EPS * EPS) {
            Poly p; p.v = std::move(f); p.tag = poly.tag; p.surface = poly.surface;
            p.makePlane(); front.push_back(std::move(p));
        }
        if (b.size() >= 3 && polygonAreaVectorLength(b) > EPS * EPS) {
            Poly p; p.v = std::move(b); p.tag = poly.tag; p.surface = poly.surface;
            p.makePlane(); back.push_back(std::move(p));
        }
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
            for (const auto& p : s) {
                int ptype = 0;
                for (const auto& x : p.v) {
                    const double t = glm::dot(s[k].pn, x.p) - s[k].pw;
                    ptype |= t < -EPS ? BACK : t > EPS ? FRONT : COPLANAR;
                    if (ptype == SPANNING) break;
                }
                if (ptype == SPANNING) ++sp;
                else if (ptype == FRONT) ++nf;
                else if (ptype == BACK) ++nb;
            }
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

// Rebuild a consistent orientation from triangle adjacency before BSP.
// Vertex normals are useful hints, but they cannot prove that neighbouring
// faces traverse their shared edge in opposite directions.
inline bool orientClosedSolid(Solid& solid, std::string& error) {
    using VertexKey = std::tuple<int64_t, int64_t, int64_t>;
    using EdgeKey = std::pair<int, int>;
    struct EdgeUse { int face = -1; int direction = 0; };

    if (solid.empty()) {
        error = "Operand has no polygons.";
        return false;
    }

    V3 lo(std::numeric_limits<double>::max());
    V3 hi(std::numeric_limits<double>::lowest());
    for (const Poly& poly : solid) {
        for (const Vtx& vertex : poly.v) {
            lo = glm::min(lo, vertex.p);
            hi = glm::max(hi, vertex.p);
        }
    }
    const double diagonal = glm::length(hi - lo);
    if (!std::isfinite(diagonal) || diagonal <= 1e-12) {
        error = "Operand has no measurable bounds.";
        return false;
    }
    const double weldTolerance = std::max(1e-9, diagonal * 1e-7);
    const double weldTolerance2 = weldTolerance * weldTolerance;
    auto vertexCell = [&](const V3& p) -> VertexKey {
        return {
            (int64_t)std::floor(p.x / weldTolerance),
            (int64_t)std::floor(p.y / weldTolerance),
            (int64_t)std::floor(p.z / weldTolerance)
        };
    };

    // Quantizing directly to one rounded grid cell can split identical or
    // near-identical seam vertices when they fall on opposite cell boundaries.
    // Search the 27 neighbouring cells and weld by actual Euclidean distance.
    std::map<VertexKey, std::vector<int>> vertexBuckets;
    std::vector<V3> weldedPositions;
    auto getVertexId = [&](const V3& p) {
        const VertexKey cell = vertexCell(p);
        int bestId = -1;
        double bestDistance2 = weldTolerance2;
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    const VertexKey neighbour{
                        std::get<0>(cell) + dx,
                        std::get<1>(cell) + dy,
                        std::get<2>(cell) + dz
                    };
                    const auto it = vertexBuckets.find(neighbour);
                    if (it == vertexBuckets.end()) continue;
                    for (int id : it->second) {
                        const V3 delta = weldedPositions[(size_t)id] - p;
                        const double distance2 = glm::dot(delta, delta);
                        if (distance2 <= bestDistance2 &&
                            (bestId < 0 || distance2 < bestDistance2 || id < bestId)) {
                            bestDistance2 = distance2;
                            bestId = id;
                        }
                    }
                }
            }
        }
        if (bestId >= 0) return bestId;
        const int id = (int)weldedPositions.size();
        weldedPositions.push_back(p);
        vertexBuckets[cell].push_back(id);
        return id;
    };

    // BSP output can contain T-junctions: one face may have a long edge
    // while its neighbour represents the same boundary as several shorter
    // edges. Coincident-vertex welding alone cannot make those edges adjacent.
    // Collect every source vertex first, then conform triangle boundaries by
    // inserting all welded vertices that lie on each edge.
    for (const Poly& poly : solid)
        for (const Vtx& vertex : poly.v)
            getVertexId(vertex.p);

    // Keep vertex indices sorted on each axis. For an edge, searching only
    // the interval on its dominant axis avoids scanning the entire mesh for
    // possible T-junction vertices.
    std::array<std::vector<int>, 3> vertexOrder;
    for (int axis = 0; axis < 3; ++axis) {
        auto& order = vertexOrder[(size_t)axis];
        order.resize(weldedPositions.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
        std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
            return weldedPositions[(size_t)lhs][axis] < weldedPositions[(size_t)rhs][axis];
        });
    }

    Solid conformed;
    conformed.reserve(solid.size());
    for (const Poly& poly : solid) {
        if (poly.v.size() != 3) {
            conformed.push_back(poly);
            continue;
        }

        std::vector<Vtx> boundary;
        boundary.reserve(12);
        bool hasTJunction = false;
        for (int edgeIndex = 0; edgeIndex < 3; ++edgeIndex) {
            const Vtx& a = poly.v[(size_t)edgeIndex];
            const Vtx& b = poly.v[(size_t)((edgeIndex + 1) % 3)];
            const V3 ab = b.p - a.p;
            const double length2 = glm::dot(ab, ab);
            boundary.push_back(a);
            if (length2 <= weldTolerance2) continue;

            const double length = std::sqrt(length2);
            const double parameterTolerance = weldTolerance / length;
            const int axis = std::abs(ab.x) >= std::abs(ab.y) && std::abs(ab.x) >= std::abs(ab.z)
                ? 0 : (std::abs(ab.y) >= std::abs(ab.z) ? 1 : 2);
            const double minAxis = std::min(a.p[axis], b.p[axis]) - weldTolerance * 2.0;
            const double maxAxis = std::max(a.p[axis], b.p[axis]) + weldTolerance * 2.0;
            const auto& order = vertexOrder[(size_t)axis];
            const auto firstCandidate = std::lower_bound(order.begin(), order.end(), minAxis,
                [&](int id, double value) { return weldedPositions[(size_t)id][axis] < value; });
            const auto lastCandidate = std::upper_bound(firstCandidate, order.end(), maxAxis,
                [&](double value, int id) { return value < weldedPositions[(size_t)id][axis]; });

            std::vector<std::pair<double, Vtx>> points;
            for (auto candidateIt = firstCandidate; candidateIt != lastCandidate; ++candidateIt) {
                const V3& candidate = weldedPositions[(size_t)*candidateIt];
                const double t = glm::dot(candidate - a.p, ab) / length2;
                if (t <= parameterTolerance || t >= 1.0 - parameterTolerance)
                    continue;
                const V3 projected = a.p + ab * t;
                const V3 delta = candidate - projected;
                if (glm::dot(delta, delta) > weldTolerance2 * 4.0)
                    continue;
                Vtx point = lerpV(a, b, t);
                point.p = projected;
                points.emplace_back(t, std::move(point));
            }
            if (!points.empty()) {
                hasTJunction = true;
                std::sort(points.begin(), points.end(),
                    [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
                for (auto& point : points)
                    boundary.push_back(std::move(point.second));
            }
        }

        if (!hasTJunction || boundary.size() == 3) {
            conformed.push_back(poly);
            continue;
        }

        Vtx center;
        center.n = V3(0.0);
        for (const Vtx& vertex : poly.v) {
            center.p += vertex.p / 3.0;
            center.n += vertex.n / 3.0;
            center.uv += vertex.uv / 3.0;
        }
        const double normalLength = glm::length(center.n);
        if (normalLength > 1e-12) center.n /= normalLength;
        else center.n = poly.pn;

        for (size_t i = 0; i < boundary.size(); ++i) {
            Poly triangle = poly;
            triangle.v = { center, boundary[i], boundary[(i + 1) % boundary.size()] };
            triangle.makePlane();
            if (glm::length(triangle.pn) > 0.5 && std::isfinite(triangle.pw))
                conformed.push_back(std::move(triangle));
        }
    }
    solid.swap(conformed);

    std::map<EdgeKey, std::vector<EdgeUse>> edges;
    for (size_t face = 0; face < solid.size(); ++face) {
        Poly& poly = solid[face];
        if (poly.v.size() != 3) {
            error = "Input mesh must be triangulated before topology validation.";
            return false;
        }
        int ids[3] = {
            getVertexId(poly.v[0].p),
            getVertexId(poly.v[1].p),
            getVertexId(poly.v[2].p)
        };
        if (ids[0] == ids[1] || ids[1] == ids[2] || ids[2] == ids[0]) {
            error = "Operand contains a degenerate triangle.";
            return false;
        }
        for (int k = 0; k < 3; ++k) {
            const int a = ids[k], b = ids[(k + 1) % 3];
            const EdgeKey key = std::minmax(a, b);
            edges[key].push_back({(int)face, a < b ? 1 : -1});
        }
    }

    std::vector<std::vector<std::pair<int, bool>>> adjacency(solid.size());
    size_t boundaryEdgeCount = 0;
    size_t nonManifoldEdgeCount = 0;
    std::ostringstream topologyDetails;
    topologyDetails << std::fixed << std::setprecision(9);
    for (const auto& [edge, uses] : edges) {
        if (uses.size() != 2) {
            if (uses.size() < 2) ++boundaryEdgeCount;
            else ++nonManifoldEdgeCount;

            // Include a few concrete edge samples in the UI error so we can
            // identify whether the gap comes from source mesh generation,
            // triangle extraction, or vertex welding.
            if ((boundaryEdgeCount + nonManifoldEdgeCount) <= 4) {
                const V3& a = weldedPositions[(size_t)edge.first];
                const V3& b = weldedPositions[(size_t)edge.second];
                topologyDetails << "\n  edge [" << a.x << ", " << a.y << ", " << a.z
                    << "] -> [" << b.x << ", " << b.y << ", " << b.z << "]"
                    << ", length=" << glm::length(b - a)
                    << ", adjacent_faces=" << uses.size();
                if (!uses.empty()) {
                    const Poly& face = solid[(size_t)uses.front().face];
                    topologyDetails << ", first_face=" << uses.front().face
                        << ", slot=" << face.tag << ", surface=" << face.surface;
                }
            }
            continue;
        }
        const bool mustFlip = uses[0].direction == uses[1].direction;
        adjacency[uses[0].face].push_back({uses[1].face, mustFlip});
        adjacency[uses[1].face].push_back({uses[0].face, mustFlip});
    }
    if (boundaryEdgeCount || nonManifoldEdgeCount) {
        std::ostringstream summary;
        summary << (boundaryEdgeCount
            ? "Operand is not watertight: an edge has only one adjacent face."
            : "Operand is non-manifold: an edge has more than two adjacent faces.")
            << " Topology: input_triangles=" << solid.size()
            << ", welded_vertices=" << weldedPositions.size()
            << ", unique_edges=" << edges.size()
            << ", boundary_edges=" << boundaryEdgeCount
            << ", non_manifold_edges=" << nonManifoldEdgeCount
            << topologyDetails.str();
        error = summary.str();
        return false;
    }

    std::vector<int8_t> flip(solid.size(), -1);
    for (size_t root = 0; root < solid.size(); ++root) {
        if (flip[root] != -1) continue;
        std::vector<int> stack{(int)root};
        flip[root] = 0;
        while (!stack.empty()) {
            const int face = stack.back();
            stack.pop_back();
            for (const auto& [other, mustFlip] : adjacency[face]) {
                const int8_t expected = (int8_t)(flip[face] ^ (mustFlip ? 1 : 0));
                if (flip[other] == -1) {
                    flip[other] = expected;
                    stack.push_back(other);
                } else if (flip[other] != expected) {
                    error = "Operand has inconsistent or non-orientable face connectivity.";
                    return false;
                }
            }
        }
    }

    for (size_t face = 0; face < solid.size(); ++face) {
        if (flip[face] == 1) solid[face].flip();
        solid[face].makePlane();
    }

    const double signedVolume = volume(solid);
    if (!std::isfinite(signedVolume) || std::abs(signedVolume) < 1e-12) {
        error = "Operand is not a closed solid with a measurable volume.";
        return false;
    }
    if (signedVolume < 0.0) {
        for (Poly& poly : solid) poly.flip();
    }
    return true;
}

}
