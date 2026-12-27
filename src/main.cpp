// MiniEngine: режимы запуска
//   engine --editor [--scene scenes/main.scene]   редактор сцен
//   engine --play   [--scene ...]                  одиночная игра
//   engine --server [--scene ...]                  выделенный сервер (порт 7777)
//   engine --client --host 127.0.0.1               клиент
//   engine --game                                  игра с меню (как собранный exe)
//   engine --build [--out dir]                     собрать игру в один exe без окна
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Vfs.hpp"
#include "Audio.hpp"
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <filesystem>
#include <fstream>
#include <ctime>
#include <iomanip>
#include <chrono>
#include <thread>
#include <memory>
#include <cmath>
#include <initializer_list>
#include <cctype>
#include <limits>
#include <unordered_set>
#include "Sim.hpp"
#include "Net.hpp"
#include "Renderer.hpp"
#include "Csg.hpp"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include "Project.hpp"
#include "UI.hpp"
#include "ui/UIDocument.hpp"
#include "ui/UIWidgetFactory.hpp"
#include "ui/UILayoutEngine.hpp"
#include "ui/UIDocumentSerializer.hpp"
#include "ui/UIRuntime.hpp"
#include "ui/UIPaintCommand.hpp"
#include "ui/UIPaintBuilder.hpp"
#include "ui/UIRenderer.hpp"
#include "ui/UIFontManager.hpp"

namespace fs = std::filesystem;
static const int PORT = 7777;
static const float STEP = 1.f / 60.f;

static Layer mkLayer(const char* tex, float sx, float sy, bool world, float op = 1.f, int mode = 0, glm::vec3 tint = glm::vec3(1.f)) {
    Layer l; l.tex = tex; l.scale = {sx, sy}; l.world = world; l.opacity = op; l.mode = mode; l.tint = tint; return l;
}


// ---------------- Выбор объектов в 3D-вьюпорте ----------------
static bool rayTriangle(const glm::vec3& origin, const glm::vec3& dir,
                        const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
                        float& t) {
    const glm::vec3 e1 = b - a, e2 = c - a;
    const glm::vec3 p = glm::cross(dir, e2);
    const float det = glm::dot(e1, p);
    if (std::abs(det) < 1e-7f) return false;
    const float invDet = 1.f / det;
    const glm::vec3 s = origin - a;
    const float u = glm::dot(s, p) * invDet;
    if (u < 0.f || u > 1.f) return false;
    const glm::vec3 q = glm::cross(s, e1);
    const float v = glm::dot(dir, q) * invDet;
    if (v < 0.f || u + v > 1.f) return false;
    const float hit = glm::dot(e2, q) * invDet;
    if (hit <= 1e-5f) return false;
    t = hit;
    return true;
}

struct ScenePick { int entity = -1; int surface = -1; };

static ScenePick pickSceneSurface(Scene& scene,
                                  const glm::vec3& rayOrigin, const glm::vec3& rayDirection) {
    ensureRooms(scene, false);
    ScenePick best;
    float bestDistance = std::numeric_limits<float>::max();
    static Entity proxyBox;
    const MeshData& proxyMesh = getMesh(proxyBox);

    for (auto& [id, entity] : scene.ents) {
        if (entity.type == "light" || entity.type == "spawn" || entity.type == "trigger") {
            const glm::vec3 size = entity.type == "trigger" ? entity.scale :
                (entity.type == "spawn" ? glm::vec3(0.8f, 1.8f, 0.8f) : glm::vec3(0.4f));
            glm::mat4 model = scene.worldNoAlloc(entity) * glm::scale(glm::mat4(1.f), size);
            glm::mat4 inv = glm::inverse(model);
            glm::vec3 o = glm::vec3(inv * glm::vec4(rayOrigin, 1.f));
            glm::vec3 d = glm::normalize(glm::vec3(inv * glm::vec4(rayDirection, 0.f)));
            for (size_t i = 0; i + 23 < proxyMesh.v.size(); i += 24) {
                glm::vec3 a(proxyMesh.v[i], proxyMesh.v[i+1], proxyMesh.v[i+2]);
                glm::vec3 b(proxyMesh.v[i+8], proxyMesh.v[i+9], proxyMesh.v[i+10]);
                glm::vec3 c(proxyMesh.v[i+16], proxyMesh.v[i+17], proxyMesh.v[i+18]);
                float t = 0.f;
                if (!rayTriangle(o, d, a, b, c, t)) continue;
                glm::vec3 wp = glm::vec3(model * glm::vec4(o + d*t, 1.f));
                float distance = glm::length(wp - rayOrigin);
                if (distance < bestDistance) { bestDistance = distance; best = {id, -1}; }
            }
            continue;
        }
        if (entity.type != "mesh" || entity.mesh == "none") continue;
        if (entity.room) continue; // Room surfaces are picked from their generated, stitched geometry.
        const MeshData& mesh = getMesh(entity);
        if (mesh.v.empty()) continue;
        glm::mat4 model = scene.worldNoAlloc(entity) * glm::scale(glm::mat4(1.f), entity.scale);
        glm::mat4 inv = glm::inverse(model);
        glm::vec3 o = glm::vec3(inv * glm::vec4(rayOrigin, 1.f));
        glm::vec3 d = glm::normalize(glm::vec3(inv * glm::vec4(rayDirection, 0.f)));
        for (size_t i = 0; i + 23 < mesh.v.size(); i += 24) {
            glm::vec3 a(mesh.v[i], mesh.v[i+1], mesh.v[i+2]);
            glm::vec3 b(mesh.v[i+8], mesh.v[i+9], mesh.v[i+10]);
            glm::vec3 c(mesh.v[i+16], mesh.v[i+17], mesh.v[i+18]);
            float t = 0.f;
            if (!rayTriangle(o, d, a, b, c, t)) continue;
            glm::vec3 wp = glm::vec3(model * glm::vec4(o + d*t, 1.f));
            float distance = glm::length(wp - rayOrigin);
            if (distance < bestDistance) {
                bestDistance = distance;
                const size_t triangle = i / 24;
                const int surface = entity.room ? -1 :
                    (triangle < mesh.triangleSurface.size()
                        ? mesh.triangleSurface[triangle] : static_cast<int>(triangle));
                best = {id, surface};
            }
        }
    }
    if (scene.rooms) {
        for (const RoomBucket& bucket : scene.rooms->buckets) {
            const Entity* roomEntity = scene.get(bucket.ent);
            if (!roomEntity || bucket.v.empty()) continue;
            for (size_t i = 0; i + 23 < bucket.v.size(); i += 24) {
                const float* v = bucket.v.data() + i;
                const glm::vec3 a(v[0], v[1], v[2]);
                const glm::vec3 b(v[8], v[9], v[10]);
                const glm::vec3 c(v[16], v[17], v[18]);
                float t = 0.f;
                if (!rayTriangle(rayOrigin, rayDirection, a, b, c, t)) continue;
                const float distance = t * glm::length(rayDirection);
                if (distance < bestDistance) {
                    bestDistance = distance;
                    best = {bucket.ent, bucket.surface};
                }
            }
        }
    }
    return best;
}

// ---------------- Ручные булевы операции редактора ----------------
static bool makeCsgSolid(const Entity& entity, const glm::mat4& toTarget,
                         csg::Solid& out, std::string& error) {
    const MeshData& mesh = getMesh(entity);
    if (mesh.v.empty() || mesh.v.size() % 8 != 0) {
        error = "An operand has no valid triangle mesh.";
        return false;
    }
    const glm::mat3 linear(toTarget);
    const float determinant = glm::determinant(linear);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) {
        error = "An operand has a singular transform.";
        return false;
    }
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
    size_t triangleCount = 0;
    for (int slot = 0; slot < 6; ++slot) {
        const size_t first = static_cast<size_t>(std::max(0, mesh.first[slot]));
        const size_t count = static_cast<size_t>(std::max(0, mesh.count[slot]));
        if (first > mesh.v.size() / 8 || count > mesh.v.size() / 8 - first || count % 3 != 0) {
            error = "Mesh material ranges are invalid.";
            return false;
        }
        triangleCount += count / 3;
    }
    if (triangleCount == 0 || triangleCount > 5000) {
        error = "Operand is empty or too dense (limit: 5000 triangles).";
        return false;
    }

    out.clear();
    out.reserve(triangleCount);
    for (int slot = 0; slot < 6; ++slot) {
        const size_t first = static_cast<size_t>(std::max(0, mesh.first[slot])) * 8;
        const size_t end = first + static_cast<size_t>(std::max(0, mesh.count[slot])) * 8;
        for (size_t i = first; i + 23 < end; i += 24) {
            csg::Poly poly;
            poly.tag = slot;
            const size_t triangleIndex = i / 24;
            poly.surface = triangleIndex < mesh.triangleSurface.size()
                ? mesh.triangleSurface[triangleIndex] : static_cast<int>(triangleIndex);
            for (int vertex = 0; vertex < 3; ++vertex) {
                const size_t p = i + static_cast<size_t>(vertex) * 8;
                glm::vec3 position(mesh.v[p], mesh.v[p + 1], mesh.v[p + 2]);
                glm::vec3 normal(mesh.v[p + 3], mesh.v[p + 4], mesh.v[p + 5]);
                glm::vec4 transformed = toTarget * glm::vec4(position, 1.f);
                glm::vec3 n = normalMatrix * normal;
                if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) ||
                    !std::isfinite(transformed.z) || !std::isfinite(n.x) ||
                    !std::isfinite(n.y) || !std::isfinite(n.z)) {
                    error = "Mesh contains non-finite vertex data.";
                    return false;
                }
                const float nlen = glm::length(n);
                if (nlen > 1e-8f) n /= nlen;
                else n = glm::vec3(0, 1, 0);
                poly.v.push_back({
                    csg::V3(transformed.x, transformed.y, transformed.z),
                    csg::V3(n.x, n.y, n.z),
                    csg::V2(mesh.v[p + 6], mesh.v[p + 7])
                });
            }
            // The transformed vertex normals provide an orientation reference.
            // Align winding to them instead of assuming every source mesh uses
            // the same triangle order (or that a mirrored transform is the only
            // reason winding can be reversed).
            const csg::V3 geometric = glm::cross(
                poly.v[1].p - poly.v[0].p,
                poly.v[2].p - poly.v[0].p);
            if (!std::isfinite(glm::length(geometric)) || glm::length(geometric) <= 1e-14) {
                error = "Operand contains a degenerate or zero-area triangle.";
                return false;
            }
            const csg::V3 averageNormal =
                poly.v[0].n + poly.v[1].n + poly.v[2].n;
            if (glm::length(averageNormal) > 1e-10 &&
                glm::dot(geometric, averageNormal) < 0.0)
                std::swap(poly.v[1], poly.v[2]);
            poly.makePlane();
            if (glm::length(poly.pn) > 0.5 && std::isfinite(poly.pw))
                out.push_back(std::move(poly));
        }
    }
    // Validate the actual triangle topology and repair inconsistent local winding.
    // A non-zero signed volume alone does not prove that a mesh is a closed manifold.
    if (!csg::orientClosedSolid(out, error))
        return false;
    return true;
}

static glm::mat4 roomInnerTransform(const Entity& room, const glm::mat4& roomToTarget) {
    if (room.roomBooleanGeometry || room.mesh == "torus") return roomToTarget;
    const Entity inner = innerEntityOf(room);
    const glm::vec3 ratio = inner.scale / glm::max(glm::abs(room.scale), glm::vec3(1e-4f));
    return roomToTarget * glm::scale(glm::mat4(1.f), ratio);
}

static bool makeRoomGeometrySolids(const Entity& room, const glm::mat4& toTarget,
                                     csg::Solid& outer, csg::Solid& cavity,
                                     std::string& error) {
    if (!makeCsgSolid(room, toTarget, outer, error)) return false;
    const Entity inner = innerEntityOf(room);
    if (!makeCsgSolid(inner, roomInnerTransform(room, toTarget), cavity, error)) {
        error = "Room " + room.name + " has no valid interior cavity: " + error;
        return false;
    }
    return true;
}

// Validate a BSP result without modifying the geometry that will be committed to the scene.
static bool validateCsgOutputTopology(const csg::Solid& source, std::string& error,
                                        size_t* conformedTriangleCount = nullptr,
                                        csg::Solid* conformedOutput = nullptr) {
    csg::Solid triangles;
    size_t triangleCount = 0;
    for (const csg::Poly& polygon : source) {
        if (polygon.v.size() < 3) continue;
        triangleCount += polygon.v.size() - 2;
    }
    triangles.reserve(triangleCount);
    for (const csg::Poly& polygon : source) {
        for (size_t i = 1; i + 1 < polygon.v.size(); ++i) {
            csg::Poly triangle;
            triangle.tag = polygon.tag;
            triangle.surface = polygon.surface;
            triangle.v = { polygon.v[0], polygon.v[i], polygon.v[i + 1] };
            triangle.makePlane();
            if (glm::length(triangle.pn) > 0.5 && std::isfinite(triangle.pw))
                triangles.push_back(std::move(triangle));
        }
    }
    if (triangles.empty()) {
        error = "Topology check: result contains no valid triangles.";
        return false;
    }
    const bool valid = csg::orientClosedSolid(triangles, error);
    // orientClosedSolid conforms T-junctions by splitting triangles. Compare
    // counts to reveal defects that a simple "closed" result would otherwise hide.
    if (conformedTriangleCount)
        *conformedTriangleCount = triangles.size() > triangleCount ? triangles.size() - triangleCount : 0;
    if (valid && conformedOutput)
        *conformedOutput = std::move(triangles);
    return valid;
}

static bool csgSolidToGeometry(const csg::Solid& solid, std::vector<float>& geometry,
                               std::array<int, 6>& first, std::array<int, 6>& count,
                               std::string& error) {
    std::array<std::vector<float>, 6> slots;
    for (const csg::Poly& poly : solid) {
        if (poly.v.size() < 3) continue;
        const int slot = std::clamp(poly.tag, 0, 5);
        for (size_t tri = 1; tri + 1 < poly.v.size(); ++tri) {
            const csg::Vtx* vertices[3] = { &poly.v[0], &poly.v[tri], &poly.v[tri + 1] };
            for (const csg::Vtx* vertex : vertices) {
                glm::vec3 normal(
                    static_cast<float>(vertex->n.x),
                    static_cast<float>(vertex->n.y),
                    static_cast<float>(vertex->n.z));
                float normalLength = glm::length(normal);
                if (!std::isfinite(normalLength) || normalLength < 1e-6f) {
                    normal = glm::vec3(
                        static_cast<float>(poly.pn.x),
                        static_cast<float>(poly.pn.y),
                        static_cast<float>(poly.pn.z));
                    normalLength = glm::length(normal);
                }
                if (normalLength > 1e-6f) normal /= normalLength;
                else normal = glm::vec3(0, 1, 0);
                const glm::vec3 position(
                    static_cast<float>(vertex->p.x),
                    static_cast<float>(vertex->p.y),
                    static_cast<float>(vertex->p.z));
                const glm::vec2 uv(
                    static_cast<float>(vertex->uv.x),
                    static_cast<float>(vertex->uv.y));
                if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
                    !std::isfinite(position.z) || !std::isfinite(uv.x) ||
                    !std::isfinite(uv.y)) {
                    error = "CSG generated non-finite geometry.";
                    return false;
                }
                auto& dst = slots[slot];
                dst.insert(dst.end(), {
                    position.x, position.y, position.z,
                    normal.x, normal.y, normal.z, uv.x, uv.y
                });
            }
        }
    }

    geometry.clear();
    for (int slot = 0; slot < 6; ++slot) {
        first[slot] = static_cast<int>(geometry.size() / 8);
        count[slot] = static_cast<int>(slots[slot].size() / 8);
        geometry.insert(geometry.end(), slots[slot].begin(), slots[slot].end());
    }
    if (geometry.empty() || geometry.size() % 24 != 0) {
        error = "CSG could not triangulate the result.";
        return false;
    }
    return true;
}

enum class BooleanOperation { Difference, Union, Intersection };

static const char* booleanOperationName(BooleanOperation operation) {
    switch (operation) {
    case BooleanOperation::Difference: return "Difference";
    case BooleanOperation::Union: return "Union";
    case BooleanOperation::Intersection: return "Intersection";
    }
    return "Unknown";
}

// Detailed CSG failures are written to a plain-text file so users do not
// need to copy long topology diagnostics from the editor status area.
static bool appendCsgErrorLog(const Scene& scene, const std::string& scenePath,
                              int targetId, const std::vector<int>& operandIds,
                              BooleanOperation operation, const std::string& error,
                              std::string& logPath, std::string& writeError) {
    namespace fs = std::filesystem;
    const fs::path directory = fs::current_path() / "logs";
    const fs::path filePath = directory / "csg_errors.log";
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) {
        writeError = "Cannot create log directory: " + ec.message();
        return false;
    }

    std::ofstream file(filePath, std::ios::out | std::ios::app);
    if (!file) {
        writeError = "Cannot open " + filePath.string();
        return false;
    }

    const std::time_t now = std::time(nullptr);
    const std::tm* localTime = std::localtime(&now);
    file << "\n============================================================\n";
    if (localTime) file << "Time: " << std::put_time(localTime, "%Y-%m-%d %H:%M:%S") << "\n";
    else file << "Time (unix): " << static_cast<long long>(now) << "\n";
    file << "Operation: " << booleanOperationName(operation) << "\n";
    file << "Scene: " << (scenePath.empty() ? "<unsaved>" : scenePath) << "\n";

    auto writeEntity = [&](int id, const char* role) {
        const Entity* entity = scene.get(id);
        file << role << " ID: " << id;
        if (entity) {
            file << ", name: " << entity->name
                 << ", type: " << entity->type
                 << ", mesh: " << entity->mesh
                 << ", sides: " << entity->sides
                 << ", rings: " << entity->rings
                 << ", position: (" << entity->pos.x << ", " << entity->pos.y << ", " << entity->pos.z << ")"
                 << ", scale: (" << entity->scale.x << ", " << entity->scale.y << ", " << entity->scale.z << ")";
            if (entity->room) file << ", room: true";
        } else {
            file << ", <missing>";
        }
        file << "\n";
    };

    writeEntity(targetId, "Target");
    for (int id : operandIds) writeEntity(id, "Operand");
    file << "\nError details:\n" << error << "\n";
    file.flush();
    if (!file) {
        writeError = "Failed while writing " + filePath.string();
        return false;
    }
    logPath = filePath.string();
    return true;
}

static bool applyBooleanSceneEntities(Scene& scene, int targetId,
                                      const std::vector<int>& operandIds,
                                      BooleanOperation operation, bool deleteOperands,
                                      std::string& message,
                                      std::vector<std::string>& diagnostics) {
    Entity* target = scene.get(targetId);
    if (!target || operandIds.empty()) {
        message = "Select an active target and at least one other object.";
        return false;
    }
    if (target->type != "mesh" || target->mesh == "none") {
        message = "The active target must be a mesh object or a room.";
        return false;
    }
    if (target->body && target->dynamic) {
        message = "The result must be static: dynamic concave collision is approximated by a convex hull.";
        return false;
    }
    if (glm::any(glm::lessThanEqual(target->scale, glm::vec3(1e-4f)))) {
        message = "Negative, zero, or near-zero target scale is not supported.";
        return false;
    }

    std::vector<int> cutters = operandIds;
    std::sort(cutters.begin(), cutters.end());
    cutters.erase(std::unique(cutters.begin(), cutters.end()), cutters.end());
    cutters.erase(std::remove(cutters.begin(), cutters.end(), targetId), cutters.end());
    if (cutters.empty()) {
        message = "Select at least one operand different from the active target.";
        return false;
    }

    if (deleteOperands) {
        for (int id : cutters) {
            const Entity* operand = scene.get(id);
            if (!operand) {
                message = "A selected operand no longer exists.";
                return false;
            }
            for (const auto& [childId, child] : scene.ents) {
                int parent = child.parent;
                std::unordered_set<int> visited;
                while (parent >= 0 && visited.insert(parent).second) {
                    if (parent == id) {
                        message = "Cannot delete an operand that has child objects. Uncheck delete operands or detach its children first.";
                        return false;
                    }
                    const Entity* p = scene.get(parent);
                    if (!p) break;
                    parent = p->parent;
                }
            }
        }
    }

    const glm::mat4 targetModel = scene.worldNoAlloc(*target) *
        glm::scale(glm::mat4(1.f), target->scale);
    const float targetDeterminant = glm::determinant(glm::mat3(targetModel));
    if (!std::isfinite(targetDeterminant) || std::abs(targetDeterminant) < 1e-8f) {
        message = "Target transform cannot be inverted.";
        return false;
    }
    const glm::mat4 inverseTarget = glm::inverse(targetModel);

    const bool roomTarget = target->room;
    csg::Solid result, roomOuter, roomInner;
    std::string error;
    using CsgClock = std::chrono::steady_clock;
    double preparationMs = 0.0;
    double booleanMs = 0.0;
    double conversionMs = 0.0;
    size_t inputPolygons = 0;
    const auto preparationStart = CsgClock::now();
    if (roomTarget) {
        if (!makeRoomGeometrySolids(*target, glm::mat4(1.f), roomOuter, roomInner, error)) {
            message = "Target " + target->name + ": " + error;
            return false;
        }
    } else if (!makeCsgSolid(*target, glm::mat4(1.f), result, error)) {
        message = "Target " + target->name + ": " + error;
        return false;
    }

    auto shellVolume = [](const csg::Solid& outer, const csg::Solid& inner) {
        return std::max(0.0, std::abs(csg::volume(outer)) - std::abs(csg::volume(inner)));
    };
    preparationMs += std::chrono::duration<double, std::milli>(CsgClock::now() - preparationStart).count();
    inputPolygons += roomTarget ? roomOuter.size() + roomInner.size() : result.size();
    double resultVolume = roomTarget ? shellVolume(roomOuter, roomInner) : std::abs(csg::volume(result));
    const double originalVolume = resultVolume;
    bool changed = false;

    for (int id : cutters) {
        Entity* cutter = scene.get(id);
        if (!cutter || cutter->type != "mesh" || cutter->mesh == "none") {
            message = "All operands must be mesh objects or rooms.";
            return false;
        }
        if (glm::any(glm::lessThanEqual(cutter->scale, glm::vec3(1e-4f)))) {
            message = "Negative, zero, or near-zero operand scale is not supported.";
            return false;
        }

        const glm::mat4 cutterModel = scene.worldNoAlloc(*cutter) *
            glm::scale(glm::mat4(1.f), cutter->scale);
        const glm::mat4 cutterToTarget = inverseTarget * cutterModel;
        csg::Solid operand, operandOuter, operandInner;
        double nestedBooleanMs = 0.0;
        const auto operandPreparationStart = CsgClock::now();
        if (cutter->room) {
            if (!makeRoomGeometrySolids(*cutter, cutterToTarget, operandOuter, operandInner, error)) {
                message = "Operand " + cutter->name + ": " + error;
                return false;
            }
            const auto roomShellStart = CsgClock::now();
            operand = csg::subtract(operandOuter, operandInner);
            nestedBooleanMs = std::chrono::duration<double, std::milli>(CsgClock::now() - roomShellStart).count();
            booleanMs += nestedBooleanMs;
            if (operand.empty() || std::abs(csg::volume(operand)) < 1e-8) {
                message = "Operand " + cutter->name + " has no valid wall volume.";
                return false;
            }
        } else {
            if (!makeCsgSolid(*cutter, cutterToTarget, operand, error)) {
                message = "Operand " + cutter->name + ": " + error;
                return false;
            }
            operandOuter = operand;
            // A primitive added to a room becomes a hollow extension using the
            // target room's wall thickness. Arbitrary custom meshes remain solid.
            if (roomTarget && operation == BooleanOperation::Union && cutter->mesh != "custom") {
                Entity extension = *cutter;
                extension.wall = target->wall;
                const Entity cavity = innerEntityOf(extension);
                if (!makeCsgSolid(cavity, roomInnerTransform(extension, cutterToTarget), operandInner, error)) {
                    message = "Cannot create a hollow room extension from " + cutter->name + ": " + error;
                    return false;
                }
            }
        }

        preparationMs += std::max(0.0, std::chrono::duration<double, std::milli>(CsgClock::now() - operandPreparationStart).count() - nestedBooleanMs);
        inputPolygons += operand.size();
        const double operandVolume = std::abs(csg::volume(operand));
        if (roomTarget) {
            csg::Solid nextOuter, nextInner;
            const auto booleanStart = CsgClock::now();
            switch (operation) {
            case BooleanOperation::Difference: {
                // A room is represented by an outer envelope O and an interior I;
                // its wall shell is O \\ I. To cut a passage, grow BOTH O and I
                // by the cutter. Their added volumes cancel, while the wall shell
                // loses exactly the cutter volume. Growing O also keeps the
                // logical cavity enclosed by the room envelope for room stitching.
                nextOuter = csg::unite(roomOuter, operand);
                nextInner = csg::unite(roomInner, operand);
                break;
            }
            case BooleanOperation::Union: {
                // Join the hollow volumes and remove the overlapping volume
                // between their outer envelopes. This overlap is the shared wall
                // material; leaving it out of the cavity creates an internal partition.
                nextOuter = csg::unite(roomOuter, operandOuter);
                csg::Solid shared = csg::intersect(roomOuter, operandOuter);
                nextInner = csg::unite(roomInner, shared);
                if (!operandInner.empty())
                    nextInner = csg::unite(nextInner, operandInner);
                break;
            }
            case BooleanOperation::Intersection:
                nextOuter = csg::intersect(roomOuter, operand);
                nextInner = csg::intersect(roomInner, nextOuter);
                break;
            }

            booleanMs += std::chrono::duration<double, std::milli>(CsgClock::now() - booleanStart).count();

            // Diagnose room shell topology on copies only: never let validation
            // silently repair or otherwise alter the actual Boolean result.
            if (operation == BooleanOperation::Difference) {
                std::string outerTopologyError, innerTopologyError;
                size_t outerConformedTriangles = 0, innerConformedTriangles = 0;
                csg::Solid conformedOuter, conformedInner;
                const auto topologyStart = CsgClock::now();
                const bool outerTopologyOk = validateCsgOutputTopology(
                    nextOuter, outerTopologyError, &outerConformedTriangles, &conformedOuter);
                const bool innerTopologyOk = validateCsgOutputTopology(
                    nextInner, innerTopologyError, &innerConformedTriangles, &conformedInner);
                const double topologyMs = std::chrono::duration<double, std::milli>(
                    CsgClock::now() - topologyStart).count();

                // Commit the conforming triangulation when T-junctions were found.
                // This keeps the rendered mesh consistent with the topology that
                // passed validation, instead of validating a repaired copy only.
                if (outerTopologyOk && outerConformedTriangles > 0)
                    nextOuter = std::move(conformedOuter);
                if (innerTopologyOk && innerConformedTriangles > 0)
                    nextInner = std::move(conformedInner);

                std::ostringstream topologyLog;
                topologyLog << "Room CSG topology: outer=" << (outerTopologyOk ? "closed" : "INVALID")
                    << " (" << nextOuter.size() << " polygons, T-junction splits="
                    << outerConformedTriangles << "), inner="
                    << (innerTopologyOk ? "closed" : "INVALID") << " (" << nextInner.size()
                    << " polygons, T-junction splits=" << innerConformedTriangles
                    << "), validation=" << std::fixed << std::setprecision(2)
                    << topologyMs << " ms";
                diagnostics.push_back(std::string((outerTopologyOk && innerTopologyOk) ? "DEBUG: " : "ERROR: ") + topologyLog.str());
                if (!outerTopologyOk)
                    diagnostics.push_back("ERROR: Room outer topology: " + outerTopologyError);
                if (!innerTopologyOk)
                    diagnostics.push_back("ERROR: Room inner topology: " + innerTopologyError);
            }

            if (nextOuter.empty() || nextInner.empty()) {
                message = "The operation would remove the room's usable interior; target was not changed.";
                return false;
            }
            const double nextOuterVolume = std::abs(csg::volume(nextOuter));
            const double nextInnerVolume = std::abs(csg::volume(nextInner));
            const double nextVolume = nextOuterVolume - nextInnerVolume;
            if (!std::isfinite(nextVolume) || nextVolume < 1e-8 ||
                nextInnerVolume < 1e-8 || nextOuterVolume <= nextInnerVolume) {
                message = "CSG produced an invalid room shell or an empty interior.";
                return false;
            }
            const double tolerance = std::max(1e-8, std::max(resultVolume, operandVolume) * 1e-6);
            if (operation == BooleanOperation::Difference && nextVolume > resultVolume + tolerance) {
                message = "CSG produced an invalid room difference; target was not changed.";
                return false;
            }
            if (operation == BooleanOperation::Intersection &&
                nextVolume > std::min(resultVolume, operandVolume) + tolerance) {
                message = "CSG produced an invalid room intersection; target was not changed.";
                return false;
            }
            roomOuter = std::move(nextOuter);
            roomInner = std::move(nextInner);
            resultVolume = nextVolume;
            changed = true;
        } else {
            csg::Solid next;
            const auto booleanStart = CsgClock::now();
            switch (operation) {
            case BooleanOperation::Difference: next = csg::subtract(result, operand); break;
            case BooleanOperation::Union: next = csg::unite(result, operand); break;
            case BooleanOperation::Intersection: next = csg::intersect(result, operand); break;
            }
            booleanMs += std::chrono::duration<double, std::milli>(CsgClock::now() - booleanStart).count();
            if (next.empty()) {
                message = operation == BooleanOperation::Intersection
                    ? "Intersection became empty at operand " + cutter->name + "; target was not changed."
                    : "The Boolean operation produced an empty result at operand " + cutter->name + ".";
                return false;
            }
            const double nextVolume = std::abs(csg::volume(next));
            if (!std::isfinite(nextVolume) || nextVolume < 1e-8) {
                message = "CSG produced an invalid or empty result.";
                return false;
            }
            const double tolerance = std::max(1e-8, std::max(resultVolume, operandVolume) * 1e-6);
            if (operation == BooleanOperation::Difference) {
                if (std::abs(resultVolume - nextVolume) <= tolerance) continue;
                if (nextVolume > resultVolume + tolerance) {
                    message = "CSG produced an invalid difference; target was not changed.";
                    return false;
                }
            } else if (operation == BooleanOperation::Intersection) {
                if (nextVolume > std::min(resultVolume, operandVolume) + tolerance) {
                    message = "CSG produced an invalid intersection; target was not changed.";
                    return false;
                }
            } else if (operation == BooleanOperation::Union) {
                if (nextVolume + tolerance < std::max(resultVolume, operandVolume)) {
                    message = "CSG produced an invalid union; target was not changed.";
                    return false;
                }
            }
            result = std::move(next);
            resultVolume = nextVolume;
            changed = true;
        }
    }

    if (!changed || (operation != BooleanOperation::Union &&
        std::abs(originalVolume - resultVolume) <= std::max(1e-8, originalVolume * 1e-6))) {
        message = "The selected objects do not change the target; no operation was applied.";
        return false;
    }

    const auto conversionStart = CsgClock::now();
    std::vector<float> outerGeometry, innerGeometry;
    std::array<int, 6> outerFirst{}, outerCount{}, innerFirst{}, innerCount{};
    if (roomTarget) {
        if (!csgSolidToGeometry(roomOuter, outerGeometry, outerFirst, outerCount, error) ||
            !csgSolidToGeometry(roomInner, innerGeometry, innerFirst, innerCount, error)) {
            message = error + " Target was not changed.";
            return false;
        }
    } else if (!csgSolidToGeometry(result, outerGeometry, outerFirst, outerCount, error)) {
        message = error + " Target was not changed.";
        return false;
    }

    const size_t outputTriangles = (roomTarget ? outerGeometry.size() + innerGeometry.size() : outerGeometry.size()) / (3u * 8u);

    target->mesh = "custom";
    target->geometrySurface = groupCoplanarTriangleSurfaces(outerGeometry);
    target->geometry = std::move(outerGeometry);
    target->surfaceFaces.clear();
    target->surfaceProperties.clear(); // Surface IDs are regenerated by CSG; old per-surface metadata is no longer addressable.
    target->geometryFirst = outerFirst;
    target->geometryCount = outerCount;
    if (roomTarget) {
        target->roomBooleanGeometry = true;
        target->roomInnerGeometrySurface = groupCoplanarTriangleSurfaces(innerGeometry);
        target->roomInnerGeometry = std::move(innerGeometry);
        target->roomInnerGeometryFirst = innerFirst;
        target->roomInnerGeometryCount = innerCount;
        scene.roomSig = 0;
        scene.rooms.reset();
    } else {
        target->room = false;
        target->roomBooleanGeometry = false;
        target->roomInnerGeometry.clear();
        target->roomInnerGeometrySurface.clear();
        target->roomInnerGeometryFirst = {};
        target->roomInnerGeometryCount = {};
    }

    conversionMs = std::chrono::duration<double, std::milli>(CsgClock::now() - conversionStart).count();

    if (deleteOperands) {
        for (int id : cutters) scene.remove(id);
    }
    const char* operationName =
        operation == BooleanOperation::Difference ? "Difference" :
        operation == BooleanOperation::Union ? "Union" : "Intersection";
    std::ostringstream profile;
    profile << std::fixed << std::setprecision(1)
        << " [CSG " << preparationMs << " ms prep / " << booleanMs
        << " ms BSP / " << conversionMs << " ms mesh; "
        << inputPolygons << " input polys -> " << outputTriangles << " output tris]";
    message = std::string(operationName) + " applied to " + target->name +
        (roomTarget ? " (room properties preserved)" : "") +
        (deleteOperands ? "; operand objects deleted." : "; operand objects kept.") + profile.str();
    return true;
}

// ---------------- Шаблоны сцен ----------------
static Entity& addType(Scene& s, const char* type, const char* name, glm::vec3 pos) {
    auto& e = s.add(name); e.type = type; e.pos = pos;
    if (e.type != "mesh") e.mesh = "none";
    if (e.type == "light") { e.color = {1.f, 0.92f, 0.75f}; e.intensity = 1.2f; e.range = 18; }
    if (e.type == "spawn") e.color = {0.2f, 1.f, 0.3f};
    if (e.type == "trigger") { e.scale = {3, 3, 3}; e.color = {1.f, 0.45f, 0.1f}; e.action = "next_level"; }
    return e;
}
static Entity& addShape(Scene& s, const char* name, const char* mesh, glm::vec3 pos, int sides = -1) {
    auto& e = s.add(name); e.pos = pos; defaultShape(e, mesh);
    if (sides > 0) { e.sides = sides; e.smooth = true; }     // цилиндр = куб с большим числом сторон
    return e;
}
static Scene blankScene() {
    Scene s;
    auto& f = s.add("Floor"); f.pos = {0, -0.5f, 0}; f.scale = {60, 1, 60}; f.color = {0.35f, 0.55f, 0.35f}; f.body = true;
    f.faces[2].push_back(mkLayer("textures/checker.png", 0.5f, 0.5f, true, 1.f, 0, glm::vec3(0.55f, 0.85f, 0.55f)));   // верх пола
    addType(s, "spawn", "Spawn", {0, 1, 0}); addType(s, "light", "Lamp", {0, 6, 0});
    return s;
}
static Scene demoScene() {
    Scene s = blankScene(); s.nextScene = "scenes/level2.scene";
    s.sunYaw = 210.f; s.sunPitch = 40.f;   // солнце напротив игрока: тени падают в его сторону
    for (int i = 0; i < 12; i++) {
        auto& b = s.add("Box"); b.pos = {(float)(i % 4) * 1.2f - 2, 0.5f + (i / 4) * 1.05f, -6};
        b.color = {0.8f, 0.5f + 0.04f * i, 0.2f}; b.body = true; b.dynamic = true; b.mass = 1;
        for (auto& fc : b.faces) { fc.push_back(mkLayer("textures/stripes.png", 1, 1, false)); fc.push_back(mkLayer("textures/noise.png", 2, 2, false, 0.5f, 1)); }   // 2 слоя на каждой грани
    }
    {   // примеры форм: цилиндр (куб с 24 сторонами), шар, конус, тор — все с физикой
        auto& c = addShape(s, "Cylinder", "cube", {-4, 1.5f, -2}, 24); c.scale = {1, 2, 1}; c.color = {0.3f, 0.6f, 0.9f}; c.body = c.dynamic = true; c.mass = 2;
        c.faces[0].push_back(mkLayer("textures/stripes.png", 1, 1, true, 1.f, 1, glm::vec3(0.5f, 0.8f, 1.f)));
        auto& sp = addShape(s, "Sphere", "sphere", {-2, 3, -2}); sp.scale = {1.3f, 1.3f, 1.3f}; sp.color = {0.9f, 0.3f, 0.3f}; sp.body = sp.dynamic = true;
        sp.faces[0].push_back(mkLayer("textures/checker.png", 4, 2, false, 1.f, 1));
        auto& lp = addShape(s, "LowPolySphere", "sphere", {-2, 5, -4}); lp.sides = 6; lp.rings = 4; lp.smooth = false; lp.scale = {1.3f, 1.3f, 1.3f}; lp.color = {0.9f, 0.8f, 0.2f}; lp.body = lp.dynamic = true;
        auto& co = addShape(s, "Cone", "cone", {0, 1.5f, -2}); co.scale = {1.5f, 2, 1.5f}; co.color = {0.4f, 0.8f, 0.4f}; co.body = co.dynamic = true; co.mass = 2;
        auto& py = addShape(s, "Pyramid", "cone", {3, 1.5f, -2}); py.sides = 4; py.smooth = false; py.scale = {1.5f, 2, 1.5f}; py.color = {0.8f, 0.7f, 0.4f}; py.body = py.dynamic = true; py.mass = 2;
        auto& to = addShape(s, "Torus", "torus", {5, 3, -1}); to.scale = {2, 2, 2}; to.color = {0.8f, 0.4f, 0.8f}; to.body = to.dynamic = true;
    }
    auto& w = s.add("Wall"); w.pos = {6, 1.5f, -4}; w.scale = {1, 3, 8}; w.color = {0.6f, 0.6f, 0.65f}; w.body = true;
    w.faces[0].push_back(mkLayer("textures/bricks.png", 0.4f, 0.4f, true)); w.faces[1] = w.faces[0];   // кирпич на боковых гранях
    { auto& mv = s.add("MovingBox"); mv.pos = {0, 3.6f, -3.5f}; mv.scale = {1.6f, 1.6f, 1.6f}; mv.color = {0.9f, 0.9f, 0.3f}; mv.body = true; mv.script = "scripts/mover.lua";   // двигается скриптом: тень следует за ним
      mv.faces[2].push_back(mkLayer("textures/checker.png", 3, 3, false, 1.f, 1)); }
    addType(s, "spawn", "Spawn2", {3, 1, 4});
    auto& l = addType(s, "light", "RedLight", {6, 3, 2}); l.color = {1, 0.2f, 0.2f}; l.range = 14;
    auto& ex = addType(s, "trigger", "Exit", {-10, 1.5f, -4}); ex.target = "scenes/level2.scene";   // конец уровня
    auto& kz = addType(s, "trigger", "KillZone", {0, -15, 0}); kz.scale = {300, 2, 300}; kz.action = "respawn";
    return s;
}
static Scene demoScene2() {
    Scene s = blankScene(); s.ambient = {0.06f, 0.06f, 0.1f}; s.sun = 0.1f; s.nextScene = "scenes/main.scene";
    for (auto& [k, e] : s.ents) if (e.type == "light") { e.color = {0.3f, 0.5f, 1.f}; e.intensity = 1.5f; }
    for (int i = 0; i < 4; i++) {
        auto& p = s.add("Platform"); p.pos = {(float)i * 5 - 2, 0.5f + i * 1.2f, -8.f - i * 2}; p.scale = {4, 1, 4};
        p.color = {0.5f, 0.5f, 0.6f}; p.body = true;
        p.faces[2].push_back(mkLayer("textures/bricks.png", 0.5f, 0.5f, true));
        glm::vec3 lp = p.pos + glm::vec3(0, 2.5f, 0);
        auto& l = addType(s, "light", "Lamp", lp); l.color = {1.f, 0.6f - 0.1f * i, 0.2f + 0.2f * i}; l.range = 9;
    }
    auto& ex = addType(s, "trigger", "Exit", {13, 5.5f, -14}); ex.target = "scenes/main.scene";
    auto& kz = addType(s, "trigger", "KillZone", {0, -15, 0}); kz.scale = {300, 2, 300}; kz.action = "respawn";
    return s;
}

// Демо комнат: зал, круглая и шестигранная комнаты, коридор и пирамида сшиты проходами; шар — отдельная герметичная комната; свет не выходит наружу и не входит внутрь
static Entity& addRoom(Scene& s, const char* name, const char* mesh, glm::vec3 pos, glm::vec3 scale, int sides = -1) {
    auto& e = addShape(s, name, mesh, pos, sides); e.scale = scale; e.room = true; e.body = true; e.wall = 0.3f; e.color = {0.7f, 0.45f, 0.35f};
    for (int f = 0; f < 6; f++) { e.faces[f].push_back(mkLayer("textures/bricks.png", 0.4f, 0.4f, true)); e.innerFaces[f].push_back(mkLayer("textures/noise.png", 2.f, 2.f, true, 0.35f, 1)); }
    return e;
}
static Scene demoRooms() {
    Scene s; s.sunYaw = 210.f; s.sunPitch = 40.f; s.roomAmbient = 0.2f;
    auto& f = s.add("Ground"); f.pos = {0, -0.5f, 0}; f.scale = {80, 1, 80}; f.color = {0.35f, 0.55f, 0.35f}; f.body = true;
    f.faces[2].push_back(mkLayer("textures/checker.png", 0.5f, 0.5f, true, 1.f, 0, glm::vec3(0.55f, 0.85f, 0.55f)));
    addRoom(s, "Hall", "cube", {0, 2, -6}, {10, 4, 8});
    addRoom(s, "RoundRoom", "cube", {8, 2, -6}, {8, 4, 8}, 24);                        // цилиндр: проход в стене зала повторяет его сечение
    { auto& h = addRoom(s, "HexRoom", "cube", {-8, 2, -6}, {8, 4, 8}, 6); h.smooth = false; }   // шестигранная комната
    addRoom(s, "Orb", "sphere", {0, 4, 16}, {8, 8, 8});                                // отдельный герметичный шар (третья точка спавна — внутри)
    addRoom(s, "Corridor", "cube", {0, 1.5f, -13}, {2.6f, 3, 8});                       // коридор на север
    { auto& p = addRoom(s, "PyramidRoom", "cone", {0, 3.5f, -18.5f}, {8, 7, 8}, 4); p.smooth = false; }
    auto lamp = [&](const char* n, glm::vec3 pos, glm::vec3 col, float inten, float range) { auto& l = addType(s, "light", n, pos); l.color = col; l.intensity = inten; l.range = range; };
    lamp("HallLamp", {0, 3.2f, -6}, {1.f, 0.85f, 0.6f}, 1.6f, 14); lamp("RoundLamp", {8, 3.2f, -6}, {1.f, 0.6f, 0.3f}, 1.4f, 12);
    lamp("HexLamp", {-8, 3.2f, -6}, {0.5f, 0.7f, 1.f}, 1.4f, 12); lamp("OrbLamp", {0, 4, 16}, {1.f, 0.4f, 0.8f}, 1.4f, 10); lamp("CorridorLamp", {0, 2.6f, -13}, {1.f, 1.f, 1.f}, 0.8f, 8);
    lamp("PyramidLamp", {0, 2.5f, -18.5f}, {0.5f, 1.f, 0.5f}, 1.2f, 10);
    lamp("OutsideLamp", {0, 3, 2}, {1.f, 1.f, 1.f}, 3.f, 25);                          // лампа снаружи: освещает наружную стену, но не заходит внутрь
    { auto& pl = addShape(s, "Pillar", "cube", {-2, 2, -6}, 24); pl.scale = {0.8f, 3.4f, 0.8f}; pl.color = {0.8f, 0.8f, 0.75f}; pl.body = true; }
    for (int i = 0; i < 4; i++) { auto& b = s.add("Crate"); b.pos = {2.5f + i * 0.3f, 0.8f + i * 1.05f, -4.5f}; b.color = {0.8f, 0.55f, 0.2f}; b.body = b.dynamic = true; b.faces[0].push_back(mkLayer("textures/stripes.png", 1, 1, false)); }
    { auto& ball = addShape(s, "Ball", "sphere", {-3.5f, 2.5f, -7.f}); ball.scale = {1.2f, 1.2f, 1.2f}; ball.color = {0.9f, 0.3f, 0.3f}; ball.body = ball.dynamic = true; }
    addType(s, "spawn", "Spawn", {-1.f, 1.2f, -5.f}); addType(s, "spawn", "Spawn2", {1.f, 1.2f, -8.f}); addType(s, "spawn", "Spawn3", {0.f, 1.6f, 16.f});
    return s;
}

// ---------------- Сцены на диске, связи ----------------
using Graph = std::vector<std::pair<std::string, std::vector<std::string>>>;
static std::vector<std::string> listScenes() {
    std::vector<std::string> v;
    if (fs::exists("scenes")) for (auto& p : fs::directory_iterator("scenes")) if (p.path().extension() == ".scene") v.push_back("scenes/" + p.path().filename().string());
    std::sort(v.begin(), v.end()); return v;
}
static std::vector<std::string> linksOf(Scene& s) {
    std::vector<std::string> r;
    auto add = [&](const std::string& t) { if (!t.empty() && std::find(r.begin(), r.end(), t) == r.end()) r.push_back(t); };
    add(s.nextScene);
    for (auto& [k, e] : s.ents) if (e.type == "trigger" && e.action == "next_level") add(e.target);
    return r;
}
static Graph buildGraph() {
    Graph g; for (auto& f : listScenes()) { Scene t; t.load(f); g.push_back({f, linksOf(t)}); } return g;
}

// ---------------- UI-хелперы ----------------
static void textField(const char* l, std::string& s) { char b[128]; std::snprintf(b, sizeof b, "%s", s.c_str()); if (ImGui::InputText(l, b, sizeof b)) s = b; }
static bool strCombo(const char* l, std::string& val, std::initializer_list<const char*> opts) {
    bool ch = false;
    if (ImGui::BeginCombo(l, val.c_str())) {
        for (auto o : opts) if (ImGui::Selectable(o, val == o)) { val = o; ch = true; }
        ImGui::EndCombo();
    }
    return ch;
}
static bool strCombo(const char* l, std::string& val, const std::vector<std::string>& opts) {
    bool ch = false;
    if (ImGui::BeginCombo(l, val.empty() ? "(none)" : val.c_str())) {
        if (ImGui::Selectable("(none)", val.empty())) { val.clear(); ch = true; }
        for (const auto& option : opts)
            if (ImGui::Selectable(option.c_str(), val == option)) { val = option; ch = true; }
        ImGui::EndCombo();
    }
    return ch;
}
static bool sceneCombo(const char* l, std::string& val, const std::vector<std::string>& files) {
    bool ch = false;
    if (ImGui::BeginCombo(l, val.empty() ? "(none)" : val.c_str())) {
        if (ImGui::Selectable("(none)", val.empty())) { val.clear(); ch = true; }
        for (auto& f : files) if (ImGui::Selectable(f.c_str(), f == val)) { val = f; ch = true; }
        ImGui::EndCombo();
    }
    return ch;
}

// ---------------- Текстуры: список, импорт ----------------
static std::vector<std::string> g_drops;   // файлы, перетащенные в окно
static void dropCb(GLFWwindow*, int n, const char** paths) { for (int i = 0; i < n; i++) g_drops.push_back(paths[i]); }
static std::string lowerExtension(const fs::path& p) {
    std::string e = p.extension().string(); for (auto& c : e) c = (char)std::tolower((unsigned char)c); return e;
}
static bool isHDRI(const fs::path& p) { return lowerExtension(p) == ".hdr"; }
static bool isImage(const fs::path& p) {
    const std::string e = lowerExtension(p);
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga" || e == ".hdr";
}
static std::vector<std::string> listTextures() {
    std::vector<std::string> v;
    if (fs::exists("textures")) for (auto& p : fs::directory_iterator("textures")) if (isImage(p.path()) && !isHDRI(p.path())) v.push_back("textures/" + p.path().filename().string());
    std::sort(v.begin(), v.end()); return v;
}
static std::vector<std::string> listHDRI() {
    std::vector<std::string> v;
    if (fs::exists("textures")) for (auto& p : fs::directory_iterator("textures")) if (isHDRI(p.path())) v.push_back("textures/" + p.path().filename().string());
    std::sort(v.begin(), v.end()); return v;
}
// Копирует картинку в textures/ и возвращает путь внутри проекта ("" при ошибке)
static std::string importImage(const std::string& src) {
    fs::path p = fs::u8path(src);
    std::error_code ec;
    if (!isImage(p) || !fs::exists(p, ec)) return "";
    fs::create_directories("textures");
    fs::path dst = fs::path("textures") / p.filename();
    if (!fs::exists(dst, ec) || !fs::equivalent(p, dst, ec)) { fs::copy_file(p, dst, fs::copy_options::overwrite_existing, ec); if (ec) return ""; }
    return "textures/" + dst.filename().generic_string();
}
// Параметры формы зависят от типа меша (куб/призма, конус/пирамида, сфера, тор)
static void shapeUI(Entity& e) {
    std::string before = e.mesh;
    strCombo("Shape", e.mesh, {"cube", "sphere", "cone", "torus", "stairs", "none"});
    if (e.mesh != before) defaultShape(e, e.mesh);        // при смене типа — параметры по умолчанию
    if (e.mesh == "cube") { ImGui::SliderInt("Sides", &e.sides, 3, 64); ImGui::TextDisabled("4 = cube, more = prism / cylinder"); }
    else if (e.mesh == "cone") { ImGui::SliderInt("Sides", &e.sides, 3, 64); ImGui::TextDisabled("4 = pyramid, more = cone"); }
    else if (e.mesh == "sphere") { ImGui::SliderInt("Segments", &e.sides, 3, 64); ImGui::SliderInt("Rings", &e.rings, 2, 32); }
    else if (e.mesh == "torus") { ImGui::SliderInt("Ring segments", &e.sides, 3, 64); ImGui::SliderInt("Tube segments", &e.rings, 3, 32); ImGui::SliderFloat("Thickness", &e.inner, 0.05f, 0.95f); }
    else if (e.mesh == "stairs") {
        e.stairSteps = std::clamp(e.stairSteps, 1, 64);
        ImGui::SliderInt("Step count", &e.stairSteps, 1, 64);
        e.stairStepHeight = std::clamp(e.stairStepHeight, 0.005f, 1.f / (float)e.stairSteps);
        ImGui::SliderFloat("Step rise", &e.stairStepHeight, 0.005f, 1.f / (float)e.stairSteps, "%.3f");
        ImGui::Checkbox("Full-width ramp surface", &e.stairRamp);
        ImGui::Checkbox("Slanted underside", &e.stairSlantedUnderside);
        ImGui::TextDisabled("Ramp replaces the stepped top with one continuous walkable slope.");
    }
    if (e.mesh != "none" && e.mesh != "stairs" && !(e.mesh == "cube" && e.sides == 4))
        ImGui::Checkbox("Smooth shading (off = faceted low-poly)", &e.smooth);
    if (e.mesh == "cube" && e.sides != 4) ImGui::TextUnformatted("Side faces share one material slot; top/bottom are separate.");
}
static bool texCombo(const char* l, std::string& val, const std::vector<std::string>& files) {
    bool ch = false;
    if (ImGui::BeginCombo(l, val.empty() ? "(none: solid color)" : val.c_str())) {
        if (ImGui::Selectable("(none: solid color)", val.empty())) { val.clear(); ch = true; }
        for (auto& f : files) if (ImGui::Selectable(f.c_str(), f == val)) { val = f; ch = true; }
        ImGui::EndCombo();
    }
    return ch;
}


// ---------------- Шаблоны экранов меню ----------------
static UIElem mkEl(const char* type, const char* text, float size = 1.f, const char* action = "none", const char* target = "",
                   glm::vec3 color = glm::vec3(1.f), glm::vec3 bg = glm::vec3(0.2f, 0.45f, 0.85f), float w = 320, float h = 52) {
    UIElem e; e.type = type; e.text = text; e.size = size; e.action = action; e.target = target; e.color = color; e.bg = bg; e.w = w; e.h = h; return e;
}
static UIScreen defaultMainMenu() {
    UIScreen s; s.name = "main_menu"; s.bg = {0.05f, 0.07f, 0.12f, 1.f};
    s.els.push_back(mkEl("label", "MiniEngine Demo", 2.6f, "none", "", {1.f, 0.88f, 0.45f}));
    s.els.push_back(mkEl("label", "Shooter sandbox", 0.9f, "none", "", {0.7f, 0.75f, 0.85f}));
    s.els.push_back(mkEl("spacer", "", 1.f, "none", "", glm::vec3(1.f), glm::vec3(0.f), 0, 26));
    s.els.push_back(mkEl("button", "Play", 1.1f, "start_game"));
    s.els.push_back(mkEl("button", "Host game", 1.1f, "host_game", "", glm::vec3(1.f), {0.25f, 0.6f, 0.4f}));
    { UIElem in = mkEl("input", "127.0.0.1", 1.f, "none", "", {0.8f, 0.85f, 0.95f}); in.id = "ip"; in.label = "Server address"; s.els.push_back(in); }
    s.els.push_back(mkEl("button", "Join game", 1.1f, "join_game", "", glm::vec3(1.f), {0.25f, 0.6f, 0.4f}));
    s.els.push_back(mkEl("spacer", "", 1.f, "none", "", glm::vec3(1.f), glm::vec3(0.f), 0, 10));
    s.els.push_back(mkEl("button", "Quit", 1.1f, "quit", "", glm::vec3(1.f), {0.7f, 0.25f, 0.25f}));
    return s;
}
static UIScreen defaultPauseMenu() {
    UIScreen s; s.name = "pause_menu"; s.bg = {0.f, 0.f, 0.f, 0.6f};
    s.els.push_back(mkEl("label", "Paused", 2.2f, "none", "", {1.f, 0.88f, 0.45f}));
    s.els.push_back(mkEl("spacer", "", 1.f, "none", "", glm::vec3(1.f), glm::vec3(0.f), 0, 20));
    s.els.push_back(mkEl("button", "Resume", 1.1f, "resume"));
    s.els.push_back(mkEl("button", "Restart level", 1.1f, "restart", "", glm::vec3(1.f), {0.35f, 0.4f, 0.55f}));
    s.els.push_back(mkEl("button", "Main menu", 1.1f, "main_menu", "", glm::vec3(1.f), {0.35f, 0.4f, 0.55f}));
    s.els.push_back(mkEl("button", "Quit game", 1.1f, "quit", "", glm::vec3(1.f), {0.7f, 0.25f, 0.25f}));
    return s;
}
static UIScreen blankScreen(const std::string& name) {
    UIScreen s; s.name = name; s.els.push_back(mkEl("label", name.c_str(), 2.f)); s.els.push_back(mkEl("button", "Back", 1.f, "open_menu", "main_menu")); return s;
}

// ---------------- Сеть: сервер (выделенный или встроенный в игру) и клиент ----------------
struct NetHost {
    ENetHost* host = nullptr; int nextPid = 1; bool verbose = false;
    bool open(int port) { ENetAddress a{}; a.host = ENET_HOST_ANY; a.port = (enet_uint16)port; host = enet_host_create(&a, 32, 2, 0, 0); return host != nullptr; }
    void close() {
        if (host) {
            for (size_t i = 0; i < host->peerCount; i++) if (host->peers[i].state == ENET_PEER_STATE_CONNECTED) enet_peer_disconnect_now(&host->peers[i], 0);
            enet_host_flush(host); enet_host_destroy(host); host = nullptr;
        }
        nextPid = 1;
    }
    static void sendId(ENetPeer* p, int ent) {
        Buf b; b.put<uint8_t>(3); b.put<int32_t>(ent);
        enet_peer_send(p, 0, enet_packet_create(b.d.data(), b.d.size(), ENET_PACKET_FLAG_RELIABLE));
    }
    void service(Sim& sim) {
        if (!host) return; ENetEvent ev;
        while (enet_host_service(host, &ev, 0) > 0) {
            if (ev.type == ENET_EVENT_TYPE_CONNECT) {
                int pid = nextPid++; ev.peer->data = (void*)(intptr_t)pid;
                sendId(ev.peer, sim.join(pid)); enet_peer_send(ev.peer, 0, pktMaterials(sim.scene));
                if (verbose) { std::printf("Player %d connected\n", pid); std::fflush(stdout); }
            } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                Buf b; b.d.assign(ev.packet->data, ev.packet->data + ev.packet->dataLength);
                const uint8_t packetType = b.get<uint8_t>();
                Input input;
                if (packetType == 1 && readInput(b, input))
                    sim.inputs[(int)(intptr_t)ev.peer->data] = input;
                enet_packet_destroy(ev.packet);
            } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
                sim.leave((int)(intptr_t)ev.peer->data);
                if (verbose) { std::printf("Player disconnected\n"); std::fflush(stdout); }
            }
        }
    }
    void sceneChanged(Sim& sim) {   // уровень сменился: каждому игроку — его новый entity id и материалы
        if (!host) return;
        for (size_t i = 0; i < host->peerCount; i++) {
            ENetPeer* p = &host->peers[i];
            if (p->state == ENET_PEER_STATE_CONNECTED) { sendId(p, sim.rejoined[(int)(intptr_t)p->data]); enet_peer_send(p, 0, pktMaterials(sim.scene)); }
        }
    }
    void broadcast(Sim& sim) { if (!host) return; enet_host_broadcast(host, 0, pktSnapshot(sim.scene)); enet_host_flush(host); }
};
struct NetClient {
    ENetHost* host = nullptr; ENetPeer* peer = nullptr; double t0 = 0;
    bool connect(const std::string& ip, int port, double now) {
        host = enet_host_create(nullptr, 1, 2, 0, 0); if (!host) return false;
        ENetAddress a{}; if (enet_address_set_host(&a, ip.c_str()) != 0) { close(); return false; }
        a.port = (enet_uint16)port; peer = enet_host_connect(host, &a, 2, 0); t0 = now;
        if (!peer) { close(); return false; } return true;
    }
    bool up() const { return peer && peer->state == ENET_PEER_STATE_CONNECTED; }
    void close() { if (host) { if (peer) enet_peer_disconnect_now(peer, 0); enet_host_flush(host); enet_host_destroy(host); } host = nullptr; peer = nullptr; }
};

static int runServer(const std::string& scenePath) {
    NetHost h; h.verbose = true;
    if (!h.open(PORT)) { std::fprintf(stderr, "Cannot open port %d\n", PORT); return 1; }
    Sim sim;
    sim.persistentStateEnabled = true;
    sim.runtimeStateScope = "server";
    if (!sim.scene.loadRuntime(scenePath, sim.runtimeStateScope)) { std::fprintf(stderr, "Cannot load scene %s\n", scenePath.c_str()); return 1; }
    sim.scenePath = scenePath;
    sim.start();
    std::printf("Server started on port %d, scene %s\n", PORT, scenePath.c_str()); std::fflush(stdout);
    auto last = std::chrono::steady_clock::now(); float acc = 0;
    while (true) {
        h.service(sim);
        sim.processSceneTransition();
        if (sim.needsSceneResourcePreparation())
            sim.completeSceneResourcePreparation(); // Dedicated server has no renderer/GPU resources.
        auto now = std::chrono::steady_clock::now(); acc += std::chrono::duration<float>(now - last).count(); last = now;
        constexpr int MAX_CATCHUP_STEPS = 5;
        int steps = 0;
        while (acc >= STEP && steps < MAX_CATCHUP_STEPS) {
            sim.update(STEP);
            if (sim.sceneChanged) { sim.sceneChanged = false; h.sceneChanged(sim); }
            h.broadcast(sim);
            acc -= STEP;
            ++steps;
        }
        // Не пытаемся бесконечно догонять реальное время после долгой остановки/просадки.
        if (steps == MAX_CATCHUP_STEPS && acc >= STEP)
            acc = std::fmod(acc, STEP);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

int main(int argc, char** argv) {
    vfs::mount(vfs::selfPath());                       // если в конце exe лежит архив игры — работаем из него
    const bool packedGame = vfs::packed();
    Project proj; proj.load();
    std::string mode = packedGame ? "game" : "editor", scenePath, hostName = "127.0.0.1", outDir = "build_out", shotPath;
    float cam[5] = {0, 2, 8, 0, 0}; int shotW = 960, shotH = 540;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--play" || a == "--editor" || a == "--server" || a == "--client" || a == "--game" || a == "--build") mode = a.substr(2);
        else if (a == "--scene" && i + 1 < argc) scenePath = argv[++i];
        else if (a == "--host" && i + 1 < argc) hostName = argv[++i];
        else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--shot" && i + 1 < argc) { mode = "shot"; shotPath = argv[++i]; }            // снимок кадра в PNG без интерфейса (для автотестов)
        else if (a == "--cam" && i + 1 < argc) std::sscanf(argv[++i], "%f,%f,%f,%f,%f", &cam[0], &cam[1], &cam[2], &cam[3], &cam[4]);   // x,y,z,yaw,pitch
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &shotW, &shotH);
    }
    if (scenePath.empty()) scenePath = proj.start;
    if (!packedGame) {   // режим разработки: создаём демо-ресурсы, если их ещё нет
        fs::create_directories("scenes");
        if (!fs::exists(scenePath)) { demoScene().save(scenePath); if (!fs::exists("scenes/level2.scene")) demoScene2().save("scenes/level2.scene"); }
        if (!fs::exists("scenes/rooms.scene")) demoRooms().save("scenes/rooms.scene");
        if (vfs::list("ui", ".ui").empty()) { fs::create_directories("ui"); defaultMainMenu().save("ui/main_menu.ui"); defaultPauseMenu().save("ui/pause_menu.ui"); }
        if (!fs::exists("project.cfg")) proj.save();
    }
    if (mode == "build") {   // сборка без окна: engine --build [--out папка]
        std::string msg; bool ok = packer::buildGame(proj, vfs::selfPath(), outDir, msg);
        std::printf("%s%s\n", ok ? "" : "ERROR: ", msg.c_str()); return ok ? 0 : 1;
    }
    if (enet_initialize() != 0) {
        std::fprintf(stderr, "Cannot initialize ENet\n");
        return 1;
    }
    if (mode == "server") return runServer(scenePath);

    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
    const bool editorMode = mode == "editor";
    if (mode == "shot") glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(mode == "shot" ? shotW : editorMode ? 1280 : proj.width, mode == "shot" ? shotH : editorMode ? 720 : proj.height, editorMode ? "MiniEngine Editor" : proj.name.c_str(), nullptr, nullptr);
    if (!win) { std::fprintf(stderr, "Cannot create window / OpenGL 3.3\n"); return 1; }
    glfwMakeContextCurrent(win); glfwSwapInterval(1);
    glewExperimental = GL_TRUE; glewInit();
    Renderer R; R.init();

    // CPU-side font atlas smoke test. Text rendering and GPU atlas upload
    // are integrated in the next UI renderer stage.
    ui::UIFontManager uiFonts;
    if (uiFonts.initialize()) {
        std::vector<std::string> fontFiles = vfs::list("fonts", ".ttf");
        const auto otfFiles = vfs::list("fonts", ".otf");
        fontFiles.insert(fontFiles.end(), otfFiles.begin(), otfFiles.end());
        if (!fontFiles.empty() && uiFonts.loadFont(fontFiles.front())) {
            const unsigned int testCodepoints[] = {
                0x0041, 0x0055, 0x0052, // A U R
                0x041F, 0x0440, 0x0438, 0x0432, 0x0435, 0x0442 // Привет
            };
            unsigned int rasterized = 0;
            for (unsigned int codepoint : testCodepoints) {
                if (uiFonts.requestGlyph(fontFiles.front(), 24, codepoint))
                    ++rasterized;
            }
            std::fprintf(stdout, "[ui-font] rasterized %u/%zu test glyphs (including Cyrillic)\n",
                         rasterized, sizeof(testCodepoints) / sizeof(testCodepoints[0]));
            std::fprintf(stdout, "[ui-font] atlas cached %zu glyphs in %zu page(s)\n",
                         uiFonts.cachedGlyphCount(), uiFonts.atlasPageCount());
        } else {
            std::fprintf(stderr, "[ui-font] no loadable TTF/OTF font found in fonts/\n");
        }
    }

    // Temporary visual smoke test for the new retained UI pipeline.
    ui::UIRuntime uiRuntime;
    ui::UIRenderer uiRenderer;
    ui::UIPaintCommandList uiPaintCommands;
    if (!uiRenderer.initialize())
        std::fprintf(stderr, "[ui] renderer initialization failed; UI test overlay disabled\n");

    ui::UILayer* uiTestLayer = uiRuntime.createLayer("UI Renderer Test", 1000);
    if (uiTestLayer) {
        uiTestLayer->setDisplaySpace(ui::UIDisplaySpace::ScreenOverlay);
        uiTestLayer->setInputPolicy(ui::UIInputPolicy::None);

        auto testDocument = std::make_unique<ui::UIDocument>("renderer_smoke_test");
        auto card = std::make_unique<ui::UIPanel>(testDocument->createId(), "Test Card");
        card->transform().position = {24.f, 24.f};
        card->transform().size = {300.f, 160.f};
        card->appearance().tint = {0.055f, 0.075f, 0.085f, 0.96f};

        auto accent = std::make_unique<ui::UIPanel>(testDocument->createId(), "Accent");
        accent->transform().position = {0.f, 0.f};
        accent->transform().size = {300.f, 4.f};
        accent->appearance().tint = {0.20f, 0.82f, 0.88f, 1.f};
        card->addChild(std::move(accent));

        auto sampleA = std::make_unique<ui::UIPanel>(testDocument->createId(), "Sample A");
        sampleA->transform().position = {16.f, 24.f};
        sampleA->transform().size = {104.f, 64.f};
        sampleA->appearance().tint = {0.91f, 0.63f, 0.20f, 1.f};
        card->addChild(std::move(sampleA));

        auto sampleB = std::make_unique<ui::UIPanel>(testDocument->createId(), "Sample B");
        sampleB->transform().position = {132.f, 24.f};
        sampleB->transform().size = {112.f, 64.f};
        sampleB->appearance().tint = {0.20f, 0.82f, 0.88f, 0.72f};
        card->addChild(std::move(sampleB));

        auto sampleText = std::make_unique<ui::UIText>(testDocument->createId(), "Cyrillic Text Test");
        sampleText->transform().position = {16.f, 104.f};
        sampleText->transform().size = {268.f, 38.f};
        sampleText->setText("Привет, MiniEngine!");
        sampleText->setFontSize(22.f);
        sampleText->setAlignment(ui::UITextAlignment::Left);
        sampleText->setVerticalAlignment(ui::UITextVerticalAlignment::Center);
        sampleText->appearance().tint = {0.94f, 0.96f, 0.98f, 1.f};
        card->addChild(std::move(sampleText));

        if (testDocument->addChild(testDocument->root()->id(), std::move(card)))
            uiTestLayer->addDocument(std::move(testDocument));
    }
    glfwSetDropCallback(win, dropCb);
    if (mode == "shot") {   // один кадр сцены с заданной камерой -> PNG
        Scene sc; if (!sc.load(scenePath)) { std::fprintf(stderr, "Cannot load %s\n", scenePath.c_str()); uiRuntime.clear(); uiRenderer.shutdown(); R.shutdown(); glfwTerminate(); return 1; }
        ensureRooms(sc, false);
        int W, H; glfwGetFramebufferSize(win, &W, &H); glViewport(0, 0, W, H);
        float yw = glm::radians(cam[3]), pt = glm::radians(cam[4]); glm::vec3 eye(cam[0], cam[1], cam[2]);
        glm::vec3 fw{-std::sin(yw) * std::cos(pt), std::sin(pt), -std::cos(yw) * std::cos(pt)};
        glm::mat4 pr = glm::perspective(glm::radians(70.f), W / (float)H, 0.1f, 500.f);
        for (int f = 0; f < 3; f++) { R.draw(sc, glm::lookAt(eye, eye + fw, {0, 1, 0}), pr, eye, -1, -1, false); glfwSwapBuffers(win); }
        R.draw(sc, glm::lookAt(eye, eye + fw, {0, 1, 0}), pr, eye, -1, -1, false);
        std::vector<unsigned char> px((size_t)W * H * 3), flip((size_t)W * H * 3); glReadBuffer(GL_BACK); glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < H; y++) std::memcpy(&flip[(size_t)y * W * 3], &px[(size_t)(H - 1 - y) * W * 3], (size_t)W * 3);
        stbi_write_png(shotPath.c_str(), W, H, 3, flip.data(), W * 3); std::printf("saved %s\n", shotPath.c_str()); uiRuntime.clear(); uiRenderer.shutdown(); R.shutdown(); glfwTerminate(); return 0;
    }

    // Dedicated server and screenshot modes never initialize an audio device.
    AudioSystem audio;
    audio.initialize();
    audio.setMasterVolume(proj.audioMasterVolume);
    audio.setBusVolume(AudioBus::Environment, proj.audioEnvironmentVolume);
    audio.setBusVolume(AudioBus::Effects, proj.audioEffectsVolume);
    audio.setBusVolume(AudioBus::Music, proj.audioMusicVolume);

    // ImGui: нужен и в игре (меню), и в редакторе
    ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = editorMode ? "imgui.ini" : nullptr;
    static std::string fontData;
    { auto fonts = vfs::list("fonts", ".ttf");     // шрифт с кириллицей из папки fonts/
      if (!fonts.empty() && vfs::read(fonts[0], fontData)) {
          ImFontConfig cfg; cfg.FontDataOwnedByAtlas = false;
          io.Fonts->AddFontFromMemoryTTF((void*)fontData.data(), (int)fontData.size(), 17.f, &cfg, io.Fonts->GetGlyphRangesCyrillic());
          g_uiFonts.menu = io.Fonts->AddFontFromMemoryTTF((void*)fontData.data(), (int)fontData.size(), 56.f, &cfg, io.Fonts->GetGlyphRangesCyrillic());
          g_uiFonts.base = 24.f / 56.f;
      } }
    ImGui_ImplGlfw_InitForOpenGL(win, true); ImGui_ImplOpenGL3_Init("#version 330");

    // ---- состояние ----
    std::unique_ptr<Sim> sim = std::make_unique<Sim>();
    sim->audio = &audio;
    Scene edit; NetHost nhost; NetClient ncl;
    int netMode = 0;                        // 0 = одиночная, 1 = хост (listen-server), 2 = клиент
    bool playing = false;                   // идёт игра (есть мир)
    bool hostAfterInitialLoad = false;
    bool preview = false;                   // редактор: тест меню без мира
    bool connectedOnce = false;
    int myEnt = -1, sel = -1;
    std::unordered_set<int> selectedEntities;
    std::vector<Entity> entityClipboard;
    bool hierarchyOpen = true, surfacePropertiesOpen = true, inspectorOpen = true;
    bool scenesOpen = true, texturesOpen = true, levelGraphOpen = true;
    bool projectBuildOpen = true, uiEditorOpen = true, skyboxOpen = true;
    bool createObjectsOpen = true, booleanWindowOpen = true, playerSettingsOpen = false;
    bool audioMixerOpen = false;
    std::string menu, curGameScene, status; double statusUntil = 0;
    struct ConsoleEntry { double time = 0.0; std::string level, message; };
    std::vector<ConsoleEntry> consoleEntries;
    bool consoleOpen = true, consoleAutoScroll = true;
    bool consoleShowInfo = true, consoleShowWarning = true, consoleShowError = true, consoleShowDebug = true;
    char consoleSearch[256] = "";
    auto logMessage = [&](const char* level, const std::string& message) {
        consoleEntries.push_back({glfwGetTime(), level, message});
        constexpr size_t CONSOLE_ENTRY_LIMIT = 3000;
        if (consoleEntries.size() > CONSOLE_ENTRY_LIMIT)
            consoleEntries.erase(consoleEntries.begin(), consoleEntries.begin() +
                static_cast<std::ptrdiff_t>(consoleEntries.size() - CONSOLE_ENTRY_LIMIT));
    };
    std::unordered_map<std::string, UIScreen> screens; std::unordered_map<std::string, std::string> uiVars;
    auto loadScreens = [&]() {
        screens.clear();
        for (auto& p : vfs::list("ui", ".ui")) { UIScreen s; if (s.load(p)) { s.name = fs::path(p).stem().string(); screens[s.name] = s; } }
    };
    loadScreens();
    std::string curPath = scenePath;
    std::vector<std::string> sceneFiles, texFiles, hdriFiles; Graph graph; char newName[64] = "level3";
    int curFace = 0; bool polygonPaintMode = false; int selectedSurfaceEntity = -1, selectedSurfaceId = -1; std::unordered_map<int, std::unordered_set<int>> selectedSurfaces; char impPath[260] = ""; std::string texMsg, buildMsg;
    std::string curUI; int selEl = -1; bool uiPreview = false; char newUI[64] = "settings";
    auto refresh = [&]() { sceneFiles = listScenes(); graph = buildGraph(); texFiles = listTextures(); hdriFiles = listHDRI(); };
    auto setStatus = [&](const std::string& m) {
        status = m; statusUntil = glfwGetTime() + 4.0;
        const char* level = (m.rfind("Boolean failed", 0) == 0 ||
            m.rfind("Cannot", 0) == 0 || m.rfind("Error", 0) == 0) ? "ERROR" : "INFO";
        if (m.find(" applied to ") != std::string::npos) level = "DEBUG";
        logMessage(level, m);
    };
    float yaw = 0, pitch = 0;

    // ---- запуск / остановка игры ----
    auto stopGame = [&]() { hostAfterInitialLoad = false; if (playing && netMode != 2 && sim) sim->saveCurrentScene(); audio.stopAll(); R.releaseSceneResources(); nhost.close(); ncl.close(); sim = std::make_unique<Sim>(); sim->audio = &audio; playing = false; myEnt = -1; netMode = 0; connectedOnce = false; };
    auto startSingle = [&](const std::string& path) -> bool {
        if (path.empty()) { setStatus("No start scene is configured"); return false; }
        stopGame();
        // Play-in-editor is deliberately isolated: it must never read or write persistent world saves.
        sim->persistentStateEnabled = !editorMode;
        curGameScene = path;
        sim->beginInitialSceneLoad(path);
        playing = true; netMode = 0; menu.clear(); yaw = pitch = 0;
        return true;
    };
    auto startHost = [&](const std::string& path) {
        if (!startSingle(path)) return;
        hostAfterInitialLoad = true;
    };
    auto startJoin = [&](const std::string& ip) {
        stopGame();
        if (!ncl.connect(ip, PORT, glfwGetTime())) { setStatus("Cannot connect to " + ip); return; }
        netMode = 2; playing = true; menu.clear(); yaw = pitch = 0;
    };
    bool isFull = false; int wx = 100, wy = 100, ww = 1280, wh = 720;
    auto setFullscreen = [&](bool f) {
        if (f == isFull) return;
        if (f) { glfwGetWindowPos(win, &wx, &wy); glfwGetWindowSize(win, &ww, &wh); GLFWmonitor* m = glfwGetPrimaryMonitor(); const GLFWvidmode* vm = glfwGetVideoMode(m); glfwSetWindowMonitor(win, m, 0, 0, vm->width, vm->height, vm->refreshRate); }
        else glfwSetWindowMonitor(win, nullptr, wx, wy, ww, wh, 0);
        isFull = f;
    };
    auto doAction = [&](const std::string& act, const std::string& tgt) {
        if (act == "start_game") startSingle(tgt.empty() ? proj.start : tgt);
        else if (act == "host_game") startHost(tgt.empty() ? proj.start : tgt);
        else if (act == "join_game") startJoin(uiVars.count("ip") && !uiVars["ip"].empty() ? uiVars["ip"] : hostName);
        else if (act == "resume") menu.clear();
        else if (act == "restart") { if (playing && netMode == 0) startSingle(curGameScene); }
        else if (act == "main_menu") {
            stopGame();
            if (editorMode && !preview) menu.clear();
            else if (screens.count(proj.mainMenu)) menu = proj.mainMenu;
            else if (editorMode) { preview = false; menu.clear(); } else glfwSetWindowShouldClose(win, 1);
        }
        else if (act == "open_menu") { if (screens.count(tgt)) menu = tgt; }
        else if (act == "toggle_fullscreen") setFullscreen(!isFull);
        else if (act == "quit") { if (editorMode) { stopGame(); preview = false; menu.clear(); } else glfwSetWindowShouldClose(win, 1); }
    };
    auto saveAll = [&]() { edit.save(curPath); for (auto& [n, s] : screens) { fs::create_directories("ui"); s.save("ui/" + n + ".ui"); } proj.save(); };
    enum class EditorSceneLoadPhase { Idle, Saving, Reading, Geometry, Resources, Activating, Complete };
    EditorSceneLoadPhase editorLoadPhase = EditorSceneLoadPhase::Idle;
    std::string editorLoadingPath;
    std::unique_ptr<Scene> editorStagedScene;
    float editorLoadProgress = 0.f;
    std::string editorHdriBuildPath;
    std::string editorSkyboxBuildPath;
    auto openScene = [&](const std::string& p) {
        if (playing || p.empty() || p == curPath || editorLoadPhase != EditorSceneLoadPhase::Idle) return;
        editorLoadingPath = p;
        editorStagedScene.reset();
        editorLoadProgress = 0.f;
        editorLoadPhase = EditorSceneLoadPhase::Saving;
    };

    if (editorMode) { edit.load(scenePath); refresh(); if (!screens.empty()) curUI = screens.begin()->first; }
    else if (proj.fullscreen) setFullscreen(true);


    if (mode == "play") startSingle(scenePath);
    else if (mode == "client") startJoin(hostName);
    else if (mode == "game") { if (screens.count(proj.mainMenu)) menu = proj.mainMenu; else startSingle(scenePath); }

    glm::vec3 ecam{0, 6, 12}; float eyaw = 0, epitch = -20;     // камера редактора
    double lx = 0, ly = 0; bool camDrag = false, captured = false, escPrev = false, leftMousePrev = false; int ignoreLook = 2;
    // Режимы трансформации редактора: W = Move, E = Rotate, R = Scale.
    enum class GizmoMode { Move, Rotate, Scale };
    GizmoMode gizmoMode = GizmoMode::Move;
    bool prevW = false, prevE = false, prevR = false;
    bool gizmoDragging = false;
    int gizmoDragAxis = -1;
    glm::vec3 gizmoPivot{0.f}, gizmoAxis{0.f};
    glm::vec2 gizmoAxisScreen{0.f}, gizmoMouseStart{0.f}, gizmoCenterScreen{0.f};
    float gizmoWorldPerPixel = 0.f;
    struct GizmoSnapshot {
        int id;
        glm::vec3 localPos, localRot, localScale, worldPos;
        glm::mat4 parentWorld;
    };
    std::vector<GizmoSnapshot> gizmoSnapshot;
    struct SceneHistory {
        std::vector<Scene> undo, redo;
        Scene baseline, pendingBefore;
        std::string baselineState;
        bool pending = false;
        double lastChange = 0.0, lastProbe = 0.0;
    } history;
    auto sceneState = [&]() {
        return std::to_string(edit.next) + "\n" + edit.serialize();
    };
    auto resetHistory = [&]() {
        history.undo.clear(); history.redo.clear(); history.pending = false;
        history.baseline = edit; history.baselineState = sceneState();
        history.lastChange = history.lastProbe = glfwGetTime();
    };
    auto pushUndo = [&](const Scene& snapshot) {
        constexpr size_t HISTORY_LIMIT = 64;
        if (history.undo.size() >= HISTORY_LIMIT) history.undo.erase(history.undo.begin());
        history.undo.push_back(snapshot);
        history.redo.clear();
    };
    auto captureHistory = [&]() {
        const double nowTime = glfwGetTime();
        const std::string currentState = sceneState();
        if (currentState != history.baselineState) {
            if (!history.pending) {
                history.pendingBefore = history.baseline;
                history.pending = true;
            }
            history.lastChange = nowTime;
            history.baselineState = currentState;
        } else if (history.pending && nowTime - history.lastChange >= 0.35) {
            pushUndo(history.pendingBefore);
            history.pending = false;
            history.baseline = edit;
        }
        history.lastProbe = nowTime;
    };
    auto flushHistory = [&]() {
        captureHistory();
        if (history.pending) {
            pushUndo(history.pendingBefore);
            history.pending = false;
        }
        // Start the next edit from the exact state that was just committed.
        history.baseline = edit;
        history.baselineState = sceneState();
        history.lastChange = history.lastProbe = glfwGetTime();
    };
    auto restoreHistorySelection = [&]() {
        for (auto it = selectedEntities.begin(); it != selectedEntities.end();) {
            if (!edit.get(*it)) it = selectedEntities.erase(it);
            else ++it;
        }
        if (!edit.get(sel)) sel = selectedEntities.empty() ? -1 : *selectedEntities.begin();
        if (sel >= 0) selectedEntities.insert(sel);
        gizmoDragging = false;
        gizmoDragAxis = -1;
        gizmoSnapshot.clear();
    };
    auto undoScene = [&]() {
        flushHistory();
        if (history.undo.empty()) { setStatus("Nothing to undo."); return; }
        history.redo.push_back(edit);
        edit = std::move(history.undo.back());
        history.undo.pop_back();
        restoreHistorySelection();
        history.baseline = edit; history.baselineState = sceneState();
        history.pending = false; history.lastProbe = glfwGetTime();
        setStatus("Undo");
    };
    auto redoScene = [&]() {
        flushHistory();
        if (history.redo.empty()) { setStatus("Nothing to redo."); return; }
        if (history.undo.size() >= 64) history.undo.erase(history.undo.begin());
        history.undo.push_back(edit);
        edit = std::move(history.redo.back());
        history.redo.pop_back();
        restoreHistorySelection();
        history.baseline = edit; history.baselineState = sceneState();
        history.pending = false; history.lastProbe = glfwGetTime();
        setStatus("Redo");
    };
    resetHistory();
    auto deleteSelectedEntities = [&]() {
        if (selectedEntities.empty()) return;
        flushHistory();
        std::vector<int> roots;
        for (int id : selectedEntities) {
            if (!edit.get(id)) continue;
            bool coveredBySelectedParent = false;
            const Entity* current = edit.get(id);
            std::unordered_set<int> visited;
            while (current && current->parent >= 0 && visited.insert(current->id).second) {
                if (selectedEntities.count(current->parent)) { coveredBySelectedParent = true; break; }
                current = edit.get(current->parent);
            }
            if (!coveredBySelectedParent) roots.push_back(id);
        }
        for (int id : roots) edit.remove(id);
        selectedEntities.clear(); selectedSurfaceEntity = selectedSurfaceId = -1;
        selectedSurfaces.clear(); sel = -1;
        gizmoDragging = false; gizmoDragAxis = -1; gizmoSnapshot.clear();
        setStatus("Deleted selected object(s).");
    };
    auto copySelectedEntities = [&]() {
        entityClipboard.clear();
        std::vector<int> ids(selectedEntities.begin(), selectedEntities.end());
        std::sort(ids.begin(), ids.end());
        for (int id : ids) if (const Entity* e = edit.get(id)) entityClipboard.push_back(*e);
        if (!entityClipboard.empty()) setStatus("Copied " + std::to_string(entityClipboard.size()) + " object(s).");
    };
    auto pasteEntities = [&]() {
        if (entityClipboard.empty()) return;
        flushHistory();
        std::unordered_map<int, int> remap;
        for (const Entity& source : entityClipboard) remap[source.id] = edit.next++;
        selectedEntities.clear();
        for (const Entity& source : entityClipboard) {
            Entity clone = source;
            clone.id = remap.at(source.id);
            auto parent = remap.find(source.parent);
            clone.parent = parent == remap.end() ? -1 : parent->second;
            // Offset only copied roots; children keep their local transforms.
            if (parent == remap.end()) clone.pos += glm::vec3(1.f, 0.f, 0.f);
            edit.ents[clone.id] = std::move(clone);
            selectedEntities.insert(remap.at(source.id));
        }
        sel = selectedEntities.empty() ? -1 : *std::max_element(selectedEntities.begin(), selectedEntities.end());
        selectedSurfaceEntity = selectedSurfaceId = -1; selectedSurfaces.clear();
        gizmoDragging = false; gizmoDragAxis = -1; gizmoSnapshot.clear();
        setStatus("Pasted " + std::to_string(entityClipboard.size()) + " object(s).");
    };
    auto duplicateSelectedEntities = [&]() {
        if (selectedEntities.empty() && sel >= 0 && edit.get(sel)) selectedEntities.insert(sel);
        copySelectedEntities(); pasteEntities();
    };
    auto last = std::chrono::steady_clock::now(); float acc = 0;
    bool prevUndoKey = false, prevRedoKey = false;
    bool prevDeleteKey = false, prevCopyKey = false, prevPasteKey = false;
    bool runtimeResourcesReleased = false, editorResourcesReleased = false;
    std::string shownSceneLoadError;

    while (!glfwWindowShouldClose(win)) {
        glfwPollEvents();
        auto now = std::chrono::steady_clock::now(); float dt = std::chrono::duration<float>(now - last).count(); last = now;
        dt = std::min(dt, 0.1f);
        audio.update();
        double mx, my; glfwGetCursorPos(win, &mx, &my); float dx = (float)(mx - lx), dy = (float)(my - ly); lx = mx; ly = my;
        auto key = [&](int k) { return glfwGetKey(win, k) == GLFW_PRESS; };
        ImGui_ImplOpenGL3_NewFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame();
        if (playing && sim) {
            if (sim->isSceneLoading() && !runtimeResourcesReleased) {
                R.releaseSceneResources();
                runtimeResourcesReleased = true;
            }
            sim->processSceneTransition();
            if (sim->needsSceneResourcePreparation()) {
                if (Scene* staged = sim->getStagedScene()) {
                    if (R.prepareSceneStep(*staged, 1)) {
                        sim->sceneLoadProgress = 0.7f;
                        sim->completeSceneResourcePreparation();
                    } else {
                        sim->sceneLoadProgress = 0.5f + 0.2f * R.scenePreparationProgress();
                    }
                } else {
                    sim->completeSceneResourcePreparation();
                }
            }
            const std::string& loadError = sim->getSceneLoadError();
            if (!loadError.empty() && loadError != shownSceneLoadError) { setStatus(loadError); shownSceneLoadError = loadError; }
            if (sim->initialSceneLoad && sim->sceneLoadPhase == Sim::SceneLoadPhase::Failed) {
                sim->initialSceneLoad = false;
                sim->sceneLoadPhase = Sim::SceneLoadPhase::Idle;
                sim->loadingScenePath.clear();
                playing = false; netMode = 0; myEnt = -1; hostAfterInitialLoad = false;
                shownSceneLoadError.clear();
                if (screens.count(proj.mainMenu)) menu = proj.mainMenu;
            }
            if (!sim->isSceneLoading()) runtimeResourcesReleased = false;
            if (hostAfterInitialLoad && sim->sceneLoadPhase == Sim::SceneLoadPhase::Idle && playing) {
                hostAfterInitialLoad = false;
                if (nhost.open(PORT)) { netMode = 1; setStatus("Hosting on port " + std::to_string(PORT) + " - friends can join with your IP"); }
                else setStatus("Cannot open port " + std::to_string(PORT) + " (already in use?)");
            }
        }
        if (editorLoadPhase != EditorSceneLoadPhase::Idle) {
            if (!editorResourcesReleased) {
                R.releaseSceneResources();
                editorResourcesReleased = true;
            }
            switch (editorLoadPhase) {
                case EditorSceneLoadPhase::Saving:
                    if (!edit.save(curPath)) {
                        setStatus("Cannot save scene: " + curPath);
                        editorLoadPhase = EditorSceneLoadPhase::Idle;
                    } else {
                        editorLoadProgress = 0.2f;
                        editorLoadPhase = EditorSceneLoadPhase::Reading;
                    }
                    break;
                case EditorSceneLoadPhase::Reading:
                    editorStagedScene = std::make_unique<Scene>();
                    if (!editorStagedScene->load(editorLoadingPath)) {
                        setStatus("Cannot load scene: " + editorLoadingPath);
                        editorStagedScene.reset();
                        editorLoadPhase = EditorSceneLoadPhase::Idle;
                    } else {
                        editorLoadProgress = 0.5f;
                        editorLoadPhase = EditorSceneLoadPhase::Geometry;
                    }
                    break;
                case EditorSceneLoadPhase::Geometry:
                    ensureRooms(*editorStagedScene);
                    editorLoadProgress = 0.65f;
                    editorLoadPhase = EditorSceneLoadPhase::Resources;
                    break;
                case EditorSceneLoadPhase::Resources:
                    if (R.prepareSceneStep(*editorStagedScene, 1)) {
                        editorLoadProgress = 0.9f;
                        editorLoadPhase = EditorSceneLoadPhase::Activating;
                    } else {
                        editorLoadProgress = 0.65f + 0.24f * R.scenePreparationProgress();
                    }
                    break;
                case EditorSceneLoadPhase::Complete:
                    editorLoadPhase = EditorSceneLoadPhase::Idle;
                    break;
                case EditorSceneLoadPhase::Activating:
                    edit = std::move(*editorStagedScene);
                    editorStagedScene.reset();
                    curPath = editorLoadingPath;
                    editorLoadingPath.clear();
                    sel = -1;
                    selectedEntities.clear();
                    selectedSurfaceEntity = selectedSurfaceId = -1;
                    selectedSurfaces.clear();
                    refresh();
                    resetHistory();
                    editorLoadProgress = 1.f;
                    editorLoadPhase = EditorSceneLoadPhase::Complete;
                    break;
                case EditorSceneLoadPhase::Idle:
                    break;
            }
            if (editorLoadPhase == EditorSceneLoadPhase::Idle) editorResourcesReleased = false;
        }

        // Prepare an HDRI immediately after it is selected in Surface Properties.
        // Decoding runs on ResourceManager's worker; one cubemap face is built per frame.
        if (!playing && editorLoadPhase == EditorSceneLoadPhase::Idle &&
            !editorHdriBuildPath.empty()) {
            if (R.prepareEnvironmentStep(editorHdriBuildPath)) {
                if (R.environmentPreparationFailed(editorHdriBuildPath))
                    setStatus("Cannot build HDRI cubemap: " + editorHdriBuildPath);
                else
                    setStatus("HDRI cubemap ready: " + editorHdriBuildPath);
                editorHdriBuildPath.clear();
            }
        }

        // ----- Esc: пауза / возобновление / выход из теста меню -----
        bool escDown = key(GLFW_KEY_ESCAPE), escPressed = escDown && !escPrev; escPrev = escDown;
        if (escPressed) {
            if (playing && menu.empty()) { if (screens.count(proj.pauseMenu)) menu = proj.pauseMenu; else doAction("quit", ""); }
            else if (playing && menu == proj.pauseMenu) menu.clear();
            else if (editorMode && preview && !playing) { preview = false; menu.clear(); }
        }
        const bool editing = editorMode && !playing && !preview && editorLoadPhase == EditorSceneLoadPhase::Idle;
        const bool ctrlDown = key(GLFW_KEY_LEFT_CONTROL) || key(GLFW_KEY_RIGHT_CONTROL);
        const bool shiftDown = key(GLFW_KEY_LEFT_SHIFT) || key(GLFW_KEY_RIGHT_SHIFT);
        const bool undoDown = editing && ctrlDown && key(GLFW_KEY_Z) && !shiftDown;
        const bool redoDown = editing && ctrlDown && (key(GLFW_KEY_Y) || (key(GLFW_KEY_Z) && shiftDown));
        if (editing && !io.WantCaptureKeyboard) {
            if (undoDown && !prevUndoKey) undoScene();
            else if (redoDown && !prevRedoKey) redoScene();
            const bool deleteDown = key(GLFW_KEY_DELETE);
            const bool copyDown = ctrlDown && key(GLFW_KEY_C);
            const bool pasteDown = ctrlDown && key(GLFW_KEY_V);
            if (deleteDown && !prevDeleteKey) deleteSelectedEntities();
            if (copyDown && !prevCopyKey) copySelectedEntities();
            if (pasteDown && !prevPasteKey) pasteEntities();
            prevDeleteKey = deleteDown; prevCopyKey = copyDown; prevPasteKey = pasteDown;
        } else {
            prevDeleteKey = key(GLFW_KEY_DELETE);
            prevCopyKey = ctrlDown && key(GLFW_KEY_C);
            prevPasteKey = ctrlDown && key(GLFW_KEY_V);
        }
        prevUndoKey = undoDown; prevRedoKey = redoDown;
        const bool keyW = key(GLFW_KEY_W), keyE = key(GLFW_KEY_E), keyR = key(GLFW_KEY_R);
        if (editing && !io.WantCaptureKeyboard && !camDrag) {
            if (keyW && !prevW) { gizmoMode = GizmoMode::Move; gizmoDragging = false; }
            if (keyE && !prevE) { gizmoMode = GizmoMode::Rotate; gizmoDragging = false; }
            if (keyR && !prevR) { gizmoMode = GizmoMode::Scale; gizmoDragging = false; }
        }
        prevW = keyW; prevE = keyE; prevR = keyR;

        bool wantCapture = false;
        if (editing) {
            bool over = io.WantCaptureMouse, rmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
            if (rmb && !camDrag && !over) camDrag = true;
            if (!rmb) camDrag = false;
            wantCapture = camDrag;
            if (camDrag && ignoreLook == 0) {
                eyaw -= dx * 0.15f; epitch = glm::clamp(epitch - dy * 0.15f, -89.f, 89.f);
                float y = glm::radians(eyaw), p = glm::radians(epitch);
                glm::vec3 fwd{-std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p)}, right{std::cos(y), 0, -std::sin(y)};
                float sp = (key(GLFW_KEY_LEFT_SHIFT) ? 20.f : 7.f) * dt;
                if (key(GLFW_KEY_W)) ecam += fwd * sp; if (key(GLFW_KEY_S)) ecam -= fwd * sp;
                if (key(GLFW_KEY_D)) ecam += right * sp; if (key(GLFW_KEY_A)) ecam -= right * sp;
                if (key(GLFW_KEY_E)) ecam.y += sp; if (key(GLFW_KEY_Q)) ecam.y -= sp;
            }
        } else {
            wantCapture = playing && menu.empty();                       // курсор скрыт только во время игры
            if (wantCapture && ignoreLook == 0) { yaw -= dx * 0.1f; pitch = glm::clamp(pitch - dy * 0.1f, -89.f, 89.f); }
        }
        if (wantCapture != captured) { captured = wantCapture; glfwSetInputMode(win, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL); ignoreLook = 2; }
        else if (ignoreLook > 0) ignoreLook--;

        // ----- Ввод игрока (когда открыто меню — персонаж стоит) -----
        const bool localInput = playing && menu.empty() && !editing && sim && !sim->isSceneLoading();
        Input in; in.yaw = yaw; in.pitch = pitch;
        if (localInput) {
            in.fx = (key(GLFW_KEY_W) ? 1.f : 0.f) - (key(GLFW_KEY_S) ? 1.f : 0.f);
            in.fz = (key(GLFW_KEY_D) ? 1.f : 0.f) - (key(GLFW_KEY_A) ? 1.f : 0.f);
            in.jump = key(GLFW_KEY_SPACE); in.fire = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        }

        // ----- Симуляция / сеть -----
        if (netMode == 2 && ncl.host) {
            ENetEvent ev; bool lost = false;
            while (enet_host_service(ncl.host, &ev, 0) > 0) {
                if (ev.type == ENET_EVENT_TYPE_CONNECT) connectedOnce = true;
                else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    Buf b; b.d.assign(ev.packet->data, ev.packet->data + ev.packet->dataLength);
                    int t = b.get<uint8_t>();
                    if (t == 2) readSnapshot(sim->scene, b);
                    else if (t == 3) { int32_t id = b.get<int32_t>(); if (b.finished() && id >= -1) myEnt = id; }
                    else if (t == 4) readMaterials(sim->scene, b);
                    enet_packet_destroy(ev.packet);
                } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) { lost = true; break; }
            }
            if (!connectedOnce && !ncl.up() && glfwGetTime() - ncl.t0 > 6.0) lost = true;
            if (ncl.up()) { connectedOnce = true; enet_peer_send(ncl.peer, 0, pktInput(in)); }
            if (lost) {
                setStatus(connectedOnce ? "Disconnected from server" : "Connection failed");
                doAction("main_menu", "");
            }
        } else if (playing) {
            sim->inputs[0] = in;
            if (netMode == 1) nhost.service(*sim);
            if ((netMode == 1 || menu.empty()) && !sim->isSceneLoading()) { // pause simulation while a scene is being prepared
                acc += dt;
                while (acc >= STEP) {
                    sim->update(STEP); acc -= STEP;
                    if (sim->sceneChanged) { sim->sceneChanged = false; myEnt = sim->rejoined[0]; if (netMode == 1) nhost.sceneChanged(*sim); }
                    if (netMode == 1) nhost.broadcast(*sim);
                }
            }
        }

        // ----- Камера и рендер мира -----
        int W, H; glfwGetFramebufferSize(win, &W, &H); glViewport(0, 0, W, H);
        glm::mat4 proj3 = glm::perspective(glm::radians(70.f), W / (float)std::max(H, 1), 0.1f, 500.f);
        Scene& view = editing ? edit : sim->scene;
        float cy = glm::radians(editing ? eyaw : yaw), cp = glm::radians(editing ? epitch : pitch);
        glm::vec3 fwd{-std::sin(cy) * std::cos(cp), std::sin(cp), -std::cos(cy) * std::cos(cp)}, eye = ecam;
        glm::vec3 cameraUp(0.f, 1.f, 0.f);
        if (!editing) {
            if (Entity* player = view.get(myEnt)) {
                int pivotId = player->cameraPivotId;
                int cameraId = player->cameraId;
                // Network snapshots carry hierarchy links but not runtime-only cached IDs.
                if (pivotId < 0 || cameraId < 0) {
                    for (const auto& [entityId, entity] : view.ents) {
                        if (entity.parent == myEnt && entity.name == "CameraPivot") pivotId = entityId;
                    }
                    if (pivotId >= 0) {
                        for (const auto& [entityId, entity] : view.ents) {
                            if (entity.parent == pivotId && entity.name == "Camera") cameraId = entityId;
                        }
                    }
                }
                if (Entity* pivot = view.get(pivotId))
                    pivot->rot = glm::vec3(pitch, 0.f, 0.f);
                if (Entity* camera = view.get(cameraId)) {
                    const glm::mat4 cameraWorld = view.world(*camera);
                    eye = glm::vec3(cameraWorld[3]);
                    fwd = -glm::normalize(glm::vec3(cameraWorld[2]));
                    cameraUp = glm::normalize(glm::vec3(cameraWorld[1]));
                } else {
                    eye = glm::vec3(view.world(*player)[3]) + glm::vec3(0, 0.7f, 0);
                }
            } else eye = {0, 5, 12};
        }
        // Keep the spatial-audio listener aligned with the active game/editor camera.
        audio.setListener(eye.x, eye.y, eye.z,
                          fwd.x, fwd.y, fwd.z,
                          cameraUp.x, cameraUp.y, cameraUp.z);
        if (playing && sim) sim->setAudioListenerPosition(eye);
        const glm::mat4 view3 = glm::lookAt(eye, eye + fwd, cameraUp);
        if (editing) {
            const bool leftDown = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
            const bool leftPressed = leftDown && !leftMousePrev;
            leftMousePrev = leftDown;
            if (!leftDown && gizmoDragging) { captureHistory(); gizmoDragging = false; gizmoDragAxis = -1; gizmoSnapshot.clear(); }
            if (gizmoDragging && leftDown && gizmoDragAxis >= 0) {
                const glm::vec2 mouseNow((float)mx, (float)my);
                const glm::vec2 mouseDelta = mouseNow - gizmoMouseStart;
                const float along = glm::dot(mouseDelta, gizmoAxisScreen);
                const glm::vec3 axis = gizmoAxis;
                if (gizmoMode == GizmoMode::Move) {
                    const glm::vec3 worldDelta = axis * (along * gizmoWorldPerPixel);
                    for (const auto& snap : gizmoSnapshot) {
                        Entity* entity = edit.get(snap.id); if (!entity) continue;
                        const glm::vec3 localDelta = glm::vec3(glm::inverse(snap.parentWorld) * glm::vec4(worldDelta, 0.f));
                        entity->pos = snap.localPos + localDelta;
                    }
                } else if (gizmoMode == GizmoMode::Rotate) {
                    const glm::vec2 from = gizmoMouseStart - gizmoCenterScreen;
                    const glm::vec2 to = mouseNow - gizmoCenterScreen;
                    float angle = std::atan2(to.y, to.x) - std::atan2(from.y, from.x);
                    while (angle > glm::pi<float>()) angle -= glm::two_pi<float>();
                    while (angle < -glm::pi<float>()) angle += glm::two_pi<float>();
                    const float degrees = glm::degrees(angle);
                    const glm::mat4 rotation = glm::rotate(glm::mat4(1.f), angle, axis);
                    for (const auto& snap : gizmoSnapshot) {
                        Entity* entity = edit.get(snap.id); if (!entity) continue;
                        const glm::vec3 worldPos = gizmoPivot + glm::vec3(rotation * glm::vec4(snap.worldPos - gizmoPivot, 0.f));
                        entity->pos = glm::vec3(glm::inverse(snap.parentWorld) * glm::vec4(worldPos, 1.f));
                        entity->rot[gizmoDragAxis] = snap.localRot[gizmoDragAxis] + degrees;
                    }
                } else if (gizmoMode == GizmoMode::Scale) {
                    const float factor = glm::clamp(std::exp(along * 0.012f), 0.01f, 100.f);
                    for (const auto& snap : gizmoSnapshot) {
                        Entity* entity = edit.get(snap.id); if (!entity) continue;
                        const float component = glm::dot(snap.worldPos - gizmoPivot, axis);
                        const glm::vec3 worldPos = snap.worldPos + axis * (component * (factor - 1.f));
                        entity->pos = glm::vec3(glm::inverse(snap.parentWorld) * glm::vec4(worldPos, 1.f));
                        entity->scale[gizmoDragAxis] = std::max(0.001f, snap.localScale[gizmoDragAxis] * factor);
                    }
                }
            }
            if (leftPressed && !io.WantCaptureMouse && !camDrag && W > 0 && H > 0) {
                // Проверяем попадание по осям Move до обычного ray-picking.
                std::vector<int> roots;
                for (int id : selectedEntities) {
                    const Entity* e = edit.get(id); if (!e) continue;
                    bool hasSelectedAncestor = false;
                    int parent = e->parent;
                    while (parent >= 0) {
                        if (selectedEntities.count(parent)) { hasSelectedAncestor = true; break; }
                        const Entity* p = edit.get(parent); if (!p) break; parent = p->parent;
                    }
                    if (!hasSelectedAncestor) roots.push_back(id);
                }
                if (!polygonPaintMode && !roots.empty()) {
                    gizmoPivot = glm::vec3(0.f);
                    for (int id : roots) gizmoPivot += glm::vec3(edit.worldNoAlloc(*edit.get(id))[3]);
                    gizmoPivot /= (float)roots.size();
                    auto projectPoint = [&](const glm::vec3& p, glm::vec2& out) {
                        glm::vec4 clip = proj3 * view3 * glm::vec4(p, 1.f);
                        if (clip.w <= 1e-5f) return false;
                        glm::vec3 ndc = glm::vec3(clip) / clip.w;
                        if (ndc.z < -1.f || ndc.z > 1.f) return false;
                        out = glm::vec2((ndc.x * 0.5f + 0.5f) * io.DisplaySize.x,
                                        (1.f - (ndc.y * 0.5f + 0.5f)) * io.DisplaySize.y);
                        return true;
                    };
                    glm::vec2 center;
                    if (projectPoint(gizmoPivot, center)) {
                        const float depth = glm::length(gizmoPivot - eye);
                        gizmoWorldPerPixel = (2.f * depth * std::tan(glm::radians(35.f))) /
                                             std::max(io.DisplaySize.y, 1.f);
                        const glm::vec3 axes[3] = {{1,0,0},{0,1,0},{0,0,1}};
                        const glm::vec2 mouse((float)mx,(float)my);
                        float best = 12.f; int bestAxis = -1; glm::vec2 bestDir(0.f);
                        if (gizmoMode == GizmoMode::Rotate) {
                            const float radius = glm::length(mouse - center);
                            for (int a = 0; a < 3; ++a) {
                                const float ringRadius = 38.f + 13.f * a;
                                const float dist = std::abs(radius - ringRadius);
                                if (dist < best) { best = dist; bestAxis = a; }
                            }
                        } else {
                            for (int a = 0; a < 3; ++a) {
                                glm::vec2 end;
                                if (!projectPoint(gizmoPivot + axes[a] * gizmoWorldPerPixel * 86.f, end)) continue;
                                glm::vec2 d = end - center; float len2 = glm::dot(d,d);
                                if (len2 < 1.f) continue;
                                float t = glm::clamp(glm::dot(mouse-center,d)/len2,0.f,1.f);
                                float dist = glm::length(mouse-(center+d*t));
                                if (dist < best) { best = dist; bestAxis = a; bestDir = glm::normalize(d); }
                            }
                        }
                        if (bestAxis >= 0) {
                            gizmoDragging = true; gizmoDragAxis = bestAxis;
                            gizmoAxis = axes[bestAxis]; gizmoAxisScreen = bestDir;
                            gizmoMouseStart = glm::vec2((float)mx,(float)my);
                            gizmoCenterScreen = center;
                            gizmoSnapshot.clear();
                            for (int id : roots) {
                                Entity* e = edit.get(id); if (!e) continue;
                                glm::mat4 parentWorld(1.f);
                                if (e->parent >= 0) {
                                    const Entity* parent = edit.get(e->parent);
                                    if (parent) parentWorld = edit.worldNoAlloc(*parent);
                                }
                                gizmoSnapshot.push_back({id, e->pos, e->rot, e->scale,
                                    glm::vec3(edit.worldNoAlloc(*e)[3]), parentWorld});
                            }
                        }
                    }
                }
                if (gizmoDragging) {
                    leftMousePrev = leftDown;
                } else {
                    const float sx = (float)W / std::max(io.DisplaySize.x, 1.f);
                const float sy = (float)H / std::max(io.DisplaySize.y, 1.f);
                const float nx = (float)(mx * sx) / (float)W * 2.f - 1.f;
                const float ny = 1.f - (float)(my * sy) / (float)H * 2.f;
                const glm::mat4 invVP = glm::inverse(proj3 * view3);
                glm::vec4 nearP = invVP * glm::vec4(nx, ny, -1.f, 1.f);
                glm::vec4 farP  = invVP * glm::vec4(nx, ny,  1.f, 1.f);
                nearP /= nearP.w; farP /= farP.w;
                glm::vec3 rayOrigin(nearP), rayDir = glm::normalize(glm::vec3(farP - nearP));
                const ScenePick hit = pickSceneSurface(edit, rayOrigin, rayDir);
                const bool ctrl = key(GLFW_KEY_LEFT_CONTROL) || key(GLFW_KEY_RIGHT_CONTROL);
                if (polygonPaintMode) {
                    if (hit.entity >= 0 && hit.surface >= 0) {
                        selectedSurfaceEntity = hit.entity;
                        if (ctrl) {
                            auto& entitySelection = selectedSurfaces[hit.entity];
                            auto it = entitySelection.find(hit.surface);
                            if (it == entitySelection.end()) entitySelection.insert(hit.surface); else entitySelection.erase(it);
                            if (entitySelection.empty()) selectedSurfaces.erase(hit.entity);
                            auto active = selectedSurfaces.find(hit.entity);
                            selectedSurfaceId = active != selectedSurfaces.end() && !active->second.empty() ? (active->second.count(hit.surface) ? hit.surface : *active->second.begin()) : -1;
                        } else {
                            selectedSurfaces.clear(); selectedSurfaces[hit.entity].insert(hit.surface); selectedSurfaceId = hit.surface;
                        }
                        if (selectedSurfaceId < 0 && !selectedSurfaces.empty()) {
                            auto active = selectedSurfaces.find(hit.entity);
                            if (active != selectedSurfaces.end() && !active->second.empty()) selectedSurfaceId = *active->second.begin();
                            else { selectedSurfaceEntity = selectedSurfaces.begin()->first; selectedSurfaceId = *selectedSurfaces.begin()->second.begin(); }
                        }
                        selectedEntities.clear();
                        selectedEntities.insert(hit.entity);
                        sel = hit.entity;
                    } else if (!ctrl) {
                        selectedSurfaceEntity = selectedSurfaceId = -1;
                        selectedSurfaces.clear();
                        selectedEntities.clear();
                        sel = -1;
                    }
                } else if (hit.entity >= 0) {
                    selectedSurfaceEntity = selectedSurfaceId = -1;
                    selectedSurfaces.clear();
                    if (ctrl) {
                        auto it = selectedEntities.find(hit.entity);
                        if (it == selectedEntities.end()) selectedEntities.insert(hit.entity);
                        else selectedEntities.erase(it);
                        if (selectedEntities.count(hit.entity)) sel = hit.entity;
                        else if (sel == hit.entity) sel = selectedEntities.empty() ? -1 : *selectedEntities.begin();
                    } else {
                        selectedEntities.clear();
                        selectedEntities.insert(hit.entity);
                        sel = hit.entity;
                    }
                } else if (!ctrl) {
                    selectedSurfaceEntity = selectedSurfaceId = -1;
                    selectedEntities.clear();
                    sel = -1;
                }
                }
            }
            for (auto it = selectedEntities.begin(); it != selectedEntities.end();) {
                if (!edit.get(*it)) it = selectedEntities.erase(it); else ++it;
            }
            if (sel >= 0 && !selectedEntities.count(sel)) selectedEntities.insert(sel);
            if (selectedSurfaceEntity >= 0 && !edit.get(selectedSurfaceEntity)) {
                selectedSurfaceEntity = selectedSurfaceId = -1;
                selectedSurfaces.clear();
            }
        }
        if ((editing || playing) && !(playing && sim && sim->isSceneLoading()) && editorLoadPhase == EditorSceneLoadPhase::Idle) R.draw(view, view3, proj3, eye, editing ? sel : -1, editing ? -1 : myEnt, editing, editing ? &selectedEntities : nullptr, editing && polygonPaintMode, editing ? selectedSurfaceEntity : -1, editing ? selectedSurfaceId : -1, editing ? &selectedSurfaces : nullptr);
        else { glClearColor(0.05f, 0.06f, 0.09f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); }

        // ----- New UI Runtime overlay (temporary renderer smoke test) -----
        if (uiRenderer.ready()) {
            int framebufferWidth = 0, framebufferHeight = 0;
            glfwGetFramebufferSize(win, &framebufferWidth, &framebufferHeight);
            if (framebufferWidth > 0 && framebufferHeight > 0) {
                const ui::UIRect viewport{{0.f, 0.f},
                    {(float)framebufferWidth, (float)framebufferHeight}};
                for (const auto& layer : uiRuntime.layers()) {
                    if (!layer || !layer->visible() ||
                        layer->displaySpace() != ui::UIDisplaySpace::ScreenOverlay)
                        continue;
                    for (const auto& entry : layer->documents()) {
                        if (!entry.document) continue;
                        ui::UILayoutEngine::calculate(*entry.document->root(), viewport);
                        ui::UIPaintBuilder::build(*entry.document, uiPaintCommands, layer->opacity());
                        uiRenderer.draw(uiPaintCommands, framebufferWidth, framebufferHeight, R.resources, uiFonts);
                    }
                }
            }
        }

        // ----- Меню игры (главное, пауза и любые свои экраны) -----
        {
            UIScreen* scr = nullptr; bool interactive = true;
            if (editing) { if (uiPreview && screens.count(curUI)) { scr = &screens[curUI]; interactive = false; } }
            else if (!menu.empty()) { auto it = screens.find(menu); if (it != screens.end()) scr = &it->second; else menu.clear(); }
            if (scr) { std::string a, t; if (drawScreen(*scr, R, uiVars, interactive, a, t)) doAction(a, t); }
        }
        // ----- HUD: прицел, статус сети -----
        {
            ImDrawList* fg = ImGui::GetForegroundDrawList(); ImVec2 ds = io.DisplaySize;
            if (!editing && playing && menu.empty()) fg->AddCircleFilled(ImVec2(ds.x * 0.5f, ds.y * 0.5f), 2.5f, IM_COL32(255, 255, 255, 210));
            std::string line = status.empty() || glfwGetTime() > statusUntil ? "" : status;
            if (!editing && netMode == 2 && !connectedOnce) line = "Connecting to server...";
            else if (!editing && line.empty() && netMode == 1) line = "Hosting on port " + std::to_string(PORT);
            if (!line.empty()) { ImVec2 sz = ImGui::CalcTextSize(line.c_str()); ImVec2 p((ds.x - sz.x) * 0.5f, editing ? 30.f : 14.f); fg->AddText(ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, 220), line.c_str()); fg->AddText(p, IM_COL32(255, 235, 150, 255), line.c_str()); }
            if (editorLoadPhase != EditorSceneLoadPhase::Idle) {
                const ImVec2 center(ds.x * 0.5f, ds.y * 0.5f);
                const float barW = std::min(420.f, ds.x * 0.72f), barH = 12.f;
                const ImVec2 barMin(center.x - barW * 0.5f, center.y + 24.f);
                const ImVec2 barMax(barMin.x + barW, barMin.y + barH);
                fg->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(5, 8, 13, 225));
                const char* title = "LOADING SCENE";
                const ImVec2 titleSize = ImGui::CalcTextSize(title);
                fg->AddText(ImVec2(center.x - titleSize.x * 0.5f, center.y - 36.f), IM_COL32(235, 240, 245, 255), title);
                const char* stage = editorLoadPhase == EditorSceneLoadPhase::Saving ? "Saving current scene..." :
                    editorLoadPhase == EditorSceneLoadPhase::Reading ? "Reading scene..." :
                    editorLoadPhase == EditorSceneLoadPhase::Geometry ? "Preparing geometry..." :
                    editorLoadPhase == EditorSceneLoadPhase::Resources ? "Loading materials and GPU resources..." :
                    editorLoadPhase == EditorSceneLoadPhase::Activating ? "Activating scene..." : "Ready";
                const ImVec2 stageSize = ImGui::CalcTextSize(stage);
                fg->AddText(ImVec2(center.x - stageSize.x * 0.5f, center.y - 8.f), IM_COL32(170, 185, 200, 255), stage);
                fg->AddRectFilled(barMin, barMax, IM_COL32(35, 43, 52, 255), 3.f);
                fg->AddRectFilled(barMin, ImVec2(barMin.x + barW * editorLoadProgress, barMax.y), IM_COL32(225, 155, 48, 255), 3.f);
                char percent[16]; std::snprintf(percent, sizeof(percent), "%d%%", (int)std::round(editorLoadProgress * 100.f));
                const ImVec2 percentSize = ImGui::CalcTextSize(percent);
                fg->AddText(ImVec2(center.x - percentSize.x * 0.5f, barMax.y + 12.f), IM_COL32(205, 215, 225, 255), percent);
            }
            if (!editing && playing && sim && sim->isSceneLoading()) {
                const ImVec2 center(ds.x * 0.5f, ds.y * 0.5f);
                const float barW = std::min(420.f, ds.x * 0.72f), barH = 12.f;
                const ImVec2 barMin(center.x - barW * 0.5f, center.y + 24.f);
                const ImVec2 barMax(barMin.x + barW, barMin.y + barH);
                fg->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(5, 8, 13, 238));
                const char* title = "LOADING LEVEL";
                const ImVec2 titleSize = ImGui::CalcTextSize(title);
                fg->AddText(ImVec2(center.x - titleSize.x * 0.5f, center.y - 58.f), IM_COL32(235, 240, 245, 255), title);
                const std::string levelName = fs::path(sim->loadingScenePath).filename().string();
                const ImVec2 levelSize = ImGui::CalcTextSize(levelName.c_str());
                fg->AddText(ImVec2(center.x - levelSize.x * 0.5f, center.y - 34.f), IM_COL32(225, 155, 48, 255), levelName.c_str());
                const std::string stage = sim->getSceneLoadStage();
                const ImVec2 stageSize = ImGui::CalcTextSize(stage.c_str());
                fg->AddText(ImVec2(center.x - stageSize.x * 0.5f, center.y - 12.f), IM_COL32(170, 185, 200, 255), stage.c_str());
                fg->AddRectFilled(barMin, barMax, IM_COL32(35, 43, 52, 255), 3.f);
                ImVec2 fillMax(barMin.x + barW * std::clamp(sim->getSceneLoadProgress(), 0.f, 1.f), barMax.y);
                fg->AddRectFilled(barMin, fillMax, IM_COL32(225, 155, 48, 255), 3.f);
                char percent[16]; std::snprintf(percent, sizeof(percent), "%d%%", (int)std::round(sim->getSceneLoadProgress() * 100.f));
                const ImVec2 percentSize = ImGui::CalcTextSize(percent);
                fg->AddText(ImVec2(center.x - percentSize.x * 0.5f, barMax.y + 12.f), IM_COL32(205, 215, 225, 255), percent);
            }
        }

        // ----- UI редактора -----
        std::string toOpen, toNew; bool doBuild = false;
        if (editorMode && editorLoadPhase == EditorSceneLoadPhase::Idle) {
            if (!g_drops.empty()) {   // перетащенные в окно картинки -> textures/
                for (auto& d : g_drops) { std::string r = importImage(d); if (!r.empty()) { R.reload(r); texMsg = "Imported " + r; } else texMsg = "Unsupported image (png/jpg/bmp/tga/hdr): " + d; }
                g_drops.clear(); texFiles = listTextures(); hdriFiles = listHDRI();
            }
            if (editing && ImGui::BeginMainMenuBar()) {
                if (ImGui::MenuItem("Save")) { saveAll(); refresh(); }
                if (ImGui::MenuItem("Play")) { saveAll(); startSingle(curPath); }
                if (ImGui::MenuItem("Test game (menus)")) {
                    saveAll();
                    if (screens.count(proj.mainMenu)) { preview = true; menu = proj.mainMenu; } else startSingle(proj.start);
                }
                if (ImGui::MenuItem("BUILD GAME (exe)")) doBuild = true;
                if (ImGui::BeginMenu("Window")) {
                    ImGui::MenuItem("Hierarchy", nullptr, &hierarchyOpen);
                    ImGui::MenuItem("Inspector", nullptr, &inspectorOpen);
                    ImGui::MenuItem("Surface Properties", nullptr, &surfacePropertiesOpen);
                    ImGui::MenuItem("Skybox", nullptr, &skyboxOpen);
                    ImGui::Separator();
                    ImGui::MenuItem("Scenes", nullptr, &scenesOpen);
                    ImGui::MenuItem("Textures", nullptr, &texturesOpen);
                    ImGui::MenuItem("Level graph", nullptr, &levelGraphOpen);
                    ImGui::MenuItem("Project / Build", nullptr, &projectBuildOpen);
                    ImGui::MenuItem("UI editor (menus)", nullptr, &uiEditorOpen);
                    ImGui::Separator();
                    ImGui::MenuItem("Create Objects", nullptr, &createObjectsOpen);
                    ImGui::MenuItem("Boolean Operations", nullptr, &booleanWindowOpen);
                    ImGui::MenuItem("Player Settings", nullptr, &playerSettingsOpen);
                    ImGui::MenuItem("Audio Mixer", nullptr, &audioMixerOpen);
                    ImGui::MenuItem("Console", nullptr, &consoleOpen);
                    ImGui::EndMenu();
                }
                ImGui::Text("   Scene: %s | RMB + WASDQE: camera | Esc in game: pause menu", curPath.c_str()); ImGui::EndMainMenuBar();
            }
            if (editing) {
                if (audioMixerOpen) {
                    ImGui::SetNextWindowPos(ImVec2(420, 120), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(390, 360), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Audio Mixer", &audioMixerOpen);
                    ImGui::TextDisabled("Live mixer levels (saved in project.cfg).");
                    ImGui::SeparatorText("Output");
                    auto audioVolumeSlider = [&](const char* label, float& stored, AudioBus bus, bool master) {
                        float percent = stored * 100.f;
                        ImGui::PushID(label);
                        ImGui::TextUnformatted(label);
                        ImGui::SetNextItemWidth(320.f);
                        if (ImGui::SliderFloat("##volume", &percent, 0.f, 100.f, "%.0f%%")) {
                            stored = std::clamp(percent * 0.01f, 0.f, 1.f);
                            if (master) audio.setMasterVolume(stored);
                            else audio.setBusVolume(bus, stored);
                        }
                        if (ImGui::IsItemDeactivatedAfterEdit()) proj.save();
                        ImGui::PopID();
                    };
                    audioVolumeSlider("Master", proj.audioMasterVolume, AudioBus::Effects, true);
                    ImGui::SeparatorText("Channels");
                    audioVolumeSlider("Environment", proj.audioEnvironmentVolume, AudioBus::Environment, false);
                    audioVolumeSlider("Effects", proj.audioEffectsVolume, AudioBus::Effects, false);
                    audioVolumeSlider("Music", proj.audioMusicVolume, AudioBus::Music, false);
                    ImGui::Separator();
                    if (ImGui::Button("Reset all to 100%")) {
                        proj.audioMasterVolume = proj.audioEnvironmentVolume = 1.f;
                        proj.audioEffectsVolume = proj.audioMusicVolume = 1.f;
                        audio.setMasterVolume(1.f);
                        audio.setBusVolume(AudioBus::Environment, 1.f);
                        audio.setBusVolume(AudioBus::Effects, 1.f);
                        audio.setBusVolume(AudioBus::Music, 1.f);
                        proj.save();
                    }
                    ImGui::End();
                }
                glm::vec3 spot = eye + fwd * 6.f;   // новые объекты появляются перед камерой

                if (skyboxOpen) {
                    ImGui::SetNextWindowPos(ImVec2(340, 22), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(360, 220), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Skybox", &skyboxOpen);
                    ImGui::Checkbox("Enable skybox", &edit.skyboxEnabled);
                    if (ImGui::BeginCombo("HDRI panorama",
                        edit.skyboxHdri.empty() ? "(none)" : edit.skyboxHdri.c_str())) {
                        if (ImGui::Selectable("(none)", edit.skyboxHdri.empty())) {
                            edit.skyboxHdri.clear();
                            editorSkyboxBuildPath.clear();
                        }
                        for (const auto& hdri : hdriFiles) {
                            if (ImGui::Selectable(hdri.c_str(), edit.skyboxHdri == hdri)) {
                                if (edit.skyboxHdri != hdri) {
                                    edit.skyboxHdri = hdri;
                                    editorSkyboxBuildPath = hdri;
                                    R.requestSkyboxPreparation(hdri);
                                }
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (!edit.skyboxHdri.empty()) {
                        if (R.skyboxPreparationFailed(edit.skyboxHdri)) {
                            ImGui::TextColored(ImVec4(1.f, 0.35f, 0.3f, 1.f),
                                "Skybox cubemap generation failed.");
                        } else if (editorSkyboxBuildPath == edit.skyboxHdri ||
                                   R.skyboxPreparationProgress(edit.skyboxHdri) < 1.f) {
                            const float progress = R.skyboxPreparationProgress(edit.skyboxHdri);
                            ImGui::Text("Building skybox cubemap: %.0f%%", progress * 100.f);
                            ImGui::ProgressBar(progress, ImVec2(-1.f, 0.f));
                        } else {
                            ImGui::TextDisabled("Skybox cubemap is ready.");
                        }
                    }
                    ImGui::TextDisabled("Use an equirectangular HDR panorama (2:1 recommended).");
                    ImGui::TextDisabled("Skybox and material reflection HDRIs are separate resources.");
                    ImGui::End();
                }

                if (hierarchyOpen) {
                ImGui::SetNextWindowPos(ImVec2(0, 22), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(330, 330), ImGuiCond_FirstUseEver);
                ImGui::Begin("Hierarchy", &hierarchyOpen);
                if (ImGui::Button("Undo  (Ctrl+Z)")) undoScene();
                ImGui::SameLine(); if (ImGui::Button("Redo  (Ctrl+Y)")) redoScene();
                ImGui::Separator();
                if (ImGui::Button(polygonPaintMode ? "Exit Surface Paint Mode" : "Polygon Material Paint")) {
                    polygonPaintMode = !polygonPaintMode;
                    selectedSurfaceEntity = selectedSurfaceId = -1;
                    selectedSurfaces.clear();
                    gizmoDragging = false; gizmoDragAxis = -1; gizmoSnapshot.clear();
                }
                if (polygonPaintMode) {
                    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.25f, 1.f), "Click: select | Ctrl + click: add/remove surfaces");
                    size_t selectedSurfaceCount = 0; for (const auto& entry : selectedSurfaces) selectedSurfaceCount += entry.second.size();
                    ImGui::Text("Selected surfaces: %d across %d object(s)", (int)selectedSurfaceCount, (int)selectedSurfaces.size());
                    if (ImGui::SmallButton("Clear polygon selection")) {
                        selectedSurfaces.clear(); selectedSurfaceEntity = selectedSurfaceId = -1;
                    }
                }
                if (ImGui::Button("Delete selected")) deleteSelectedEntities();
                ImGui::SameLine(); if (ImGui::Button("Duplicate")) duplicateSelectedEntities();
                if (ImGui::Button("Copy  (Ctrl+C)")) copySelectedEntities();
                ImGui::SameLine(); if (ImGui::Button("Paste  (Ctrl+V)")) pasteEntities();
                ImGui::Separator();
                ImGui::Text("Selection: %d object(s)", (int)selectedEntities.size());
                if (ImGui::Button("W  Move")) gizmoMode = GizmoMode::Move;
                ImGui::SameLine(); if (ImGui::Button("E  Rotate")) gizmoMode = GizmoMode::Rotate;
                ImGui::SameLine(); if (ImGui::Button("R  Scale")) gizmoMode = GizmoMode::Scale;
                const char* modeName = gizmoMode == GizmoMode::Move ? "Move" :
                    (gizmoMode == GizmoMode::Rotate ? "Rotate" : "Scale");
                ImGui::TextDisabled("Tool: %s | Drag colored handles", modeName);
                if (ImGui::Button("Clear selection")) { selectedEntities.clear(); sel = -1; }
                ImGui::SameLine(); ImGui::TextDisabled("Ctrl + LMB: add/remove");
                std::vector<int> ids; for (auto& [k, e] : edit.ents) ids.push_back(k); std::sort(ids.begin(), ids.end());
                for (int id : ids) {
                    auto& e = edit.ents[id];
                    std::string l = std::to_string(id) + ": [" + (e.type == "mesh" && e.room ? "room" : e.type) + "] " + e.name + (e.parent >= 0 ? "  (parent " + std::to_string(e.parent) + ")" : "");
                    if (ImGui::Selectable(l.c_str(), selectedEntities.count(id) != 0)) { sel = id; selectedEntities.clear(); selectedEntities.insert(id); if (!polygonPaintMode) { selectedSurfaceEntity = selectedSurfaceId = -1; selectedSurfaces.clear(); } }
                }
                ImGui::End();
                }

                // Физический тип и PBR-карты назначаются независимо от albedo-слоёв.
                if (surfacePropertiesOpen && polygonPaintMode && selectedSurfaceEntity >= 0 && selectedSurfaceId >= 0) {
                    Entity* surfaceEntity = edit.get(selectedSurfaceEntity);
                    if (surfaceEntity) {
                        const size_t sid = static_cast<size_t>(selectedSurfaceId);
                        if (surfaceEntity->surfaceProperties.size() <= sid)
                            surfaceEntity->surfaceProperties.resize(sid + 1);
                        SurfaceProperties& properties = surfaceEntity->surfaceProperties[sid];
                        ImGui::SetNextWindowPos(ImVec2(340, 22), ImGuiCond_FirstUseEver);
                        ImGui::SetNextWindowSize(ImVec2(360, 500), ImGuiCond_FirstUseEver);
                        ImGui::Begin("Surface Properties", &surfacePropertiesOpen);
                        ImGui::Text("%s / surface %d", surfaceEntity->name.c_str(), selectedSurfaceId);
                        if (strCombo("Surface type", properties.type,
                            {"concrete", "stone", "wood", "metal", "ice", "dirt", "sand", "grass"})) {
                            if (properties.type == "ice") properties.friction = 0.12f;
                            else if (properties.type == "metal") properties.friction = 0.85f;
                            else if (properties.type == "dirt" || properties.type == "sand") properties.friction = 0.75f;
                            else if (properties.type == "grass") properties.friction = 0.8f;
                            else properties.friction = 1.f;
                        }
                        ImGui::SliderFloat("Friction", &properties.friction, 0.f, 2.f, "%.2f");
                        ImGui::Separator(); ImGui::TextUnformatted("Surface maps");
                        texCombo("Normal map", properties.normalMap, texFiles);
                        ImGui::SliderFloat("Roughness", &properties.roughness, 0.04f, 1.f, "%.2f");
                        ImGui::SliderFloat("Reflection strength", &properties.reflectionStrength, 0.f, 1.f, "%.2f");
                        std::string reflectionModeLabel = properties.reflectionMode == 1 ? "Cubemap (HDRI)" :
                            (properties.reflectionMode == 2 ? "Planar (camera)" : "Off");
                        if (strCombo("Reflection mode", reflectionModeLabel,
                            {"Off", "Cubemap (HDRI)", "Planar (camera)"}))
                            properties.reflectionMode = reflectionModeLabel == "Cubemap (HDRI)" ? 1 :
                                (reflectionModeLabel == "Planar (camera)" ? 2 : 0);
                        if (properties.reflectionMode == 1) {
                            if (ImGui::BeginCombo("HDRI panorama", properties.reflectionHdri.empty() ? "(none)" : properties.reflectionHdri.c_str())) {
                                if (ImGui::Selectable("(none)", properties.reflectionHdri.empty())) {
                                    properties.reflectionHdri.clear();
                                    editorHdriBuildPath.clear();
                                }
                                for (const auto& hdri : hdriFiles) {
                                    if (ImGui::Selectable(hdri.c_str(), properties.reflectionHdri == hdri)) {
                                        if (properties.reflectionHdri != hdri) {
                                            properties.reflectionHdri = hdri;
                                            editorHdriBuildPath = hdri;
                                            R.requestEnvironmentPreparation(hdri);
                                        }
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            if (!properties.reflectionHdri.empty() &&
                                editorHdriBuildPath == properties.reflectionHdri) {
                                const float hdriProgress =
                                    R.environmentPreparationProgress(editorHdriBuildPath);
                                ImGui::Text("Building HDRI cubemap: %.0f%%", hdriProgress * 100.f);
                                ImGui::ProgressBar(hdriProgress, ImVec2(-1.f, 0.f));
                            } else if (!properties.reflectionHdri.empty() &&
                                       R.environmentPreparationFailed(properties.reflectionHdri)) {
                                ImGui::TextColored(ImVec4(1.f, 0.35f, 0.3f, 1.f),
                                    "HDRI cubemap generation failed.");
                            } else if (!properties.reflectionHdri.empty()) {
                                ImGui::TextDisabled("HDRI cubemap is ready or will be prepared on demand.");
                            }
                            ImGui::TextDisabled("Use an equirectangular .hdr panorama (2:1 recommended).");
                        } else if (properties.reflectionMode == 2) {
                            ImGui::Checkbox("Automatic resolution", &properties.reflectionAutoResolution);
                            if (!properties.reflectionAutoResolution) {
                                const char* quality[] = {"128 x 128", "256 x 256", "512 x 512", "1024 x 1024"};
                                int qualityIndex = properties.reflectionResolution <= 128 ? 0 :
                                    properties.reflectionResolution <= 256 ? 1 :
                                    properties.reflectionResolution <= 512 ? 2 : 3;
                                if (ImGui::Combo("Reflection resolution", &qualityIndex, quality, 4))
                                    properties.reflectionResolution = 128 << qualityIndex;
                            } else {
                                ImGui::TextDisabled("Auto: 128 / 256 / 512 / 1024 by screen coverage.");
                                ImGui::TextDisabled("Resolution changes after 8 stable frames (hysteresis).");
                            }
                            ImGui::SliderFloat("Reflection blur", &properties.reflectionBlur, 0.f, 1.f, "%.2f");
                            ImGui::DragFloat("Clip bias", &properties.reflectionClipBias, 0.001f, 0.f, 0.25f, "%.3f");
                            ImGui::TextDisabled("A reflected camera renders the scene across this surface plane.");
                            ImGui::TextDisabled("Coplanar surfaces share one reflection capture.");
                        }
                        texCombo("Displacement map", properties.displacementMap, texFiles);
                        ImGui::DragFloat("Displacement strength", &properties.displacementScale, 0.005f, 0.f, 2.f, "%.3f");
                        texCombo("Specular map", properties.specularMap, texFiles);
                        texCombo("Ambient map", properties.ambientMap, texFiles);
                        ImGui::TextDisabled("Choose maps from the project textures/ folder; import files in the Textures window.");
                        ImGui::TextDisabled("Maps use the first albedo layer's Tile scale, offset and rotation.");
                        ImGui::TextDisabled("Normal: tangent RGB; Specular / Ambient: R channel.");
                        ImGui::TextDisabled(properties.reflectionMode == 1 ? "Cubemap reflections use the selected HDRI panorama." :
                            (properties.reflectionMode == 2 ? "Planar reflections use a virtual camera and a clipped scene pass." :
                                "Reflections are disabled for this surface."));
                        ImGui::TextDisabled("Displacement: grayscale height; black = 0, white = full strength.");
                        ImGui::TextDisabled("Vertex displacement needs subdivided geometry for fine detail.");
                        size_t applyCount = 0;
                        for (const auto& entry : selectedSurfaces) applyCount += entry.second.size();
                        if (applyCount > 1 && ImGui::Button("Apply to all selected surfaces")) {
                            const SurfaceProperties source = properties;
                            for (const auto& entry : selectedSurfaces) {
                                Entity* target = edit.get(entry.first);
                                if (!target) continue;
                                for (int targetId : entry.second) {
                                    if (targetId < 0) continue;
                                    const size_t index = static_cast<size_t>(targetId);
                                    if (target->surfaceProperties.size() <= index)
                                        target->surfaceProperties.resize(index + 1);
                                    target->surfaceProperties[index] = source;
                                }
                            }
                        }
                        ImGui::End();
                    }
                }

                if (createObjectsOpen) {
                    ImGui::SetNextWindowPos(ImVec2(340, 22), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(300, 260), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Create Objects", &createObjectsOpen)) {
                        if (ImGui::Button("+ Cube")) { auto& e = edit.add("Cube"); e.pos = spot; sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Physics box")) { auto& e = edit.add("Box"); e.body = e.dynamic = true; e.pos = spot; sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Weapon child") && edit.get(sel)) {
                        auto& w = edit.add("Weapon"); w.parent = sel; w.pos = {0.4f, 0.4f, -0.6f}; w.scale = {0.12f, 0.12f, 0.8f}; w.script = "scripts/weapon.lua"; w.color = {0.2f, 0.2f, 0.2f}; sel = w.id; }
                        if (ImGui::Button("+ Sphere")) { auto& e = addShape(edit, "Sphere", "sphere", spot); sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Cylinder")) { auto& e = addShape(edit, "Cylinder", "cube", spot, 24); sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Cone")) { auto& e = addShape(edit, "Cone", "cone", spot); sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Torus")) { auto& e = addShape(edit, "Torus", "torus", spot); sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Stairs")) { auto& e = addShape(edit, "Stairs", "stairs", spot); e.scale = {2.f, 1.f, 3.f}; e.body = true; sel = e.id; }
                        if (ImGui::Button("+ Room")) { auto& e = addShape(edit, "Room", "cube", spot + glm::vec3(0, 1.5f, 0)); e.scale = {8, 4, 8}; e.room = true; e.body = true; e.color = {0.7f, 0.45f, 0.35f}; sel = e.id; }
                        ImGui::SameLine(); if (ImGui::Button("+ Light")) sel = addType(edit, "light", "Light", spot).id;
                        ImGui::SameLine(); if (ImGui::Button("+ Spawn point")) sel = addType(edit, "spawn", "Spawn", spot).id;
                        ImGui::SameLine(); if (ImGui::Button("+ Trigger")) sel = addType(edit, "trigger", "Trigger", spot).id;
                    }
                    ImGui::End();
                }

                if (booleanWindowOpen) {
                    ImGui::SetNextWindowPos(ImVec2(650, 22), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(330, 390), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Boolean Operations", &booleanWindowOpen)) {
                                        if (selectedEntities.size() >= 2 && selectedEntities.count(sel)) {
                                            std::vector<int> operands;
                                            for (int id : selectedEntities) if (id != sel) operands.push_back(id);
                                            std::sort(operands.begin(), operands.end());
                                            static bool deleteBooleanOperands = false;
                                            ImGui::Separator();
                                            ImGui::Text("Boolean operands: %d", (int)operands.size());
                                            ImGui::Checkbox("Delete other selected objects after operation", &deleteBooleanOperands);
                                            if (ImGui::Button("Difference  (active - all others)", ImVec2(-1, 0))) {
                                                std::string resultMessage;
                                                std::vector<std::string> booleanDiagnostics;
                                                const bool applied = applyBooleanSceneEntities(
                                                    edit, sel, operands, BooleanOperation::Difference,
                                                    deleteBooleanOperands, resultMessage, booleanDiagnostics);
                                                for (const std::string& diagnostic : booleanDiagnostics) {
                                                    const size_t separator = diagnostic.find(": ");
                                                    const std::string level = separator == std::string::npos ? "DEBUG" : diagnostic.substr(0, separator);
                                                    const std::string text = separator == std::string::npos ? diagnostic : diagnostic.substr(separator + 2);
                                                    logMessage(level.c_str(), text);
                                                }
                                                if (!applied) {
                                                    logMessage("ERROR", std::string("Boolean operation failed: ") + resultMessage);
                                                    std::string logPath, logWriteError;
                                                    if (appendCsgErrorLog(edit, curPath, sel, operands,
                                                            BooleanOperation::Difference, resultMessage,
                                                            logPath, logWriteError))
                                                        setStatus("Boolean failed. Details saved to " + logPath + ".");
                                                    else
                                                        setStatus("Boolean failed; could not write log: " + logWriteError);
                                                } else {
                                                    setStatus(resultMessage);
                                                }
                                                if (applied) {
                                                    gizmoDragging = false;
                                                    selectedEntities.clear();
                                                    selectedEntities.insert(sel);
                                                    selectedSurfaces.clear();
                                                    selectedSurfaceEntity = selectedSurfaceId = -1;
                                                }
                                            }
                                            if (ImGui::Button("Union all", ImVec2(-1, 0))) {
                                                std::string resultMessage;
                                                std::vector<std::string> booleanDiagnostics;
                                                const bool applied = applyBooleanSceneEntities(
                                                    edit, sel, operands, BooleanOperation::Union,
                                                    deleteBooleanOperands, resultMessage, booleanDiagnostics);
                                                for (const std::string& diagnostic : booleanDiagnostics) {
                                                    const size_t separator = diagnostic.find(": ");
                                                    const std::string level = separator == std::string::npos ? "DEBUG" : diagnostic.substr(0, separator);
                                                    const std::string text = separator == std::string::npos ? diagnostic : diagnostic.substr(separator + 2);
                                                    logMessage(level.c_str(), text);
                                                }
                                                if (!applied) {
                                                    logMessage("ERROR", std::string("Boolean operation failed: ") + resultMessage);
                                                    std::string logPath, logWriteError;
                                                    if (appendCsgErrorLog(edit, curPath, sel, operands,
                                                            BooleanOperation::Union, resultMessage,
                                                            logPath, logWriteError))
                                                        setStatus("Boolean failed. Details saved to " + logPath + ".");
                                                    else
                                                        setStatus("Boolean failed; could not write log: " + logWriteError);
                                                } else {
                                                    setStatus(resultMessage);
                                                }
                                                if (applied) {
                                                    gizmoDragging = false;
                                                    selectedEntities.clear();
                                                    selectedEntities.insert(sel);
                                                    selectedSurfaces.clear();
                                                    selectedSurfaceEntity = selectedSurfaceId = -1;
                                                }
                                            }
                                            if (ImGui::Button("Intersection all", ImVec2(-1, 0))) {
                                                std::string resultMessage;
                                                std::vector<std::string> booleanDiagnostics;
                                                const bool applied = applyBooleanSceneEntities(
                                                    edit, sel, operands, BooleanOperation::Intersection,
                                                    deleteBooleanOperands, resultMessage, booleanDiagnostics);
                                                for (const std::string& diagnostic : booleanDiagnostics) {
                                                    const size_t separator = diagnostic.find(": ");
                                                    const std::string level = separator == std::string::npos ? "DEBUG" : diagnostic.substr(0, separator);
                                                    const std::string text = separator == std::string::npos ? diagnostic : diagnostic.substr(separator + 2);
                                                    logMessage(level.c_str(), text);
                                                }
                                                if (!applied) {
                                                    logMessage("ERROR", std::string("Boolean operation failed: ") + resultMessage);
                                                    std::string logPath, logWriteError;
                                                    if (appendCsgErrorLog(edit, curPath, sel, operands,
                                                            BooleanOperation::Intersection, resultMessage,
                                                            logPath, logWriteError))
                                                        setStatus("Boolean failed. Details saved to " + logPath + ".");
                                                    else
                                                        setStatus("Boolean failed; could not write log: " + logWriteError);
                                                } else {
                                                    setStatus(resultMessage);
                                                }
                                                if (applied) {
                                                    gizmoDragging = false;
                                                    selectedEntities.clear();
                                                    selectedEntities.insert(sel);
                                                    selectedSurfaces.clear();
                                                    selectedSurfaceEntity = selectedSurfaceId = -1;
                                                }
                                            }
                                            if (!status.empty() && glfwGetTime() <= statusUntil)
                                                ImGui::TextWrapped("%s", status.c_str());
                                            ImGui::TextDisabled("Active mesh or room is the target; other selected meshes/rooms are operands in ID order.");
                                        }
                        
                    }
                    ImGui::End();
                }

                if (inspectorOpen) {
                ImGui::SetNextWindowPos(ImVec2(0, 360), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(400, 350), ImGuiCond_FirstUseEver);
                ImGui::Begin("Inspector", &inspectorOpen);
                if (auto* e = edit.get(sel)) {
                    textField("Name", e->name); strCombo("Type", e->type, {"mesh", "light", "spawn", "trigger"});
                    ImGui::DragFloat3("Position", &e->pos.x, 0.05f); ImGui::DragFloat3("Rotation", &e->rot.x, 0.5f);
                    ImGui::Separator();
                    ImGui::Checkbox("Acoustic zone (3D audio only)", &e->acousticZoneEnabled);
                    if (e->acousticZoneEnabled) {
                        if (e->type != "mesh" && e->type != "trigger")
                            ImGui::DragFloat3("Zone bounds", &e->scale.x, 0.05f, 0.01f, 1000.f);
                        ImGui::DragFloat("Reverb amount", &e->acousticReverb, 0.01f, 0.f, 1.f, "%.2f");
                        ImGui::DragFloat("Reverb decay", &e->acousticDecay, 0.01f, 0.f, 0.95f, "%.2f");
                        ImGui::DragFloat("Blend distance", &e->acousticBlendDistance, 0.05f, 0.f, 100.f, "%.2f");
                        ImGui::TextDisabled("Zone bounds use this entity's scale and rotation.\nOnly spatial 3D voices are processed.");
                    }
                    if (e->type == "mesh") {
                        const std::string previousMesh = e->mesh;
                        const int previousSides = e->sides, previousRings = e->rings;
                        const int previousStairSteps = e->stairSteps;
                        const float previousStairStepHeight = e->stairStepHeight;
                        const bool previousStairRamp = e->stairRamp;
                        const bool previousStairSlantedUnderside = e->stairSlantedUnderside;
                        const bool previousSmooth = e->smooth;
                        shapeUI(*e);
                        if (e->mesh != previousMesh || e->sides != previousSides ||
                            e->rings != previousRings || e->smooth != previousSmooth ||
                            e->stairSteps != previousStairSteps || e->stairStepHeight != previousStairStepHeight ||
                            e->stairRamp != previousStairRamp || e->stairSlantedUnderside != previousStairSlantedUnderside) {
                            e->surfaceFaces.clear();
                            e->surfaceProperties.clear();
                            selectedSurfaceEntity = selectedSurfaceId = -1;
                            selectedSurfaces.clear();
                        }
                        if (ImGui::Checkbox("Room (hollow, light-tight)", &e->room) && e->room) e->body = true;
                        if (e->room) {
                            if (e->roomBooleanGeometry)
                                ImGui::TextDisabled("Wall thickness is baked into the Boolean room geometry.");
                            else
                                ImGui::DragFloat("Wall thickness", &e->wall, 0.02f, 0.05f, 5.f);
                            ImGui::Checkbox("Stitch with overlapping rooms", &e->stitch);
                            ImGui::ColorEdit3("Interior color", &e->innerColor.x);
                            ImGui::TextDisabled("Overlapping rooms get passages automatically.\nNested room inside another: turn Stitch off.\nLight and sun never cross walls.");
                        }
                        textField("Lua script", e->script);
                        ImGui::DragFloat3("Scale", &e->scale.x, 0.05f); ImGui::ColorEdit3("Color", &e->color.x);
                        ImGui::Checkbox("Physics body", &e->body); ImGui::SameLine();
                        if (e->mesh == "stairs") {
                            e->dynamic = false;
                            ImGui::TextDisabled("Static triangle-mesh collision");
                        } else ImGui::Checkbox("Dynamic", &e->dynamic);
                        ImGui::Checkbox("Lock collider rotation", &e->lockrot); ImGui::Checkbox("Cast shadow", &e->shadow);
                        ImGui::DragFloat("Mass", &e->mass, 0.1f, 0.1f, 1000.f); ImGui::InputInt("Owner (net player)", &e->owner);
                        ImGui::Separator(); ImGui::TextUnformatted("Material: texture layers per face (last layer = on top)");
                        auto slots = slotsOf(*e); if (curFace >= (int)slots.size()) curFace = 0;
                        if (ImGui::BeginCombo("Face / surface", slots[curFace].second)) { for (int i = 0; i < (int)slots.size(); i++) if (ImGui::Selectable(slots[i].second, i == curFace)) curFace = i; ImGui::EndCombo(); }
                        static int matSurf = 0;
                        std::vector<Layer>* activeLayers = nullptr;
                        Faces* legacyFaces = nullptr;
                        auto activeSelectionIt = selectedSurfaces.find(e->id);
                        bool surfaceMaterial = polygonPaintMode && selectedSurfaceEntity == e->id && selectedSurfaceId >= 0 && activeSelectionIt != selectedSurfaces.end() && activeSelectionIt->second.count(selectedSurfaceId) != 0;
                        if (surfaceMaterial) {
                            size_t selectedSurfaceCount = 0; for (const auto& entry : selectedSurfaces) selectedSurfaceCount += entry.second.size();
                            if (e->surfaceFaces.size() <= (size_t)selectedSurfaceId) e->surfaceFaces.resize((size_t)selectedSurfaceId + 1);
                            ImGui::Text("Active surface: %d (object %d) | Shared group: %d", selectedSurfaceId, e->id, (int)selectedSurfaceCount);
                            ImGui::TextDisabled("Changing the texture manually applies it to every selected surface. Other material settings stay local.");
                            activeLayers = &e->surfaceFaces[(size_t)selectedSurfaceId];
                        } else {
                            if (e->room) { ImGui::RadioButton("Outside surface", &matSurf, 0); ImGui::SameLine(); ImGui::RadioButton("Inside surface", &matSurf, 1); } else matSurf = 0;
                            legacyFaces = (e->room && matSurf == 1) ? &e->innerFaces : &e->faces;
                            activeLayers = &(*legacyFaces)[slots[curFace].first];
                            if (polygonPaintMode) {
                                ImGui::TextDisabled(e->room
                                    ? "Select a generated room surface to override its material; unpainted surfaces use Outside / Inside defaults."
                                    : "Select a polygon in the viewport to override its material.");
                            }
                        }
                        auto& L = *activeLayers; int rm = -1, mv = -1, mvd = 0;
                        auto applySurfaceTextureEdit = [&](size_t layerIndex, const std::string& texture) {
                            if (!surfaceMaterial) return;
                            for (const auto& entry : selectedSurfaces) {
                                Entity* target = edit.get(entry.first); if (!target) continue;
                                for (int surfaceId : entry.second) {
                                    if (surfaceId < 0 || (target->id == e->id && surfaceId == selectedSurfaceId)) continue;
                                    if (target->surfaceFaces.size() <= (size_t)surfaceId)
                                        target->surfaceFaces.resize((size_t)surfaceId + 1);
                                    auto& targetLayers = target->surfaceFaces[(size_t)surfaceId];
                                    if (targetLayers.size() <= layerIndex) targetLayers.resize(layerIndex + 1);
                                    targetLayers[layerIndex].tex = texture;
                                }
                            }
                        };
                        for (size_t i = 0; i < L.size(); i++) {
                            ImGui::PushID((int)i); auto& l = L[i]; ImGui::Separator(); ImGui::Text("Layer %d%s", (int)i + 1, i == 0 ? " (bottom)" : (i + 1 == L.size() ? " (top)" : ""));
                            if (!l.tex.empty()) { ImGui::Image((ImTextureID)(intptr_t)R.texture(l.tex), ImVec2(48, 48)); ImGui::SameLine(); }
                            ImGui::BeginGroup();
                            const bool textureEdited = texCombo("Texture", l.tex, texFiles);
                            if (textureEdited) applySurfaceTextureEdit(i, l.tex);
                            ImGui::ColorEdit3("Tint", &l.tint.x);
                            
                            ImGui::EndGroup();
                            ImGui::DragFloat2("Tiling", &l.scale.x, 0.05f);
                            ImGui::DragFloat2("Offset", &l.offset.x, 0.01f);
                            ImGui::DragFloat("UV rotation (degrees)", &l.rotation, 1.f, -360.f, 360.f);
                            ImGui::SliderFloat("Opacity", &l.opacity, 0.f, 1.f);
                            ImGui::Combo("Blend", &l.mode, "Mix\0Multiply\0Add\0");
                            ImGui::Checkbox("Tile per meter (world size)", &l.world);
                            if (ImGui::SmallButton("Raise") && i + 1 < L.size()) { mv = (int)i; mvd = 1; }
                            ImGui::SameLine(); if (ImGui::SmallButton("Lower") && i > 0) { mv = (int)i; mvd = -1; }
                            ImGui::SameLine(); if (ImGui::SmallButton("Remove")) rm = (int)i;
                            ImGui::PopID();
                        }
                        if (mv >= 0) std::swap(L[mv], L[mv + mvd]);
                        if (rm >= 0) L.erase(L.begin() + rm);
                        ImGui::Separator();
                        if (L.size() < 4 && ImGui::Button("+ Add layer")) L.push_back(Layer{});
                        ImGui::SameLine(); if (ImGui::Button("Clear face")) L.clear();
                        if (!surfaceMaterial && legacyFaces) { ImGui::SameLine(); if (ImGui::Button("Copy to all faces")) { auto src = L; for (auto& f : *legacyFaces) f = src; } }
                    } else if (e->type == "light") {
                        ImGui::ColorEdit3("Light color", &e->color.x); ImGui::DragFloat("Intensity", &e->intensity, 0.05f, 0.f, 20.f);
                        ImGui::DragFloat("Range", &e->range, 0.2f, 0.5f, 200.f); ImGui::Checkbox("Cast shadows (2 nearest lamps)", &e->shadow);
                    } else if (e->type == "spawn") {
                        ImGui::TextUnformatted("Player appears here. This spawner owns the player preset.");
                        if (ImGui::Button("Edit Player Settings...")) playerSettingsOpen = true;
                    } else if (e->type == "trigger") {
                        ImGui::DragFloat3("Size", &e->scale.x, 0.05f);
                        strCombo("Action", e->action, {"next_level", "respawn", "lua", "play_audio", "music_state"});
                        if (e->action == "next_level") { sceneCombo("Target scene", e->target, sceneFiles); ImGui::TextUnformatted("Empty target = scene's 'Next scene'"); }
                        else if (e->action == "respawn") ImGui::TextUnformatted("Player -> spawn point.\nOther bodies are destroyed.");
                        else if (e->action == "play_audio") {
                            ImGui::TextDisabled("Plays when a player enters this trigger.");
                            textField("OGG audio file", e->triggerAudioPath);
                            strCombo("Audio bus", e->triggerAudioBus, {"effects", "environment", "music"});
                            ImGui::SliderFloat("Volume", &e->triggerAudioVolume, 0.f, 1.f);
                            ImGui::Checkbox("Loop playback", &e->triggerAudioLooping);
                            ImGui::Checkbox("Spatial 3D sound", &e->triggerAudioSpatial);
                            ImGui::DragFloat("Start delay (s)", &e->triggerAudioDelay, 0.05f, 0.f, 60.f);
                            ImGui::Checkbox("Stop/fade when player exits", &e->triggerAudioStopOnExit);
                            if (e->triggerAudioStopOnExit)
                                ImGui::DragFloat("Exit fade (s)", &e->triggerAudioFadeOut, 0.05f, 0.f, 30.f);
                            ImGui::Checkbox("Trigger only once", &e->triggerAudioOnce);
                        }
                        else if (e->action == "music_state") {
                            std::vector<std::string> stateNames;
                            for (const auto& state : edit.musicStates) stateNames.push_back(state.name);
                            strCombo("Music state", e->triggerMusicState, stateNames);
                            ImGui::TextDisabled("Changes the active scene music state.");
                            ImGui::DragFloat("Start delay (s)", &e->triggerAudioDelay, 0.05f, 0.f, 60.f);
                            ImGui::Checkbox("Trigger only once", &e->triggerAudioOnce);
                        }
                        else ImGui::TextUnformatted("Calls on_trigger(trigger_id, body_id)\nin game script.");
                    }
                    int requestedParent = e->parent;
                    if (ImGui::InputInt("Parent id (-1 = none)", &requestedParent)) {
                        if (!edit.setParent(e->id, requestedParent))
                            requestedParent = e->parent;
                    }
                } else ImGui::TextUnformatted("Nothing selected");
                ImGui::End();
                }

                if (playerSettingsOpen) {
                    Entity* spawner = edit.get(sel);
                    if (!spawner || spawner->type != "spawn") {
                        ImGui::SetNextWindowPos(ImVec2(600, 80), ImGuiCond_FirstUseEver);
                    }
                    ImGui::SetNextWindowSize(ImVec2(410, 820), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Player Settings", &playerSettingsOpen)) {
                        if (!spawner || spawner->type != "spawn") {
                            ImGui::TextUnformatted("Select a Spawn object in Hierarchy to edit its player preset.");
                        } else {
                            ImGui::Text("Spawner: %s (ID %d)", spawner->name.c_str(), spawner->id);
                            ImGui::Separator();
                            strCombo("Player mesh", spawner->playerMesh, {"cube", "sphere", "cone", "torus", "none"});
                            textField("Player script", spawner->playerScript);
                            ImGui::DragFloat3("Player scale", &spawner->playerScale.x, 0.02f, 0.01f, 100.f);
                            ImGui::ColorEdit3("Player color", &spawner->playerColor.x);
                            ImGui::Separator(); ImGui::TextUnformatted("Physics");
                            ImGui::Checkbox("Physics body", &spawner->playerBody);
                            ImGui::SameLine(); ImGui::Checkbox("Dynamic", &spawner->playerDynamic);
                            ImGui::Checkbox("Lock collider rotation", &spawner->playerLockrot);
                            ImGui::DragFloat("Mass (virtual character)", &spawner->playerMass, 0.1f, 1.f, 5.f);
                            ImGui::Separator(); ImGui::TextUnformatted("Movement");
                            ImGui::DragFloat("Move speed", &spawner->playerSpeed, 0.1f, 0.f, 1000.f);
                            ImGui::DragFloat("Jump force", &spawner->playerJump, 0.1f, 0.f, 1000.f);
                            ImGui::Separator();
                            if (ImGui::CollapsingHeader("Player audio profile", ImGuiTreeNodeFlags_DefaultOpen)) {
                                ImGui::TextDisabled("OGG Vorbis files; paths are relative to the project.");
                                auto playerAudioCueUI = [&](const char* id, const char* label, PlayerAudioCue& cue) {
                                    ImGui::PushID(id);
                                    ImGui::TextUnformatted(label);
                                    textField("OGG file", cue.path);
                                    ImGui::SameLine();
                                    ImGui::SetNextItemWidth(110.f);
                                    ImGui::SliderFloat("Volume", &cue.volume, 0.f, 1.f, "%.2f");
                                    ImGui::PopID();
                                };
                                playerAudioCueUI("footsteps", "Walking footsteps", spawner->playerFootsteps);
                                playerAudioCueUI("running", "Running footsteps", spawner->playerRunning);
                                playerAudioCueUI("jump", "Jump", spawner->playerJumpAudio);
                                playerAudioCueUI("landing", "Landing", spawner->playerLanding);
                                playerAudioCueUI("hurt", "Damage received", spawner->playerHurt);
                                playerAudioCueUI("death", "Death", spawner->playerDeath);
                                playerAudioCueUI("respawn", "Respawn", spawner->playerRespawn);
                                ImGui::Separator();
                                ImGui::TextUnformatted("3D sound distance");
                                ImGui::DragFloat("Min distance", &spawner->playerAudioMinDistance, 0.1f, 0.01f, 1000.f);
                                ImGui::DragFloat("Max distance", &spawner->playerAudioMaxDistance, 0.5f, 0.02f, 10000.f);
                                ImGui::DragFloat("Rolloff", &spawner->playerAudioRolloff, 0.05f, 0.f, 10.f);
                            }
                            ImGui::Separator(); ImGui::TextUnformatted("Equipment slots (up to 9)");
                            static int activePlayerSlot = 0;
                            char slotLabel[32]; std::snprintf(slotLabel, sizeof(slotLabel), "Slot %d", activePlayerSlot + 1);
                            if (ImGui::BeginCombo("Equipment slot", slotLabel)) {
                                for (int i = 0; i < 9; ++i) {
                                    char label[32]; std::snprintf(label, sizeof(label), "Slot %d%s", i + 1, spawner->playerSlots[i].enabled ? " (enabled)" : "");
                                    if (ImGui::Selectable(label, activePlayerSlot == i)) activePlayerSlot = i;
                                }
                                ImGui::EndCombo();
                            }
                            PlayerSlot& slot = spawner->playerSlots[activePlayerSlot];
                            ImGui::Checkbox("Enabled", &slot.enabled);
                            strCombo("Category", slot.category, {"weapon", "item", "other"});
                            textField("Object name", slot.name);
                            strCombo("Object mesh", slot.mesh, {"cube", "sphere", "cone", "torus", "none"});
                            textField("Object script", slot.script);
                            ImGui::DragFloat3("Local position", &slot.pos.x, 0.01f);
                            ImGui::DragFloat3("Local rotation", &slot.rot.x, 0.5f);
                            ImGui::DragFloat3("Local scale", &slot.scale.x, 0.01f, 0.001f, 100.f);
                            ImGui::ColorEdit3("Object color", &slot.color.x);
                            ImGui::TextDisabled("Enabled slots are spawned as children of the player.");
                        }
                    }
                    ImGui::End();
                }

                if (scenesOpen) {
                ImGui::SetNextWindowPos(ImVec2(940, 22), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(390, 720), ImGuiCond_FirstUseEver);
                ImGui::Begin("Scenes", &scenesOpen);
                ImGui::Text("Open: %s", curPath.c_str());
                for (auto& f : sceneFiles) if (ImGui::Selectable(f.c_str(), f == curPath)) toOpen = f;
                ImGui::TextUnformatted("(switching auto-saves the current scene)");
                ImGui::Separator();
                ImGui::InputText("##newname", newName, sizeof newName); ImGui::SameLine();
                if (ImGui::Button("Create scene") && newName[0]) toNew = newName;
                ImGui::Separator(); ImGui::TextUnformatted("Scene settings");
                ImGui::ColorEdit3("Ambient light", &edit.ambient.x); ImGui::DragFloat("Sun", &edit.sun, 0.01f, 0.f, 3.f);
                ImGui::SliderFloat("Sun direction", &edit.sunYaw, 0.f, 360.f); ImGui::SliderFloat("Sun elevation", &edit.sunPitch, 5.f, 89.f);
                ImGui::Checkbox("Rooms isolate light", &edit.lightIsolation); if (edit.lightIsolation) ImGui::SliderFloat("Interior ambient", &edit.roomAmbient, 0.f, 1.f);
                ImGui::Checkbox("Dynamic shadows", &edit.shadows);
                if (edit.shadows) {
                    int q = edit.shadowRes <= 1024 ? 0 : edit.shadowRes >= 4096 ? 2 : 1;
                    if (ImGui::Combo("Shadow quality", &q, "Low (1024)\0Medium (2048)\0High (4096)\0")) edit.shadowRes = q == 0 ? 1024 : q == 2 ? 4096 : 2048;
                    ImGui::DragFloat("Shadow distance", &edit.shadowDist, 0.5f, 5.f, 200.f);
                }
                sceneCombo("Next scene", edit.nextScene, sceneFiles); textField("Game script", edit.gameScript);

                if (ImGui::CollapsingHeader("Audio", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::TextDisabled("Audio assets use project-relative OGG/Vorbis paths.");

                    ImGui::SeparatorText("Background music");
                    textField("Music file", edit.musicPath);
                    ImGui::SliderFloat("Music volume", &edit.musicVolume, 0.f, 1.f);
                    ImGui::Checkbox("Loop music", &edit.musicLooping);
                    ImGui::DragFloat("Music fade-in (s)", &edit.musicFadeIn, 0.05f, 0.f, 30.f, "%.2f");

                    ImGui::SeparatorText("Main ambience");
                    textField("Ambience file", edit.ambiencePath);
                    ImGui::SliderFloat("Ambience volume", &edit.ambienceVolume, 0.f, 1.f);
                    ImGui::Checkbox("Loop ambience", &edit.ambienceLooping);
                    ImGui::DragFloat("Ambience fade-in (s)", &edit.ambienceFadeIn, 0.05f, 0.f, 30.f, "%.2f");

                    ImGui::SeparatorText("Additional ambience layers");
                    for (size_t i = 0; i < edit.ambienceLayers.size(); ++i) {
                        auto& layer = edit.ambienceLayers[i];
                        ImGui::PushID((int)i);
                        const std::string title = "Layer " + std::to_string(i + 1);
                        if (ImGui::TreeNode(title.c_str())) {
                            textField("Audio file", layer.path);
                            ImGui::SliderFloat("Volume", &layer.volume, 0.f, 1.f);
                            ImGui::Checkbox("Loop", &layer.looping);
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }

                    ImGui::SeparatorText("Music states / playlists");
                    ImGui::TextDisabled("Tracks advance when playback ends. Enable Loop to keep a track playing.");
                    std::vector<std::string> musicStateNames;
                    for (const auto& state : edit.musicStates) musicStateNames.push_back(state.name);
                    strCombo("Default music state", edit.defaultMusicState, musicStateNames);
                    int removeMusicState = -1;
                    for (size_t stateIndex = 0; stateIndex < edit.musicStates.size(); ++stateIndex) {
                        auto& state = edit.musicStates[stateIndex];
                        ImGui::PushID((int)stateIndex);
                        if (ImGui::TreeNode(state.name.c_str())) {
                            const std::string previousStateName = state.name;
                            textField("State name", state.name);
                            if (state.name != previousStateName) {
                                if (edit.defaultMusicState == previousStateName) edit.defaultMusicState = state.name;
                                for (auto& entity : edit.ents)
                                    if (entity.second.triggerMusicState == previousStateName)
                                        entity.second.triggerMusicState = state.name;
                            }
                            ImGui::DragFloat("Crossfade (s)", &state.fadeSeconds, 0.05f, 0.f, 30.f, "%.2f");
                            ImGui::Checkbox("Shuffle tracks", &state.randomOrder);
                            int removeTrack = -1;
                            for (size_t trackIndex = 0; trackIndex < state.tracks.size(); ++trackIndex) {
                                auto& track = state.tracks[trackIndex];
                                ImGui::PushID((int)trackIndex);
                                ImGui::Separator();
                                ImGui::Text("Track %d", (int)trackIndex + 1);
                                textField("OGG file", track.path);
                                ImGui::SliderFloat("Volume", &track.volume, 0.f, 1.f);
                                ImGui::Checkbox("Loop", &track.looping);
                                if (ImGui::SmallButton("Remove track")) removeTrack = (int)trackIndex;
                                ImGui::PopID();
                            }
                            if (removeTrack >= 0) state.tracks.erase(state.tracks.begin() + removeTrack);
                            if (ImGui::Button("Add track")) state.tracks.push_back(SceneMusicTrack{});
                            ImGui::SameLine();
                            if (ImGui::Button("Remove state")) removeMusicState = (int)stateIndex;
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }
                    if (removeMusicState >= 0) {
                        const std::string removedName = edit.musicStates[(size_t)removeMusicState].name;
                        edit.musicStates.erase(edit.musicStates.begin() + removeMusicState);
                        if (edit.defaultMusicState == removedName) edit.defaultMusicState.clear();
                        for (auto& entity : edit.ents)
                            if (entity.second.triggerMusicState == removedName) entity.second.triggerMusicState.clear();
                    }
                    if (ImGui::Button("Add music state")) {
                        SceneMusicState state;
                        state.name = "Music State " + std::to_string(edit.musicStates.size() + 1);
                        if (edit.defaultMusicState.empty()) edit.defaultMusicState = state.name;
                        edit.musicStates.push_back(std::move(state));
                    }

                    ImGui::Separator();
                    ImGui::DragFloat("Scene fade-out (s)", &edit.audioFadeOut, 0.05f, 0.f, 30.f, "%.2f");
                }
                ImGui::Separator();
                if (sceneCombo("Start scene", proj.start, sceneFiles)) proj.save();
                ImGui::End();
                }

                if (texturesOpen) {
                ImGui::SetNextWindowPos(ImVec2(940, 470), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(340, 240), ImGuiCond_FirstUseEver);
                ImGui::Begin("Textures", &texturesOpen);
                ImGui::InputText("Image path", impPath, sizeof impPath); ImGui::SameLine();
                if (ImGui::Button("Import")) { std::string r = importImage(impPath); if (!r.empty()) { R.reload(r); texMsg = "Imported " + r; impPath[0] = 0; } else texMsg = "Cannot import (png/jpg/bmp/tga/hdr)"; texFiles = listTextures(); hdriFiles = listHDRI(); }
                ImGui::TextUnformatted("or drag & drop an image into this window"); if (!texMsg.empty()) ImGui::TextUnformatted(texMsg.c_str());
                if (ImGui::Button("Refresh textures")) { for (auto& f : texFiles) R.reload(f); for (auto& f : hdriFiles) R.reload(f); texFiles = listTextures(); hdriFiles = listHDRI(); }
                for (auto& f : texFiles) { ImGui::Image((ImTextureID)(intptr_t)R.texture(f), ImVec2(40, 40)); ImGui::SameLine(); ImGui::TextUnformatted(f.c_str()); }
                if (!hdriFiles.empty()) { ImGui::Separator(); ImGui::TextUnformatted("HDRI panoramas (.hdr):"); for (const auto& f : hdriFiles) ImGui::BulletText("%s", f.c_str()); }
                ImGui::End();
                }

                if (levelGraphOpen) {
                ImGui::SetNextWindowPos(ImVec2(340, 22), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(260, 160), ImGuiCond_FirstUseEver);
                ImGui::Begin("Level graph", &levelGraphOpen);
                if (ImGui::Button("Refresh")) { edit.save(curPath); refresh(); }
                for (auto& [f, ls] : graph) {
                    ImGui::PushID(f.c_str());
                    if (ImGui::Selectable((f == proj.start ? f + "  [START]" : f).c_str(), f == curPath)) toOpen = f;
                    for (auto& l : ls) {
                        bool ok = fs::exists(l);
                        ImGui::TextColored(ok ? ImVec4(0.4f, 1, 0.5f, 1) : ImVec4(1, 0.4f, 0.4f, 1), "    -> %s%s", l.c_str(), ok ? "" : "  (MISSING)");
                    }
                    ImGui::PopID();
                }
                ImGui::End();
                }

                std::vector<std::string> screenNames;
                screenNames.reserve(screens.size());
                for (const auto& [screenName, screen] : screens) screenNames.push_back(screenName);
                std::sort(screenNames.begin(), screenNames.end());

                // ---------- Проект и сборка ----------
                if (projectBuildOpen) {
                ImGui::SetNextWindowPos(ImVec2(610, 22), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(320, 330), ImGuiCond_FirstUseEver);
                ImGui::Begin("Project / Build", &projectBuildOpen);
                textField("Game name", proj.name); sceneCombo("Start scene", proj.start, sceneFiles);
                sceneCombo("Main menu", proj.mainMenu, screenNames); sceneCombo("Pause menu", proj.pauseMenu, screenNames);
                ImGui::InputInt("Window width", &proj.width); ImGui::InputInt("Window height", &proj.height);
                ImGui::Checkbox("Start fullscreen", &proj.fullscreen); ImGui::Checkbox("Keep console window (Windows)", &proj.console);
                if (ImGui::Button("Save settings")) proj.save();
                ImGui::Separator();
                if (ImGui::Button("Test game with menus")) { saveAll(); if (screens.count(proj.mainMenu)) { preview = true; menu = proj.mainMenu; } else startSingle(proj.start); }
                if (ImGui::Button("BUILD GAME (single exe)")) doBuild = true;
                if (!buildMsg.empty()) ImGui::TextWrapped("%s", buildMsg.c_str());
                ImGui::End();
                }

                // ---------- Редактор меню ----------
                if (uiEditorOpen) {
                ImGui::SetNextWindowPos(ImVec2(610, 360), ImGuiCond_FirstUseEver); ImGui::SetNextWindowSize(ImVec2(320, 350), ImGuiCond_FirstUseEver);
                ImGui::Begin("UI editor (menus)", &uiEditorOpen);
                for (auto& n : screenNames) if (ImGui::Selectable(n.c_str(), n == curUI)) { curUI = n; selEl = -1; }
                ImGui::InputText("##newui", newUI, sizeof newUI); ImGui::SameLine();
                if (ImGui::Button("New screen") && newUI[0]) {
                    std::string n = newUI; for (auto& c : n) if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-')) c = '_';
                    if (!screens.count(n)) { screens[n] = blankScreen(n); fs::create_directories("ui"); screens[n].save("ui/" + n + ".ui"); }
                    curUI = n; selEl = -1;
                }
                ImGui::Checkbox("Preview in viewport", &uiPreview);
                auto sit = screens.find(curUI);
                if (sit != screens.end()) {
                    UIScreen& sc = sit->second; ImGui::Separator();
                    ImGui::ColorEdit4("Background", &sc.bg.x); texCombo("Background image", sc.image, texFiles);
                    strCombo("Align", sc.align, {"left", "center", "right"}); strCombo("Vertical", sc.valign, {"top", "center"});
                    ImGui::DragFloat("Spacing", &sc.spacing, 0.5f, 0.f, 120.f);
                    ImGui::Separator();
                    if (ImGui::Button("+ Button")) { sc.els.push_back(mkEl("button", "Button", 1.1f)); selEl = (int)sc.els.size() - 1; }
                    ImGui::SameLine(); if (ImGui::Button("+ Label")) { sc.els.push_back(mkEl("label", "Text", 1.f)); selEl = (int)sc.els.size() - 1; }
                    ImGui::SameLine(); if (ImGui::Button("+ Input")) { auto e = mkEl("input", "", 1.f); e.id = "ip"; e.label = "Label"; sc.els.push_back(e); selEl = (int)sc.els.size() - 1; }
                    ImGui::SameLine(); if (ImGui::Button("+ Image")) { auto e = mkEl("image", "", 1.f); e.w = 200; e.h = 200; sc.els.push_back(e); selEl = (int)sc.els.size() - 1; }
                    ImGui::SameLine(); if (ImGui::Button("+ Spacer")) { sc.els.push_back(mkEl("spacer", "", 1.f, "none", "", glm::vec3(1.f), glm::vec3(0.f), 0, 30)); selEl = (int)sc.els.size() - 1; }
                    for (int i = 0; i < (int)sc.els.size(); i++) {
                        std::string l = std::to_string(i + 1) + ". " + sc.els[i].type + (sc.els[i].text.empty() ? "" : ": " + sc.els[i].text);
                        if (ImGui::Selectable(l.c_str(), selEl == i)) selEl = i;
                    }
                    if (selEl >= 0 && selEl < (int)sc.els.size()) {
                        if (ImGui::Button("Up") && selEl > 0) { std::swap(sc.els[selEl], sc.els[selEl - 1]); selEl--; }
                        ImGui::SameLine(); if (ImGui::Button("Down") && selEl + 1 < (int)sc.els.size()) { std::swap(sc.els[selEl], sc.els[selEl + 1]); selEl++; }
                        ImGui::SameLine(); if (ImGui::Button("Delete element")) { sc.els.erase(sc.els.begin() + selEl); selEl = -1; }
                    }
                    if (selEl >= 0 && selEl < (int)sc.els.size()) {
                        UIElem& e = sc.els[selEl]; ImGui::Separator(); ImGui::Text("Element: %s", e.type.c_str());
                        if (e.type == "label") { textField("Text", e.text); ImGui::DragFloat("Text size", &e.size, 0.05f, 0.3f, 6.f); ImGui::ColorEdit3("Color", &e.color.x); }
                        else if (e.type == "button") {
                            textField("Text", e.text); ImGui::DragFloat("Text size", &e.size, 0.05f, 0.3f, 4.f); ImGui::ColorEdit3("Text color", &e.color.x); ImGui::ColorEdit3("Button color", &e.bg.x);
                            ImGui::DragFloat("Width", &e.w, 1.f, 40.f, 1200.f); ImGui::DragFloat("Height", &e.h, 1.f, 20.f, 400.f);
                            if (ImGui::BeginCombo("Action", e.action.c_str())) { for (int k = 0; k < kActionCount; k++) if (ImGui::Selectable(kActions[k], e.action == kActions[k])) e.action = kActions[k]; ImGui::EndCombo(); }
                            if (e.action == "start_game" || e.action == "host_game") { sceneCombo("Scene (empty = start scene)", e.target, sceneFiles); }
                            else if (e.action == "open_menu") sceneCombo("Screen to open", e.target, screenNames);
                            else if (e.action == "join_game") ImGui::TextUnformatted("Address comes from the input with id 'ip'");
                        }
                        else if (e.type == "input") { textField("Variable id", e.id); textField("Default value", e.text); textField("Label", e.label); ImGui::DragFloat("Text size", &e.size, 0.05f, 0.3f, 3.f); ImGui::DragFloat("Width", &e.w, 1.f, 60.f, 1200.f); ImGui::ColorEdit3("Label color", &e.color.x); }
                        else if (e.type == "image") { texCombo("Texture", e.target, texFiles); ImGui::DragFloat("Width", &e.w, 1.f, 8.f, 2000.f); ImGui::DragFloat("Height", &e.h, 1.f, 8.f, 2000.f); }
                        else if (e.type == "spacer") ImGui::DragFloat("Height", &e.h, 1.f, 1.f, 600.f);
                    }
                    ImGui::Separator();
                    if (ImGui::Button("Save screen")) { fs::create_directories("ui"); sc.save("ui/" + curUI + ".ui"); }
                    ImGui::SameLine(); if (ImGui::Button("Delete screen")) { std::error_code ec; fs::remove("ui/" + curUI + ".ui", ec); screens.erase(curUI); curUI.clear(); selEl = -1; }
                }
                ImGui::End();
                }

                // ---------- Встроенная консоль редактора ----------
                if (consoleOpen) {
                    ImGui::SetNextWindowPos(ImVec2(340, 500), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(760, 220), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Console", &consoleOpen)) {
                        if (ImGui::SmallButton("Clear")) consoleEntries.clear();
                        ImGui::SameLine();
                        ImGui::Checkbox("Info", &consoleShowInfo); ImGui::SameLine();
                        ImGui::Checkbox("Warning", &consoleShowWarning); ImGui::SameLine();
                        ImGui::Checkbox("Error", &consoleShowError); ImGui::SameLine();
                        ImGui::Checkbox("Debug", &consoleShowDebug); ImGui::SameLine();
                        ImGui::Checkbox("Auto-scroll", &consoleAutoScroll);
                        ImGui::SetNextItemWidth(220.f);
                        ImGui::InputTextWithHint("##console_search", "Search messages...", consoleSearch, sizeof(consoleSearch));
                        ImGui::Separator();
                        const bool wasAtBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 8.f;
                        ImGui::BeginChild("##console_log", ImVec2(0, 0), false,
                            ImGuiWindowFlags_HorizontalScrollbar);
                        for (const ConsoleEntry& entry : consoleEntries) {
                            const bool enabled =
                                (entry.level == "INFO" && consoleShowInfo) ||
                                (entry.level == "WARNING" && consoleShowWarning) ||
                                (entry.level == "ERROR" && consoleShowError) ||
                                (entry.level == "DEBUG" && consoleShowDebug);
                            if (!enabled) continue;
                            if (consoleSearch[0] && entry.message.find(consoleSearch) == std::string::npos)
                                continue;
                            ImVec4 color = ImVec4(0.78f, 0.82f, 0.86f, 1.f);
                            if (entry.level == "WARNING") color = ImVec4(1.f, 0.78f, 0.28f, 1.f);
                            else if (entry.level == "ERROR") color = ImVec4(1.f, 0.35f, 0.32f, 1.f);
                            else if (entry.level == "DEBUG") color = ImVec4(0.35f, 0.78f, 0.92f, 1.f);
                            ImGui::TextColored(color, "[%8.2f] %-7s %s",
                                entry.time, entry.level.c_str(), entry.message.c_str());
                        }
                        if (consoleAutoScroll && wasAtBottom) ImGui::SetScrollHereY(1.f);
                        ImGui::EndChild();
                    }
                    ImGui::End();
                }
            }
            if (editing && !selectedEntities.empty()) {
                std::vector<int> roots;
                for (int id : selectedEntities) {
                    const Entity* e = edit.get(id); if (!e) continue;
                    bool nested = false; int parent = e->parent;
                    while (parent >= 0) {
                        if (selectedEntities.count(parent)) { nested = true; break; }
                        const Entity* p = edit.get(parent); if (!p) break; parent = p->parent;
                    }
                    if (!nested) roots.push_back(id);
                }
                if (!roots.empty()) {
                    glm::vec3 pivot(0.f);
                    for (int id : roots) pivot += glm::vec3(edit.worldNoAlloc(*edit.get(id))[3]);
                    pivot /= (float)roots.size();
                    glm::vec4 clip = proj3 * view3 * glm::vec4(pivot, 1.f);
                    if (clip.w > 1e-5f) {
                        glm::vec3 ndc = glm::vec3(clip) / clip.w;
                        if (ndc.z >= -1.f && ndc.z <= 1.f) {
                            ImVec2 center((ndc.x * 0.5f + 0.5f) * io.DisplaySize.x,
                                          (1.f - (ndc.y * 0.5f + 0.5f)) * io.DisplaySize.y);
                            float depth = glm::length(pivot - eye);
                            float worldLen = (2.f * depth * std::tan(glm::radians(35.f)) / std::max(io.DisplaySize.y,1.f)) * 86.f;
                            const glm::vec3 axes[3] = {{1,0,0},{0,1,0},{0,0,1}};
                            const ImU32 colors[3] = {IM_COL32(235,75,65,255), IM_COL32(80,220,105,255), IM_COL32(75,145,255,255)};
                            ImDrawList* fg = ImGui::GetForegroundDrawList();
                            if (gizmoMode == GizmoMode::Rotate) {
                                for (int a=0;a<3;a++) {
                                    const float radius = 38.f + 13.f*a;
                                    fg->AddCircle(center, radius, colors[a],
                                        64, gizmoDragging && gizmoDragAxis==a ? 4.f : 2.f);
                                }
                            } else {
                                for (int a=0;a<3;a++) {
                                    glm::vec4 ep = proj3 * view3 * glm::vec4(pivot + axes[a]*worldLen, 1.f);
                                    if (ep.w <= 1e-5f) continue;
                                    glm::vec3 en = glm::vec3(ep) / ep.w;
                                    ImVec2 end((en.x*0.5f+0.5f)*io.DisplaySize.x, (1.f-(en.y*0.5f+0.5f))*io.DisplaySize.y);
                                    fg->AddLine(center, end, colors[a], gizmoDragging && gizmoDragAxis==a ? 5.f : 3.f);
                                    if (gizmoMode == GizmoMode::Scale)
                                        fg->AddRectFilled(ImVec2(end.x-5,end.y-5), ImVec2(end.x+5,end.y+5), colors[a]);
                                    else fg->AddCircleFilled(end, 5.f, colors[a]);
                                }
                            }
                            fg->AddCircleFilled(center, 4.f, IM_COL32(255,255,255,230));
                        }
                    }
                }
            }
            // Keep polygon selection tied to the active object and paint mode.
            if (!polygonPaintMode) {
                selectedSurfaceEntity = selectedSurfaceId = -1; selectedSurfaces.clear();
            } else {
                for (auto it = selectedSurfaces.begin(); it != selectedSurfaces.end();) {
                    if (!edit.get(it->first) || it->second.empty()) it = selectedSurfaces.erase(it); else ++it;
                }
                auto active = selectedSurfaces.find(selectedSurfaceEntity);
                if (active == selectedSurfaces.end() || active->second.count(selectedSurfaceId) == 0) {
                    if (active != selectedSurfaces.end() && !active->second.empty()) selectedSurfaceId = *active->second.begin();
                    else if (!selectedSurfaces.empty()) { selectedSurfaceEntity = selectedSurfaces.begin()->first; selectedSurfaceId = *selectedSurfaces.begin()->second.begin(); }
                    else selectedSurfaceEntity = selectedSurfaceId = -1;
                }
            }
            ImGui::Render(); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        } else { ImGui::Render(); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); }

        // ----- отложенные операции редактора -----
        if (doBuild) { saveAll(); std::string msg; bool ok = packer::buildGame(proj, vfs::selfPath(), "build_out", msg); buildMsg = (ok ? "" : "ERROR: ") + msg; }
        if (!toNew.empty()) {
            for (auto& c : toNew) if (c == ' ') c = '_';
            std::string path = "scenes/" + toNew + (toNew.size() > 6 && toNew.substr(toNew.size() - 6) == ".scene" ? "" : ".scene");
            if (!fs::exists(path)) blankScene().save(path);
            toOpen = path;
        }
        if (!toOpen.empty() && toOpen != curPath) openScene(toOpen);
        else if (!toOpen.empty()) refresh();
        if (editing && glfwGetTime() - history.lastProbe >= 0.10) captureHistory();
        glfwSwapBuffers(win);
    }
    if (playing && netMode != 2 && sim) sim->saveCurrentScene();
    nhost.close(); ncl.close();
    ImGui_ImplOpenGL3_Shutdown(); ImGui_ImplGlfw_Shutdown(); ImGui::DestroyContext();
    uiRuntime.clear();
    uiRenderer.shutdown();
    R.shutdown();
    audio.shutdown();
    glfwTerminate(); return 0;
}
