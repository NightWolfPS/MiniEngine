#pragma once

#include "Scene.hpp"
#include "Mesh.hpp"
#include "Rooms.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/PhysicsMaterialSimple.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>

#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/euler_angles.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <thread>

// MiniEngine <-> Jolt adapter. Entity positions are body-center positions in world units.
class PhysicsWorld {
    static constexpr JPH::ObjectLayer LAYER_STATIC = 0;
    static constexpr JPH::ObjectLayer LAYER_MOVING = 1;
    static constexpr JPH::uint MAX_BODIES = 65536;

    class Layers final : public JPH::BroadPhaseLayerInterface,
                         public JPH::ObjectVsBroadPhaseLayerFilter,
                         public JPH::ObjectLayerPairFilter {
    public:
        JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
        JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
            return JPH::BroadPhaseLayer(layer == LAYER_MOVING ? 1 : 0);
        }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
            return layer == JPH::BroadPhaseLayer(0) ? "STATIC" : "MOVING";
        }
#endif
        bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad) const override {
            if (layer == LAYER_STATIC) return broad == JPH::BroadPhaseLayer(1);
            return true;
        }
        bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
            return a == LAYER_MOVING || b == LAYER_MOVING;
        }
    };

    struct Runtime {
        Runtime() {
            JPH::RegisterDefaultAllocator();
            JPH::Factory::sInstance = new JPH::Factory();
            JPH::RegisterTypes();
        }
        ~Runtime() {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    };

    static Runtime& runtime() {
        static Runtime instance;
        return instance;
    }

    Scene& scene;
    Layers layers;
    std::unique_ptr<JPH::PhysicsSystem> system;
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobs;
    std::unordered_map<int, JPH::BodyID> bodies;
    std::unordered_map<int, std::unique_ptr<JPH::CharacterVirtual>> characters;
    std::unordered_map<int, glm::vec3> lastPosition;
    std::unordered_map<int, glm::vec3> lastRotation;
    std::unordered_map<int, glm::vec3> lastScale;
    std::unordered_map<int, glm::vec3> lastVelocity;
    std::unordered_map<int, float> lastMass;
    std::unordered_map<int, bool> lastLockRot;
    std::unordered_map<int, uint64_t> lastShapeKey;
    std::unordered_map<int, JPH::BodyID> roomBodies;
    std::unordered_map<const JPH::PhysicsMaterial*, float> surfaceFrictionByMaterial;
    std::unordered_map<int, uint64_t> roomBodyHashes;
    uint64_t roomVersion = 0;
    std::chrono::steady_clock::time_point lastRoomRebuild{};
    bool ready = false;

    static JPH::Vec3 jvec(glm::vec3 v) { return {v.x, v.y, v.z}; }
    static glm::vec3 gvec(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
    static JPH::RVec3 jrvec(glm::vec3 v) { return {v.x, v.y, v.z}; }

    static uint64_t shapeKey(const Entity& e) {
        uint64_t h = std::hash<std::string>{}(e.mesh);
        auto mix = [&h](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        mix(static_cast<uint64_t>(e.sides));
        mix(static_cast<uint64_t>(e.rings));
        mix(std::hash<float>{}(e.inner));
        mix(static_cast<uint64_t>(e.smooth));
        mix(static_cast<uint64_t>(e.stairSteps));
        mix(std::hash<float>{}(e.stairStepHeight));
        mix(static_cast<uint64_t>(e.stairRamp));
        mix(static_cast<uint64_t>(e.stairSlantedUnderside));
        mix(static_cast<uint64_t>(e.surfaceProperties.size()));
        for (const SurfaceProperties& properties : e.surfaceProperties)
            mix(std::hash<float>{}(properties.friction));
        for (float value : e.geometry) mix(std::hash<float>{}(value));
        return h;
    }

    static JPH::Quat rotation(const Entity& e) {
        if (e.lockrot) return JPH::Quat::sIdentity();
        glm::quat q = glm::quat_cast(Scene::rotMat(e));
        return JPH::Quat(q.x, q.y, q.z, q.w);
    }

    static glm::vec3 euler(const JPH::Quat& q) {
        glm::mat4 m = glm::mat4_cast(glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()));
        float yaw = 0.f, pitch = 0.f, roll = 0.f;
        glm::extractEulerAngleYXZ(m, yaw, pitch, roll);
        return glm::degrees(glm::vec3(pitch, yaw, roll));
    }

    JPH::RefConst<JPH::Shape> makeShape(const Entity& e, bool forceStatic = false) {
        const glm::vec3 scale = glm::max(glm::abs(e.scale), glm::vec3(1e-3f));
        if (e.mesh == "sphere" && (!forceStatic || e.surfaceProperties.empty())) {
            JPH::SphereShapeSettings settings(0.5f * std::max(scale.x, std::max(scale.y, scale.z)));
            auto result = settings.Create();
            if (result.HasError()) return nullptr;
            return result.Get();
        }
        if (e.mesh == "none" || (e.mesh == "cube" && (!forceStatic || e.surfaceProperties.empty()))) {
            const float convexRadius = std::min(0.02f, 0.49f * std::min(scale.x, std::min(scale.y, scale.z)));
            JPH::BoxShapeSettings settings(jvec(scale * 0.5f), convexRadius);
            auto result = settings.Create();
            if (result.HasError()) return nullptr;
            return result.Get();
        }

        const MeshData& mesh = getMesh(e);
        if (forceStatic) {
            JPH::VertexList vertices;
            JPH::IndexedTriangleList triangles;
            JPH::PhysicsMaterialList materials;
            vertices.reserve(mesh.v.size() / 8);
            triangles.reserve(mesh.v.size() / 24);

            // Jolt limits a mesh to 32 material slots. Keep exact friction values
            // for the first 31 distinct surface coefficients; additional values use
            // the nearest existing coefficient instead of creating an invalid mesh.
            materials.push_back(JPH::PhysicsMaterial::sDefault);
            std::vector<float> materialFrictions{1.f};

            for (size_t i = 0, triangle = 0; i + 23 < mesh.v.size(); i += 24, ++triangle) {
                const JPH::uint base = static_cast<JPH::uint>(vertices.size());
                for (int k = 0; k < 3; ++k) {
                    const size_t p = i + static_cast<size_t>(k) * 8;
                    vertices.emplace_back(mesh.v[p] * scale.x, mesh.v[p + 1] * scale.y, mesh.v[p + 2] * scale.z);
                }
                float friction = 1.f;
                if (triangle < mesh.triangleSurface.size()) {
                    const int surfaceId = mesh.triangleSurface[triangle];
                    if (surfaceId >= 0 && static_cast<size_t>(surfaceId) < e.surfaceProperties.size())
                        friction = std::clamp(e.surfaceProperties[static_cast<size_t>(surfaceId)].friction, 0.f, 2.f);
                }

                JPH::uint materialIndex = 0;
                float closestDifference = std::abs(materialFrictions[0] - friction);
                for (JPH::uint index = 1; index < materialFrictions.size(); ++index) {
                    const float difference = std::abs(materialFrictions[index] - friction);
                    if (difference < closestDifference) {
                        closestDifference = difference;
                        materialIndex = index;
                    }
                }
                if (closestDifference > 1e-5f && materials.size() < 32) {
                    const std::string materialName = "surface_friction_" + std::to_string(materialFrictions.size());
                    JPH::Ref<JPH::PhysicsMaterialSimple> material =
                        new JPH::PhysicsMaterialSimple(materialName, JPH::Color::sGrey);
                    surfaceFrictionByMaterial[material.GetPtr()] = friction;
                    materials.push_back(JPH::PhysicsMaterialRefC(material.GetPtr()));
                    materialFrictions.push_back(friction);
                    materialIndex = static_cast<JPH::uint>(materials.size() - 1);
                }
                triangles.emplace_back(base, base + 1, base + 2, materialIndex);
            }
            if (triangles.empty()) return nullptr;
            JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles), std::move(materials));
            auto result = settings.Create();
            if (result.HasError()) return nullptr;
            return result.Get();
        }

        JPH::Array<JPH::Vec3> points;
        points.reserve(mesh.v.size() / 8);
        for (size_t i = 0; i + 7 < mesh.v.size(); i += 8)
            points.emplace_back(mesh.v[i] * scale.x, mesh.v[i + 1] * scale.y, mesh.v[i + 2] * scale.z);
        if (points.size() < 4) {
            const float convexRadius = std::min(0.02f, 0.49f * std::min(scale.x, std::min(scale.y, scale.z)));
            JPH::BoxShapeSettings settings(jvec(scale * 0.5f), convexRadius);
            auto result = settings.Create();
            if (result.HasError()) return nullptr;
            return result.Get();
        }
        JPH::ConvexHullShapeSettings settings(points, 0.02f);
        auto result = settings.Create();
        if (result.HasError()) return nullptr;
        return result.Get();
    }

    void destroyBody(int id) {
        // CharacterVirtual owns its optional inner body and removes/destroys it in its destructor.
        auto characterIt = characters.find(id);
        if (characterIt != characters.end()) {
            characters.erase(characterIt);
            bodies.erase(id);
        }

        auto it = bodies.find(id);
        if (it != bodies.end() && system) {
            JPH::BodyInterface& bi = system->GetBodyInterface();
            bi.RemoveBody(it->second);
            bi.DestroyBody(it->second);
            bodies.erase(it);
        }
        lastPosition.erase(id);
        lastRotation.erase(id);
        lastScale.erase(id);
        lastVelocity.erase(id);
        lastMass.erase(id);
        lastLockRot.erase(id);
        lastShapeKey.erase(id);
    }

    bool createBody(Entity& e) {
        if (!ready) return false;
        destroyBody(e.id);
        if (!e.body || e.parent >= 0 || e.room || e.type == "light") return false;
        const bool dynamic = e.dynamic && e.mesh != "stairs"; // лестницы используют статический triangle mesh collider
        const bool virtualPlayer = dynamic && e.owner >= 0 && e.playerCapsule;
        JPH::RefConst<JPH::Shape> shape;
        if (virtualPlayer) {
            const float radius = std::clamp(0.5f * std::min(std::abs(e.scale.x), std::abs(e.scale.z)), 0.05f, 2.f);
            const float halfCylinder = std::max(0.02f, 0.5f * std::abs(e.scale.y) - radius);
            JPH::CapsuleShapeSettings capsule(halfCylinder, radius);
            auto result = capsule.Create();
            if (!result.HasError()) shape = result.Get();
        } else if (e.mesh != "none") {
            shape = makeShape(e, !dynamic);
        }
        if (!shape) return false;

        // Player-owned dynamic entities use Jolt's virtual character controller.
        // It performs swept collision resolution/sliding and pushes dynamic bodies
        // through contact impulses instead of behaving like a very heavy rigid body.
        if (virtualPlayer) {
            JPH::CharacterVirtualSettings characterSettings;
            characterSettings.mShape = shape;
            characterSettings.mInnerBodyShape = shape; // keeps raycasts and trigger queries aware of the player
            characterSettings.mInnerBodyLayer = LAYER_MOVING;
            characterSettings.mMass = std::clamp(e.mass, 1.f, 5.f);
            characterSettings.mMaxStrength = 100.f;
            characterSettings.mMaxSlopeAngle = JPH::DegreesToRadians(50.f);
            characterSettings.mEnhancedInternalEdgeRemoval = true;
            characterSettings.mPredictiveContactDistance = 0.12f;
            characterSettings.mCharacterPadding = 0.02f;

            const JPH::uint64 userData = static_cast<JPH::uint64>(static_cast<uint32_t>(e.id)) + 1;
            auto character = std::make_unique<JPH::CharacterVirtual>(
                &characterSettings, jrvec(e.pos), rotation(e), userData, system.get());
            const JPH::BodyID innerBody = character->GetInnerBodyID();
            if (innerBody.IsInvalid()) return false;
            // The proxy is query-visible (raycasts/triggers) but must not apply a second
            // rigid-body push; CharacterVirtual handles dynamic-body impulses itself.
            system->GetBodyInterface().SetIsSensor(innerBody, true);

            bodies[e.id] = innerBody;
            characters[e.id] = std::move(character);
            lastPosition[e.id] = e.pos;
            lastRotation[e.id] = e.rot;
            lastScale[e.id] = e.scale;
            lastVelocity[e.id] = e.vel;
            lastMass[e.id] = e.mass;
            lastLockRot[e.id] = e.lockrot;
            lastShapeKey[e.id] = shapeKey(e);
            return true;
        }

        JPH::BodyCreationSettings settings(shape.GetPtr(), jrvec(e.pos), rotation(e),
            dynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
            dynamic ? LAYER_MOVING : LAYER_STATIC);
        settings.mUserData = static_cast<JPH::uint64>(static_cast<uint32_t>(e.id)) + 1;
        settings.mFriction = 0.65f;
        settings.mRestitution = 0.05f;
        settings.mEnhancedInternalEdgeRemoval = true;
        if (dynamic) {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = std::clamp(
                std::isfinite(e.mass) ? e.mass : 1.f, 1e-4f, 1e6f);
            settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
            settings.mLinearDamping = 0.02f;
            settings.mAngularDamping = 0.08f;
            if (e.lockrot)
                settings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX |
                    JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
        }

        JPH::BodyID id = system->GetBodyInterface().CreateAndAddBody(
            settings, dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        if (id.IsInvalid()) return false;
        bodies[e.id] = id;
        lastPosition[e.id] = e.pos;
        lastRotation[e.id] = e.rot;
        lastScale[e.id] = e.scale;
        lastVelocity[e.id] = e.vel;
        lastMass[e.id] = e.mass;
        lastLockRot[e.id] = e.lockrot;
        lastShapeKey[e.id] = shapeKey(e);
        if (dynamic) system->GetBodyInterface().SetLinearVelocity(id, jvec(e.vel));
        return true;
    }

    void rebuildRooms(bool force = false) {
        auto& bi = system->GetBodyInterface();
        auto clearRoomBodies = [&]() {
            for (auto& [entityId, bodyId] : roomBodies) {
                bi.RemoveBody(bodyId);
                bi.DestroyBody(bodyId);
            }
            roomBodies.clear();
            roomBodyHashes.clear();
        };
        if (!ready || !scene.rooms) {
            clearRoomBodies();
            roomVersion = 0;
            return;
        }
        if (roomVersion == scene.rooms->version) return;
        const auto now = std::chrono::steady_clock::now();
        // Визуальная геометрия обновляется каждый кадр, но статические Jolt mesh
        // коллайдеры не нужно пересоздавать с той же частотой во время drag/resize.
        if (!force && lastRoomRebuild.time_since_epoch().count() &&
            now - lastRoomRebuild < std::chrono::milliseconds(100))
            return;

        std::unordered_map<int, std::vector<const RoomTri*>> byEntity;
        for (const RoomTri& tri : scene.rooms->tris)
            byEntity[tri.ent].push_back(&tri);

        for (auto it = roomBodies.begin(); it != roomBodies.end();) {
            if (byEntity.find(it->first) == byEntity.end()) {
                bi.RemoveBody(it->second);
                bi.DestroyBody(it->second);
                roomBodyHashes.erase(it->first);
                it = roomBodies.erase(it);
            } else {
                ++it;
            }
        }

        for (const auto& [entityId, roomTris] : byEntity) {
            uint64_t hash = 1469598103934665603ull;
            auto mix = [&](const void* data, size_t size) {
                const auto* bytes = static_cast<const unsigned char*>(data);
                for (size_t i = 0; i < size; ++i) {
                    hash ^= bytes[i];
                    hash *= 1099511628211ull;
                }
            };
            for (const RoomTri* tri : roomTris)
                for (int k = 0; k < 3; ++k)
                    mix(&tri->p[k], sizeof(tri->p[k]));

            auto existing = roomBodies.find(entityId);
            auto oldHash = roomBodyHashes.find(entityId);
            if (existing != roomBodies.end() &&
                oldHash != roomBodyHashes.end() &&
                oldHash->second == hash)
                continue;

            if (existing != roomBodies.end()) {
                bi.RemoveBody(existing->second);
                bi.DestroyBody(existing->second);
                roomBodies.erase(existing);
                roomBodyHashes.erase(entityId);
            }

            JPH::VertexList vertices;
            JPH::IndexedTriangleList triangles;
            vertices.reserve(roomTris.size() * 3);
            triangles.reserve(roomTris.size());
            for (const RoomTri* tri : roomTris) {
                const JPH::uint base = static_cast<JPH::uint>(vertices.size());
                for (int k = 0; k < 3; ++k) {
                    const glm::vec3& p = tri->p[k];
                    vertices.emplace_back(p.x, p.y, p.z);
                }
                triangles.emplace_back(base, base + 1, base + 2);
            }
            if (triangles.empty()) continue;

            JPH::MeshShapeSettings shapeSettings(std::move(vertices), std::move(triangles));
            auto shape = shapeSettings.Create();
            if (shape.HasError()) continue;
            JPH::BodyCreationSettings settings(shape.Get(), JPH::RVec3::sZero(),
                JPH::Quat::sIdentity(), JPH::EMotionType::Static, LAYER_STATIC);
            settings.mUserData = static_cast<JPH::uint64>(static_cast<uint32_t>(entityId)) + 1;
            settings.mFriction = 0.8f;
            settings.mRestitution = 0.0f;
            settings.mEnhancedInternalEdgeRemoval = true;
            JPH::BodyID bodyId = bi.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
            if (!bodyId.IsInvalid()) {
                roomBodies.emplace(entityId, bodyId);
                roomBodyHashes.emplace(entityId, hash);
            }
        }
        roomVersion = scene.rooms->version;
        lastRoomRebuild = now;
    }

public:
    explicit PhysicsWorld(Scene& s) : scene(s) { (void)runtime(); init(); }
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    ~PhysicsWorld() { shutdown(); }

    bool init() {
        if (ready) return true;
        (void)runtime();
        system = std::make_unique<JPH::PhysicsSystem>();
        system->Init(MAX_BODIES, 0, 65536, 16384, layers, layers, layers);
        system->SetGravity(JPH::Vec3(0, -20.f, 0));
        tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);
        jobs = std::make_unique<JPH::JobSystemThreadPool>(
            JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
            std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1));
        ready = true;
        ensureRooms(scene);
        syncBodies(true);
        rebuildRooms(true);
        return true;
    }

    void shutdown() {
        if (!ready) return;
        auto& bi = system->GetBodyInterface();
        for (auto& [entityId, bodyId] : bodies) {
            if (characters.count(entityId)) continue; // owned by CharacterVirtual
            bi.RemoveBody(bodyId);
            bi.DestroyBody(bodyId);
        }
        characters.clear(); // destroys each virtual character's inner body
        bodies.clear(); lastPosition.clear(); lastRotation.clear(); lastScale.clear(); lastVelocity.clear(); lastMass.clear(); lastLockRot.clear(); lastShapeKey.clear();
        for (auto& [entityId, bodyId] : roomBodies) {
            bi.RemoveBody(bodyId); bi.DestroyBody(bodyId);
        }
        roomBodies.clear();
        roomBodyHashes.clear();
        roomVersion = 0;
        lastRoomRebuild = {};
        jobs.reset(); tempAllocator.reset(); system.reset();
        ready = false;
    }

    void removeEntity(int id) {
        destroyBody(id);
        auto roomIt = roomBodies.find(id);
        if (roomIt != roomBodies.end()) {
            auto& bi = system->GetBodyInterface();
            bi.RemoveBody(roomIt->second);
            bi.DestroyBody(roomIt->second);
            roomBodies.erase(roomIt);
            roomBodyHashes.erase(id);
            roomVersion = 0;
        }
    }

    void setTransform(Entity& e) {
        auto it = bodies.find(e.id);
        if (it == bodies.end()) { if (e.body) createBody(e); return; }
        const bool changed = lastPosition[e.id] != e.pos ||
            lastRotation[e.id] != e.rot || lastScale[e.id] != e.scale;
        if (!changed) return;
        if (lastScale[e.id] != e.scale) { createBody(e); return; }

        auto characterIt = characters.find(e.id);
        if (characterIt != characters.end()) {
            characterIt->second->SetPosition(jrvec(e.pos));
            characterIt->second->SetRotation(rotation(e));
        } else {
            system->GetBodyInterface().SetPositionAndRotationWhenChanged(
                it->second, jrvec(e.pos), rotation(e),
                e.dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        }
        lastPosition[e.id] = e.pos;
        lastRotation[e.id] = e.rot;
    }

    void syncBodies(bool force = false) {
        if (!ready) return;
        if (force) {
            roomVersion = 0;
            lastRoomRebuild = {};
        }
        std::vector<int> remove;
        for (const auto& [id, bodyId] : bodies) {
            const Entity* e = scene.get(id);
            if (!e || !e->body || e->parent >= 0 || e->room || e->type == "light") remove.push_back(id);
        }
        for (int id : remove) destroyBody(id);

        for (auto& [id, e] : scene.ents) {
            if (!e.body || e.parent >= 0 || e.room || e.type == "light") continue;
            e.mass = std::clamp(std::isfinite(e.mass) ? e.mass : 1.f, 1e-4f, 1e6f);
            auto it = bodies.find(id);
            if (force || it == bodies.end()) { createBody(e); continue; }
            const bool wantsCharacter = e.dynamic && e.owner >= 0;
            const bool isCharacter = characters.count(id) != 0;
            bool changedShape = lastScale[id] != e.scale ||
                lastMass[id] != e.mass || lastLockRot[id] != e.lockrot || lastShapeKey[id] != shapeKey(e) ||
                (wantsCharacter != isCharacter);
            if (!isCharacter)
                changedShape = changedShape ||
                    (e.dynamic != (system->GetBodyInterface().GetMotionType(it->second) == JPH::EMotionType::Dynamic));
            if (changedShape) { createBody(e); continue; }

            if (!e.dynamic) {
                setTransform(e);
            } else {
                if (lastPosition[id] != e.pos || lastRotation[id] != e.rot) {
                    // Script-authored transform wins when it differs from the last physics result.
                    setTransform(e);
                }
                if (lastVelocity[id] != e.vel) {
                    auto characterIt = characters.find(id);
                    if (characterIt != characters.end())
                        characterIt->second->SetLinearVelocity(jvec(e.vel));
                    else
                        system->GetBodyInterface().SetLinearVelocity(it->second, jvec(e.vel));
                    lastVelocity[id] = e.vel;
                }
            }
        }
    }

    void step(float dt) {
        if (!ready || !std::isfinite(dt) || dt <= 0.f) return;
        ensureRooms(scene, true);
        syncBodies();
        rebuildRooms();
        const float stepDt = std::clamp(dt, 1.f / 1000.f, 1.f / 15.f);
        system->Update(stepDt, 1, tempAllocator.get(), jobs.get());
        auto& bi = system->GetBodyInterface();

        // Virtual characters are updated after rigid bodies so they can push dynamic
        // objects using contact impulses while retaining deterministic character motion.
        const JPH::Vec3 gravity(0.f, -20.f, 0.f);
        const auto broadPhaseFilter = system->GetDefaultBroadPhaseLayerFilter(LAYER_MOVING);
        const auto objectLayerFilter = system->GetDefaultLayerFilter(LAYER_MOVING);
        const JPH::BodyFilter bodyFilter;
        const JPH::ShapeFilter shapeFilter;
        JPH::CharacterVirtual::ExtendedUpdateSettings characterUpdateSettings;
        // Enable Jolt's built-in stair traversal. WalkStairs only activates when
        // the character is moving into a steep contact and can find walkable ground
        // after stepping forward; the bounded rise prevents climbing tall walls.
        characterUpdateSettings.mWalkStairsStepUp = JPH::Vec3(0.f, 0.35f, 0.f);
        for (auto& [id, character] : characters) {
            Entity* e = scene.get(id);
            if (!e || !e->dynamic) continue;

            glm::vec3 velocity = e->vel;
            // IsSupported() is also true for OnSteepGround (including vertical walls).
            // Only walkable ground may cancel gravity and provide platform velocity.
            const bool onWalkableGround =
                character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
            if (onWalkableGround && velocity.y <= 0.f) {
                const glm::vec3 groundVelocity = gvec(character->GetGroundVelocity());
                velocity += groundVelocity;
                velocity.y = groundVelocity.y;
            } else {
                velocity.y += gravity.GetY() * stepDt;
            }

            // Remove the part of the desired velocity that pushes into steep walls.
            // This preserves gravity and tangential movement while preventing wall adhesion.
            velocity = gvec(character->CancelVelocityTowardsSteepSlopes(jvec(velocity)));
            character->SetLinearVelocity(jvec(velocity));
            character->ExtendedUpdate(stepDt, gravity, characterUpdateSettings,
                broadPhaseFilter, objectLayerFilter, bodyFilter, shapeFilter, *tempAllocator);

            const JPH::RVec3 p = character->GetPosition();
            e->pos = glm::vec3(static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ()));
            e->vel = gvec(character->GetLinearVelocity());
            // Steep walls are contacts, not walkable support: keep gravity active there.
            e->grounded = character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;

            lastPosition[id] = e->pos;
            lastRotation[id] = e->rot;
            lastScale[id] = e->scale;
            lastVelocity[id] = e->vel;
            lastMass[id] = e->mass;
            lastLockRot[id] = e->lockrot;
            lastShapeKey[id] = shapeKey(*e);
        }

        for (auto& [id, bodyId] : bodies) {
            if (characters.count(id)) continue;
            Entity* e = scene.get(id);
            if (!e || !e->dynamic) continue;
            JPH::RVec3 p; JPH::Quat q;
            bi.GetPositionAndRotation(bodyId, p, q);
            e->pos = glm::vec3(static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ()));
            if (!e->lockrot) e->rot = euler(q);
            e->vel = gvec(bi.GetLinearVelocity(bodyId));
            float groundDistance = 0.f;
            const float supportHalfHeight = e->mesh == "sphere"
                ? 0.5f * std::max(std::abs(e->scale.x), std::max(std::abs(e->scale.y), std::abs(e->scale.z)))
                : 0.5f * std::abs(e->scale.y);
            e->grounded = raycast(e->pos, glm::vec3(0.f, -1.f, 0.f),
                std::max(0.2f, supportHalfHeight + 0.12f), id, groundDistance) >= 0;
            lastPosition[id] = e->pos;
            lastRotation[id] = e->rot;
            lastScale[id] = e->scale;
            lastVelocity[id] = e->vel;
            lastMass[id] = e->mass;
            lastLockRot[id] = e->lockrot;
            lastShapeKey[id] = shapeKey(*e);
        }
    }

    bool overlapsBox(glm::vec3 center, glm::vec3 halfExtents, glm::vec3 rotationEuler,
                     int ignoreEntity, int targetEntity) const {
        if (!ready) return false;
        JPH::BoxShape shape(jvec(glm::max(halfExtents, glm::vec3(1e-3f))), 0.f);
        glm::mat4 m(1.f);
        m = glm::rotate(m, glm::radians(rotationEuler.y), {0, 1, 0});
        m = glm::rotate(m, glm::radians(rotationEuler.x), {1, 0, 0});
        m = glm::rotate(m, glm::radians(rotationEuler.z), {0, 0, 1});
        glm::quat q = glm::quat_cast(glm::mat3(m));
        JPH::Quat jq(q.x, q.y, q.z, q.w);
        JPH::RMat44 transform = JPH::RMat44::sRotationTranslation(jq, jrvec(center));
        JPH::CollideShapeSettings settings;
        settings.mMaxSeparationDistance = 0.f;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        system->GetNarrowPhaseQuery().CollideShape(&shape, JPH::Vec3::sReplicate(1.f),
            transform, settings, jrvec(center), collector);
        for (const auto& hit : collector.mHits) {
            const JPH::uint64 data = system->GetBodyInterface().GetUserData(hit.mBodyID2);
            if (data == 0) continue;
            const int id = static_cast<int>(static_cast<uint32_t>(data - 1));
            if (id != ignoreEntity && id == targetEntity) return true;
        }
        return false;
    }

    float surfaceFriction(int characterId) const {
        auto it = characters.find(characterId);
        if (it == characters.end() || !it->second ||
            it->second->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround)
            return 1.f;
        const JPH::PhysicsMaterial* material = it->second->GetGroundMaterial();
        auto friction = surfaceFrictionByMaterial.find(material);
        return friction == surfaceFrictionByMaterial.end() ? 1.f : friction->second;
    }

    int raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance,
                int ignoreEntity, float& distanceOut) const {
        if (!ready) return -1;
        JPH::RRayCast ray(jrvec(origin), jvec(direction * maxDistance));
        JPH::RayCastResult hit;
        class IgnoreFilter final : public JPH::BodyFilter {
            const JPH::BodyID* ignored;
        public:
            explicit IgnoreFilter(const JPH::BodyID* id) : ignored(id) {}
            bool ShouldCollide(const JPH::BodyID& id) const override { return !ignored || id != *ignored; }
        };
        const JPH::BodyID* ignored = nullptr;
        auto ignoredIt = bodies.find(ignoreEntity);
        if (ignoreEntity >= 0 && ignoredIt != bodies.end()) ignored = &ignoredIt->second;
        auto ignoredRoomIt = roomBodies.find(ignoreEntity);
        if (!ignored && ignoreEntity >= 0 && ignoredRoomIt != roomBodies.end()) ignored = &ignoredRoomIt->second;
        IgnoreFilter filter(ignored);
        if (!system->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, filter)) return -1;
        const JPH::uint64 data = system->GetBodyInterface().GetUserData(hit.mBodyID);
        if (data == 0) return -1;
        distanceOut = hit.mFraction * maxDistance;
        return static_cast<int>(static_cast<uint32_t>(data - 1));
    }
};

// Compatibility wrapper retained while Sim and editor migrate to PhysicsWorld.
struct Physics {
    Scene& s;
    PhysicsWorld world;
    explicit Physics(Scene& scene) : s(scene), world(scene) {}
    void step(float dt) { world.step(dt); }
    void removeEntity(int id) { world.removeEntity(id); }
    void sync(bool force = false) { world.syncBodies(force); }
    bool overlapsBox(glm::vec3 c, glm::vec3 h, glm::vec3 r, int ignore, int target) const {
        return world.overlapsBox(c, h, r, ignore, target);
    }
    float surfaceFriction(int id) const { return world.surfaceFriction(id); }
    int raycast(glm::vec3 o, glm::vec3 d, float maxd, int ignore, float& t) {
        return world.raycast(o, d, maxd, ignore, t);
    }
};
