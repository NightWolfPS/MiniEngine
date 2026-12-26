#pragma once
extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}
#include "Physics.hpp"
#include "Csg.hpp"
#include "Vfs.hpp"
#include "Audio.hpp"
#include <unordered_set>
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

// Симуляция игры: сцена + физика + Lua + триггеры. Используется и в одиночной игре, и на сервере.
struct Sim {
    AudioSystem* audio = nullptr; // Null on dedicated servers.
    Scene scene; Physics phys{scene};
    lua_State* L = nullptr;
    std::unordered_map<int, Input> inputs;   // ввод по id игрока
    std::unordered_map<int, int> envs;       // entity id -> ссылка на Lua-окружение скрипта
    std::unordered_map<int, uint64_t> audioSourceVoices; // entity id -> managed spatial voice
    glm::vec3 audioListenerPosition{0.f};
    std::unordered_set<int> audioSourceStarted;          // prevents one-shot sources from auto-restarting
    std::vector<uint64_t> sceneAudioVoices;               // music and non-spatial ambience for the active scene
    std::string currentMusicState;
    uint64_t currentMusicVoice = 0;
    uint64_t legacyMusicVoice = 0;
    size_t currentMusicTrack = 0;
    std::unordered_map<uint64_t, uint64_t> triggerAudioVoices;
    std::unordered_set<int> triggerAudioFired;
    struct PendingAudioTrigger { uint64_t key = 0; int triggerId = -1, bodyId = -1; float remaining = 0.f; };
    std::vector<PendingAudioTrigger> pendingAudioTriggers;
    std::unordered_set<int> started;
    std::unordered_set<uint64_t> inside;     // пары (триггер, тело), которые уже внутри зоны
    std::unordered_map<int, int> rejoined;   // pid -> новый entity id после смены сцены
    std::string pendingScene; bool sceneChanged = false;
    std::string scenePath;
    bool persistentStateEnabled = false; // Disabled for editor playtests; enabled by standalone game sessions.
    std::string runtimeStateScope = "world"; // Dedicated servers use a separate persistence namespace.
    enum class SceneLoadPhase { Idle, Saving, Reading, Geometry, Resources, Physics, Activating, Complete, Failed };
    SceneLoadPhase sceneLoadPhase = SceneLoadPhase::Idle;
    bool initialSceneLoad = false; // Initial launch from the main menu; skips saving/fading an old scene.
    std::string loadingScenePath, sceneLoadError;
    std::unique_ptr<Scene> stagedScene;
    std::vector<int> stagedPlayerIds;
    RoomBuildJob roomBuildJob;
    float sceneLoadProgress = 0.f;
    int spawnIdx = 0; double time = 0;

    Sim() = default; Sim(const Sim&) = delete;
    ~Sim() { clearAudioSources(); if (L) lua_close(L); }

    void start();
    int join(int pid);
    void leave(int pid) {
        int ownedRoot = -1;
        for (const auto& [id, entity] : scene.ents) {
            if (entity.owner == pid && entity.parent < 0) { ownedRoot = id; break; }
        }
        if (ownedRoot >= 0) removeEntity(ownedRoot);
        inputs.erase(pid);
        rejoined.erase(pid);
    }
    void update(float dt);
    void updateAudioSources();
    void updateAcousticZones();
    void setAudioListenerPosition(const glm::vec3& position) { audioListenerPosition = position; }
    void clearAudioSources();
    void startSceneAudio();
    void fadeOutSceneAudio(float durationSeconds);
    bool setMusicState(const std::string& name);
    void playMusicTrack(size_t index);
    void updateMusicPlaylist();
    void playTriggerAudio(int triggerId, int bodyId, uint64_t key);
    void updatePendingAudioTriggers(float dt);
    void playAudioSource(int id);
    void stopAudioSource(int id);
    void call(int id, const char* fn, float arg, bool hasArg);
    int envOf(Entity& e);
    void removeEntity(int id);
    void setScript(int id, const std::string& path);
    static uint64_t triggerKey(int triggerId, int bodyId) {
        return (uint64_t(uint32_t(triggerId)) << 32) | uint32_t(bodyId);
    }
    glm::vec3 nextSpawn();
    int nextSpawnId();
    void triggers();
    void fire(int tid, int bid);
    void switchScene(const std::string& path);
    void beginInitialSceneLoad(const std::string& path);
    void processSceneTransition();
    bool saveCurrentScene() const;
    bool isSceneLoading() const { return sceneLoadPhase != SceneLoadPhase::Idle && sceneLoadPhase != SceneLoadPhase::Failed; }
    bool needsSceneResourcePreparation() const { return sceneLoadPhase == SceneLoadPhase::Resources && stagedScene != nullptr; }
    Scene* getStagedScene() { return stagedScene.get(); }
    void completeSceneResourcePreparation() {
        if (sceneLoadPhase == SceneLoadPhase::Resources) {
            sceneLoadProgress = 0.7f;
            sceneLoadPhase = SceneLoadPhase::Physics;
        }
    }
    float getSceneLoadProgress() const { return sceneLoadProgress; }
    const std::string& getSceneLoadError() const { return sceneLoadError; }
    const char* getSceneLoadStage() const {
        switch (sceneLoadPhase) {
            case SceneLoadPhase::Saving: return "Saving current scene...";
            case SceneLoadPhase::Reading: return "Reading scene...";
            case SceneLoadPhase::Geometry: return "Preparing geometry...";
            case SceneLoadPhase::Resources: return "Loading materials and GPU resources...";
            case SceneLoadPhase::Physics: return "Building physics...";
            case SceneLoadPhase::Activating: return "Activating scene...";
            case SceneLoadPhase::Complete: return "Ready";
            case SceneLoadPhase::Failed: return "Scene loading failed";
            default: return "";
        }
    }
};

static Sim* S = nullptr;   // текущая симуляция для Lua-функций

// Загружает Lua-файл (с диска или из архива игры). Как luaL_loadfile: при ошибке кладёт сообщение на стек.
static int loadLuaFile(lua_State* L, const std::string& path) {
    std::string data;
    if (!vfs::read(path, data)) { lua_pushfstring(L, "cannot open %s", path.c_str()); return LUA_ERRFILE; }
    return luaL_loadbuffer(L, data.data(), data.size(), ("@" + path).c_str());
}

#define LF(n) static int n(lua_State* L)
static Entity* E_(lua_State* L, int i) { return S->scene.get((int)luaL_checkinteger(L, i)); }
static glm::vec3 V_(lua_State* L, int i) {
    glm::vec3 value{(float)luaL_checknumber(L, i),
                    (float)luaL_checknumber(L, i + 1),
                    (float)luaL_checknumber(L, i + 2)};
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
        luaL_error(L, "vector components must be finite numbers");
    return value;
}
static int pushV(lua_State* L, glm::vec3 v) { lua_pushnumber(L, v.x); lua_pushnumber(L, v.y); lua_pushnumber(L, v.z); return 3; }

LF(l_spawn)   { auto& e = S->scene.add(luaL_checkstring(L, 1)); defaultShape(e, luaL_checkstring(L, 2)); e.pos = V_(L, 3); lua_pushinteger(L, e.id); return 1; }   // mesh: cube | sphere | cone | torus | none

 // Build a closed CSG solid in the target object's local coordinates.
static bool makeEntitySolid(Scene& scene, const Entity& e, const glm::mat4& toTarget, csg::Solid& out) {
    if (e.type != "mesh" || e.room || e.mesh == "none") return false;
    const MeshData& mesh = getMesh(e);
    if (mesh.v.empty()) return false;
    const glm::mat4 transform = toTarget * scene.world(e) *
        glm::scale(glm::mat4(1.f), e.scale);
    for (int slot = 0; slot < 6; ++slot) {
        const size_t first = (size_t)mesh.first[slot] * 8;
        const size_t end = first + (size_t)mesh.count[slot] * 8;
        if (end > mesh.v.size()) return false;
        for (size_t i = first; i + 23 < end; i += 24) {
            csg::Poly poly;
            poly.tag = slot;
            for (int k = 0; k < 3; ++k) {
                const size_t p = i + (size_t)k * 8;
                const glm::vec4 point = transform * glm::vec4(
                    mesh.v[p], mesh.v[p + 1], mesh.v[p + 2], 1.f);
                csg::Vtx v;
                v.p = csg::V3(point.x, point.y, point.z);
                v.uv = csg::V2(mesh.v[p + 6], mesh.v[p + 7]);
                poly.v.push_back(v);
            }
            poly.makePlane();
            if (glm::length(poly.pn) > 0.5) out.push_back(std::move(poly));
        }
    }
    return !out.empty();
}

LF(l_subtract) {
    const int targetId = (int)luaL_checkinteger(L, 1);
    const int cutterId = (int)luaL_checkinteger(L, 2);
    const bool removeCutter = lua_toboolean(L, 3);
    if (targetId == cutterId)
        return luaL_error(L, "engine.subtract: target and cutter must be different objects");
    Entity* target = S->scene.get(targetId);
    Entity* cutter = S->scene.get(cutterId);
    if (!target || !cutter)
        return luaL_error(L, "engine.subtract: object not found");
    if (target->type != "mesh" || cutter->type != "mesh" ||
        target->room || cutter->room || target->mesh == "none" || cutter->mesh == "none")
        return luaL_error(L, "engine.subtract: both objects must be regular mesh objects");
    if (target->dynamic)
        return luaL_error(L, "engine.subtract: dynamic targets are not supported; make the target static first");

    const glm::mat4 targetTransform = S->scene.world(*target) *
        glm::scale(glm::mat4(1.f), target->scale);
    const float determinant = glm::determinant(targetTransform);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f)
        return luaL_error(L, "engine.subtract: target has a zero or invalid scale");
    const glm::mat4 toTarget = glm::inverse(targetTransform);
    const glm::mat4 cutterInTarget = toTarget * S->scene.world(*cutter) *
        glm::scale(glm::mat4(1.f), cutter->scale);
    const float cutterDeterminant = glm::determinant(cutterInTarget);
    if (!std::isfinite(cutterDeterminant) || cutterDeterminant < 1e-8f)
        return luaL_error(L, "engine.subtract: cutter has a zero, invalid, or mirrored transform");

    csg::Solid a, b;
    if (!makeEntitySolid(S->scene, *target, toTarget, a) ||
        !makeEntitySolid(S->scene, *cutter, toTarget, b))
        return luaL_error(L, "engine.subtract: failed to build input geometry");
    csg::Solid result = csg::subtract(a, b);

    std::array<std::vector<float>, 6> slots;
    for (const csg::Poly& poly : result) {
        if (poly.v.size() < 3) continue;
        const int slot = std::clamp(poly.tag, 0, 5);
        for (size_t k = 1; k + 1 < poly.v.size(); ++k) {
            const csg::Vtx* tri[3] = {&poly.v[0], &poly.v[k], &poly.v[k + 1]};
            for (const csg::Vtx* v : tri) {
                const glm::vec3 p((float)v->p.x, (float)v->p.y, (float)v->p.z);
                const glm::vec3 n((float)poly.pn.x, (float)poly.pn.y, (float)poly.pn.z);
                slots[slot].insert(slots[slot].end(), {
                    p.x, p.y, p.z, n.x, n.y, n.z,
                    (float)v->uv.x, (float)v->uv.y
                });
            }
        }
    }

    size_t vertexCount = 0;
    for (const auto& slot : slots) vertexCount += slot.size() / 8;
    if (vertexCount > 2000000u)
        return luaL_error(L, "engine.subtract: result is too complex (over 2 million vertices)");

    target->geometry.clear();
    target->geometry.reserve(vertexCount * 8);
    for (int slot = 0; slot < 6; ++slot) {
        target->geometryFirst[slot] = (int)(target->geometry.size() / 8);
        target->geometryCount[slot] = (int)(slots[slot].size() / 8);
        target->geometry.insert(target->geometry.end(), slots[slot].begin(), slots[slot].end());
    }
    target->mesh = target->geometry.empty() ? "none" : "custom";
    target->sides = 4;
    target->rings = 8;
    target->smooth = false;

    // Rebuild the static Jolt collider only because this explicit operation changed the mesh.
    S->phys.removeEntity(targetId);
    if (target->body) S->phys.sync(true);
    if (removeCutter) S->removeEntity(cutterId);
    lua_pushboolean(L, 1);
    return 1;
}

LF(l_set_shape) {   // id, sides, rings, inner, smooth — параметры формы (см. Entity)
    if (auto* e = E_(L, 1)) { e->sides = (int)luaL_optinteger(L, 2, e->sides); e->rings = (int)luaL_optinteger(L, 3, e->rings); e->inner = (float)luaL_optnumber(L, 4, e->inner); if (lua_gettop(L) >= 5) e->smooth = lua_toboolean(L, 5); }
    return 0;
}
LF(l_spawn_light) {   // x,y,z, r,g,b, intensity, range -> id
    auto& e = S->scene.add("Light"); e.type = "light"; e.mesh = "none"; e.pos = V_(L, 1); e.color = V_(L, 4);
    float intensity = (float)luaL_optnumber(L, 7, 1);
    float range = (float)luaL_optnumber(L, 8, 12);
    e.intensity = std::isfinite(intensity) ? std::clamp(intensity, 0.f, 100.f) : 1.f;
    e.range = std::isfinite(range) ? std::clamp(range, 0.1f, 10000.f) : 12.f;
    e.shadow = false;   // лампы из Lua (вспышки) без теней
    lua_pushinteger(L, e.id); return 1;
}
LF(l_set_room) { if (auto* e = E_(L, 1)) { e->room = lua_toboolean(L, 2); e->wall = (float)luaL_optnumber(L, 3, e->wall); if (e->room) e->body = true; } return 0; }   // id, вкл/выкл, толщина стены
LF(l_set_light) {
    if (auto* e = E_(L, 1)) {
        float intensity = (float)luaL_checknumber(L, 2);
        if (!std::isfinite(intensity)) return luaL_error(L, "light intensity must be finite");
        e->intensity = std::clamp(intensity, 0.f, 100.f);
        if (lua_gettop(L) >= 3) {
            float range = (float)luaL_checknumber(L, 3);
            if (!std::isfinite(range)) return luaL_error(L, "light range must be finite");
            e->range = std::clamp(range, 0.1f, 10000.f);
        }
    }
    return 0;
}
LF(l_spawn_point) {
    const int spawnId = S->nextSpawnId();
    const Entity* spawn = S->scene.get(spawnId);
    const glm::vec3 position = spawn ? glm::vec3(S->scene.world(*spawn)[3]) : glm::vec3(0, 2, 0);
    pushV(L, position);
    lua_pushinteger(L, spawnId);
    return 4;
}
LF(l_configure_player) {
    Entity* player = E_(L, 1);
    const int spawnId = (int)luaL_checkinteger(L, 2);
    const int owner = (int)luaL_checkinteger(L, 3);
    const Entity* spawner = S->scene.get(spawnId);
    if (!player) return 0;
    Entity fallback;
    if (!spawner || spawner->type != "spawn") spawner = &fallback;

    // Copy the preset before spawning children: inserting into unordered_map may rehash it.
    const Entity preset = *spawner;
    const std::array<PlayerSlot, 9> slots = preset.playerSlots;
    const int playerId = player->id;
    // Player root is a physics-only capsule controller; visuals and view rig are children.
    player->mesh = "none";
    player->scale = preset.playerScale;
    player->color = preset.playerColor;
    player->body = preset.playerBody;
    player->dynamic = preset.playerDynamic;
    player->lockrot = true;
    player->playerCapsule = preset.playerCapsule;
    player->mass = std::clamp(preset.playerMass, 1.f, 5.f);
    player->playerSpeed = std::clamp(preset.playerSpeed, 0.f, 10000.f);
    player->playerJump = std::clamp(preset.playerJump, 0.f, 10000.f);
    player->playerFootsteps = preset.playerFootsteps;
    player->playerRunning = preset.playerRunning;
    player->playerJumpAudio = preset.playerJumpAudio;
    player->playerLanding = preset.playerLanding;
    player->playerHurt = preset.playerHurt;
    player->playerDeath = preset.playerDeath;
    player->playerRespawn = preset.playerRespawn;
    player->playerAudioMinDistance = preset.playerAudioMinDistance;
    player->playerAudioMaxDistance = preset.playerAudioMaxDistance;
    player->playerAudioRolloff = preset.playerAudioRolloff;
    player->owner = owner;
    player->script = preset.playerScript;

    Entity& model = S->scene.add("PlayerModel");
    defaultShape(model, preset.playerMesh);
    model.scale = preset.playerScale;
    model.color = preset.playerColor;
    model.owner = owner;
    S->scene.setParent(model.id, playerId);

    Entity& pivot = S->scene.add("CameraPivot");
    const float cameraEyeHeight = std::max(0.1f, std::abs(preset.playerScale.y) * 0.36f);
    pivot.mesh = "none"; pivot.pos = {0.f, cameraEyeHeight, 0.f}; pivot.owner = owner;
    S->scene.setParent(pivot.id, playerId);
    const int pivotId = pivot.id;

    Entity& camera = S->scene.add("Camera");
    camera.mesh = "none"; camera.owner = owner;
    S->scene.setParent(camera.id, pivotId);
    const int cameraId = camera.id;

    Entity& weaponAnchor = S->scene.add("WeaponAnchor");
    weaponAnchor.mesh = "none"; weaponAnchor.owner = owner;
    S->scene.setParent(weaponAnchor.id, cameraId);
    const int weaponAnchorId = weaponAnchor.id;

    // Store rig handles only on the root; they are runtime-only and are rebuilt on join.
    if (Entity* root = S->scene.get(playerId)) {
        root->cameraPivotId = pivotId;
        root->cameraId = cameraId;
    }

    for (const PlayerSlot& slot : slots) {
        if (!slot.enabled) continue;
        Entity& item = S->scene.add(slot.name.empty() ? slot.category : slot.name);
        defaultShape(item, slot.mesh.empty() ? "cube" : slot.mesh);
        item.pos = slot.pos; item.rot = slot.rot; item.scale = slot.scale; item.color = slot.color;
        item.script = slot.script; item.owner = owner;
        if (slot.category == "weapon") item.shadow = false;
        const int parentId = slot.category == "weapon" ? weaponAnchorId : playerId;
        if (!S->scene.setParent(item.id, parentId))
            S->scene.remove(item.id);
    }
    lua_pushboolean(L, 1);
    return 1;
}
LF(l_player_movement) {
    const Entity* player = E_(L, 1);
    if (!player) return 0;
    lua_pushnumber(L, player->playerSpeed);
    lua_pushnumber(L, player->playerJump);
    return 2;
}
LF(l_load_scene) { S->pendingScene = luaL_checkstring(L, 1); return 0; }        // смена уровня (выполнится в конце кадра)
LF(l_get_name) { auto* e = E_(L, 1); lua_pushstring(L, e ? e->name.c_str() : ""); return 1; }
LF(l_destroy) { S->removeEntity((int)luaL_checkinteger(L, 1)); return 0; }
LF(l_exists)  { lua_pushboolean(L, E_(L, 1) != nullptr); return 1; }
LF(l_set_pos) { if (auto* e = E_(L, 1)) e->pos = V_(L, 2); return 0; }
LF(l_get_pos) { auto* e = E_(L, 1); return e ? pushV(L, e->pos) : 0; }
LF(l_world_pos) { auto* e = E_(L, 1); return e ? pushV(L, glm::vec3(S->scene.world(*e)[3])) : 0; }
LF(l_set_rot) { if (auto* e = E_(L, 1)) e->rot = V_(L, 2); return 0; }
LF(l_get_rot) { auto* e = E_(L, 1); return e ? pushV(L, e->rot) : 0; }
LF(l_set_scale) { if (auto* e = E_(L, 1)) e->scale = V_(L, 2); return 0; }
LF(l_set_color) { if (auto* e = E_(L, 1)) e->color = V_(L, 2); return 0; }
LF(l_set_vel) { if (auto* e = E_(L, 1)) e->vel = V_(L, 2); return 0; }
LF(l_add_vel) { if (auto* e = E_(L, 1)) e->vel += V_(L, 2); return 0; }
LF(l_get_vel) { auto* e = E_(L, 1); return e ? pushV(L, e->vel) : 0; }
LF(l_set_body) {
    if (auto* e = E_(L, 1)) {
        e->body = lua_toboolean(L, 2);
        e->dynamic = lua_toboolean(L, 3);
        float mass = (float)luaL_optnumber(L, 4, 1);
        e->mass = std::isfinite(mass) ? std::clamp(mass, 1e-4f, 1e6f) : 1.f;
        if (lua_gettop(L) >= 5) e->lockrot = lua_toboolean(L, 5);
    }
    return 0;
}
LF(l_grounded) { auto* e = E_(L, 1); lua_pushboolean(L, e && e->grounded); return 1; }
LF(l_surface_friction) { const int id = (int)luaL_checkinteger(L, 1); lua_pushnumber(L, S->phys.surfaceFriction(id)); return 1; }
LF(l_attach) {
    auto* child = E_(L, 1);
    if (child) {
        int parentId = (int)luaL_checkinteger(L, 2);
        if (!S->scene.setParent(child->id, parentId))
            return luaL_error(L, "engine.attach: invalid parent or hierarchy cycle");
    }
    return 0;
}   // привязка (оружие -> игрок)
LF(l_get_parent) { auto* e = E_(L, 1); lua_pushinteger(L, e ? e->parent : -1); return 1; }
LF(l_set_script) {
    int id = (int)luaL_checkinteger(L, 1);
    S->setScript(id, luaL_checkstring(L, 2));
    return 0;
}
LF(l_set_owner) { if (auto* e = E_(L, 1)) e->owner = (int)luaL_checkinteger(L, 2); return 0; }
LF(l_get_owner) { auto* e = E_(L, 1); lua_pushinteger(L, e ? e->owner : -1); return 1; }
LF(l_find) {
    std::string n = luaL_checkstring(L, 1);
    for (auto& [k, e] : S->scene.ents) if (e.name == n) { lua_pushinteger(L, k); return 1; }
    return 0;
}
LF(l_time) { lua_pushnumber(L, S->time); return 1; }
LF(l_input) {
    Input& in = S->inputs[(int)luaL_checkinteger(L, 1)];
    lua_newtable(L);
    lua_pushnumber(L, in.fx); lua_setfield(L, -2, "fx");   lua_pushnumber(L, in.fz); lua_setfield(L, -2, "fz");
    lua_pushnumber(L, in.yaw); lua_setfield(L, -2, "yaw"); lua_pushnumber(L, in.pitch); lua_setfield(L, -2, "pitch");
    lua_pushboolean(L, in.jump); lua_setfield(L, -2, "jump"); lua_pushboolean(L, in.fire); lua_setfield(L, -2, "fire");
    return 1;
}
LF(l_raycast) {  // ox,oy,oz, dx,dy,dz, maxdist, ignoreId -> id, hx,hy,hz
    glm::vec3 origin = V_(L, 1), direction = V_(L, 4);
    float maxDistance = (float)luaL_checknumber(L, 7);
    const float length2 = glm::dot(direction, direction);
    if (!std::isfinite(maxDistance) || maxDistance <= 0.f ||
        !std::isfinite(length2) || length2 <= 1e-12f)
        return 0;
    direction /= std::sqrt(length2);
    float hitDistance = 0.f;
    int id = S->phys.raycast(origin, direction, maxDistance,
                             (int)luaL_optinteger(L, 8, -1), hitDistance);
    if (id < 0) return 0;
    lua_pushinteger(L, id);
    pushV(L, origin + direction * hitDistance);
    return 4;
}

// Audio Lua API. Audio is optional: dedicated-server simulations have no audio device.
static AudioBus audioBusFromLua(lua_State* L, int index) {
    const char* name = luaL_checkstring(L, index);
    if (std::strcmp(name, "environment") == 0) return AudioBus::Environment;
    if (std::strcmp(name, "effects") == 0) return AudioBus::Effects;
    if (std::strcmp(name, "music") == 0) return AudioBus::Music;
    luaL_error(L, "audio bus must be 'environment', 'effects', or 'music'");
    return AudioBus::Effects;
}
LF(l_audio_play) {
    if (!S->audio || !S->audio->isReady()) { lua_pushinteger(L, 0); return 1; }
    const char* path = luaL_checkstring(L, 1);
    AudioBus bus = audioBusFromLua(L, 2);
    float volume = (float)luaL_optnumber(L, 3, 1.f);
    if (!std::isfinite(volume)) return luaL_error(L, "audio volume must be finite");
    volume = std::clamp(volume, 0.f, 1.f);
    const bool looping = lua_toboolean(L, 4) != 0;
    lua_pushinteger(L, (lua_Integer)S->audio->play(path, bus, volume, looping));
    return 1;
}
LF(l_audio_stop) {
    if (S->audio) S->audio->stop((uint64_t)luaL_checkinteger(L, 1));
    return 0;
}
LF(l_audio_set_music_state) { S->setMusicState(luaL_checkstring(L, 1)); return 0; }
LF(l_audio_stop_all) {
    if (S->audio) S->audio->stopAll();
    S->sceneAudioVoices.clear();
    S->triggerAudioVoices.clear();
    S->pendingAudioTriggers.clear();
    S->currentMusicState.clear();
    S->currentMusicVoice = 0;
    S->legacyMusicVoice = 0;
    return 0;
}
LF(l_audio_set_master_volume) {
    float volume = (float)luaL_checknumber(L, 1);
    if (!std::isfinite(volume)) return luaL_error(L, "master volume must be finite");
    if (S->audio) S->audio->setMasterVolume(std::clamp(volume, 0.f, 1.f));
    return 0;
}
LF(l_audio_set_bus_volume) {
    AudioBus bus = audioBusFromLua(L, 1);
    float volume = (float)luaL_checknumber(L, 2);
    if (!std::isfinite(volume)) return luaL_error(L, "bus volume must be finite");
    if (S->audio) S->audio->setBusVolume(bus, std::clamp(volume, 0.f, 1.f));
    return 0;
}

LF(l_audio_set_equalizer) {
    float low = (float)luaL_checknumber(L, 1);
    float mid = (float)luaL_checknumber(L, 2);
    float high = (float)luaL_checknumber(L, 3);
    if (!std::isfinite(low) || !std::isfinite(mid) || !std::isfinite(high))
        return luaL_error(L, "equalizer gains must be finite numbers");
    if (S->audio) S->audio->setEqualizer(low, mid, high);
    return 0;
}


LF(l_audio_play_3d) {
    if (!S->audio || !S->audio->isReady()) { lua_pushinteger(L, 0); return 1; }
    const char* path = luaL_checkstring(L, 1);
    AudioBus bus = audioBusFromLua(L, 2);
    const glm::vec3 position = V_(L, 3);
    float volume = (float)luaL_optnumber(L, 6, 1.f);
    const bool looping = lua_toboolean(L, 7) != 0;
    float minDistance = (float)luaL_optnumber(L, 8, 1.f);
    float maxDistance = (float)luaL_optnumber(L, 9, 30.f);
    float rolloff = (float)luaL_optnumber(L, 10, 1.f);
    if (!std::isfinite(volume) || !std::isfinite(minDistance) ||
        !std::isfinite(maxDistance) || !std::isfinite(rolloff))
        return luaL_error(L, "3D audio parameters must be finite numbers");
    if (minDistance < 0.f || maxDistance <= minDistance || rolloff < 0.f)
        return luaL_error(L, "3D audio requires min_distance >= 0, max_distance > min_distance, and rolloff >= 0");
    volume = std::clamp(volume, 0.f, 1.f);
    rolloff = std::clamp(rolloff, 0.f, 10.f);
    lua_pushinteger(L, (lua_Integer)S->audio->play3D(
        path, bus, position.x, position.y, position.z,
        volume, looping, minDistance, maxDistance, rolloff));
    return 1;
}
LF(l_audio_set_position) {
    const uint64_t voiceId = (uint64_t)luaL_checkinteger(L, 1);
    const glm::vec3 position = V_(L, 2);
    if (S->audio) S->audio->setPosition(voiceId, position.x, position.y, position.z);
    return 0;
}

LF(l_engine_set_audio_source) {
    const int id = (int)luaL_checkinteger(L, 1);
    Entity* entity = S->scene.get(id);
    const char* path = luaL_checkstring(L, 2);
    const char* busName = luaL_checkstring(L, 3);
    const AudioBus bus = audioBusFromLua(L, 3);
    float volume = (float)luaL_optnumber(L, 4, 1.f);
    const bool looping = lua_gettop(L) >= 5 ? lua_toboolean(L, 5) != 0 : true;
    float minDistance = (float)luaL_optnumber(L, 6, 1.f);
    float maxDistance = (float)luaL_optnumber(L, 7, 30.f);
    float rolloff = (float)luaL_optnumber(L, 8, 1.f);
    if (!std::isfinite(volume) || !std::isfinite(minDistance) ||
        !std::isfinite(maxDistance) || !std::isfinite(rolloff))
        return luaL_error(L, "object audio parameters must be finite numbers");
    if (minDistance < 0.f || maxDistance <= minDistance || rolloff < 0.f)
        return luaL_error(L, "object audio requires min_distance >= 0, max_distance > min_distance, and rolloff >= 0");
    if (!entity) return 0;

    S->stopAudioSource(id);
    S->audioSourceStarted.erase(id);
    entity->audioSource = path;
    entity->audioBus = busName;
    entity->audioVolume = std::clamp(volume, 0.f, 1.f);
    entity->audioLooping = looping;
    entity->audioMinDistance = std::max(minDistance, 0.01f);
    entity->audioMaxDistance = std::max(maxDistance, entity->audioMinDistance + 0.01f);
    entity->audioRolloff = std::clamp(rolloff, 0.f, 10.f);
    return 0;
}
LF(l_engine_play_audio_source) {
    S->playAudioSource((int)luaL_checkinteger(L, 1));
    return 0;
}
LF(l_engine_stop_audio_source) {
    S->stopAudioSource((int)luaL_checkinteger(L, 1));
    return 0;
}
LF(l_player_audio_event) {
    Entity* player = E_(L, 1);
    const char* eventName = luaL_checkstring(L, 2);
    if (!player || !S->audio || !S->audio->isReady()) return 0;

    const PlayerAudioCue* cue = nullptr;
    if (std::strcmp(eventName, "footsteps") == 0) cue = &player->playerFootsteps;
    else if (std::strcmp(eventName, "running") == 0) cue = &player->playerRunning;
    else if (std::strcmp(eventName, "jump") == 0) cue = &player->playerJumpAudio;
    else if (std::strcmp(eventName, "landing") == 0) cue = &player->playerLanding;
    else if (std::strcmp(eventName, "hurt") == 0) cue = &player->playerHurt;
    else if (std::strcmp(eventName, "death") == 0) cue = &player->playerDeath;
    else if (std::strcmp(eventName, "respawn") == 0) cue = &player->playerRespawn;
    else return luaL_error(L, "unknown player audio event '%s'", eventName);

    if (cue->path.empty() && std::strcmp(eventName, "running") == 0)
        cue = &player->playerFootsteps;
    if (cue->path.empty()) return 0;
    const glm::vec3 position(S->scene.world(*player)[3]);
    const float minDistance = std::clamp(player->playerAudioMinDistance, 0.01f, 100000.f);
    const float maxDistance = std::max(player->playerAudioMaxDistance, minDistance + 0.01f);
    const float rolloff = std::clamp(player->playerAudioRolloff, 0.f, 10.f);
    const uint64_t voice = S->audio->play3D(
        cue->path, AudioBus::Effects, position.x, position.y, position.z,
        std::clamp(cue->volume, 0.f, 1.f), false, minDistance, maxDistance, rolloff);
    lua_pushinteger(L, static_cast<lua_Integer>(voice));
    return 1;
}

inline void Sim::startSceneAudio() {
    sceneAudioVoices.clear();
    currentMusicState.clear();
    currentMusicVoice = 0;
    legacyMusicVoice = 0;
    currentMusicTrack = 0;
    if (!audio || !audio->isReady()) return;

    auto start = [&](const std::string& path, AudioBus bus, float volume,
                     bool looping, float fadeIn) -> uint64_t {
        if (path.empty()) return 0;
        volume = std::clamp(std::isfinite(volume) ? volume : 1.f, 0.f, 1.f);
        fadeIn = std::clamp(std::isfinite(fadeIn) ? fadeIn : 0.f, 0.f, 30.f);
        const uint64_t id = audio->play(path, bus, fadeIn > 0.f ? 0.f : volume, looping);
        if (!id) return 0;
        sceneAudioVoices.push_back(id);
        if (fadeIn > 0.f) audio->fade(id, volume, fadeIn, false);
        return id;
    };

    if (!scene.defaultMusicState.empty() && setMusicState(scene.defaultMusicState)) {
        // The selected state owns the music channel for this scene.
    } else {
        legacyMusicVoice = start(scene.musicPath, AudioBus::Music, scene.musicVolume,
                                 scene.musicLooping, scene.musicFadeIn);
    }
    start(scene.ambiencePath, AudioBus::Environment, scene.ambienceVolume,
          scene.ambienceLooping, scene.ambienceFadeIn);
    for (const auto& layer : scene.ambienceLayers)
        start(layer.path, AudioBus::Environment, layer.volume, layer.looping,
              scene.ambienceFadeIn);
}

inline bool Sim::setMusicState(const std::string& name) {
    if (name.empty()) return false;
    auto it = std::find_if(scene.musicStates.begin(), scene.musicStates.end(),
        [&](const SceneMusicState& state) { return state.name == name; });
    if (it == scene.musicStates.end() || it->tracks.empty()) return false;
    // Repeated requests for the active state must not restart its current playlist track.
    if (currentMusicState == name) return true;
    const bool hasTrack = std::any_of(it->tracks.begin(), it->tracks.end(),
        [](const SceneMusicTrack& track) { return !track.path.empty(); });
    if (!hasTrack) return false;
    const float fade = std::clamp(std::isfinite(it->fadeSeconds) ? it->fadeSeconds : 0.f, 0.f, 30.f);
    if (audio && audio->isReady()) {
        if (currentMusicVoice) audio->fade(currentMusicVoice, 0.f, fade, true);
        if (legacyMusicVoice) audio->fade(legacyMusicVoice, 0.f, fade, true);
    }
    legacyMusicVoice = 0;
    currentMusicState = name;
    currentMusicTrack = 0;
    playMusicTrack(0);
    return true;
}

inline void Sim::playMusicTrack(size_t index) {
    currentMusicVoice = 0;
    auto state = std::find_if(scene.musicStates.begin(), scene.musicStates.end(),
        [&](const SceneMusicState& item) { return item.name == currentMusicState; });
    if (state == scene.musicStates.end() || state->tracks.empty()) return;
    if (!audio || !audio->isReady()) return;
    const size_t count = state->tracks.size();
    for (size_t attempt = 0; attempt < count; ++attempt) {
        currentMusicTrack = (index + attempt) % count;
        const auto& track = state->tracks[currentMusicTrack];
        if (track.path.empty()) continue;
        const float volume = std::clamp(std::isfinite(track.volume) ? track.volume : 1.f, 0.f, 1.f);
        const float fade = std::clamp(std::isfinite(state->fadeSeconds) ? state->fadeSeconds : 0.f, 0.f, 30.f);
        const uint64_t voice = audio->play(track.path, AudioBus::Music, fade > 0.f ? 0.f : volume, track.looping);
        if (!voice) continue;
        currentMusicVoice = voice;
        sceneAudioVoices.push_back(voice);
        if (fade > 0.f) audio->fade(voice, volume, fade, false);
        return;
    }
}

inline void Sim::updateMusicPlaylist() {
    if (!audio || !audio->isReady()) return;
    sceneAudioVoices.erase(std::remove_if(sceneAudioVoices.begin(), sceneAudioVoices.end(),
        [&](uint64_t voice) { return !audio->isPlaying(voice); }), sceneAudioVoices.end());
    for (auto it = triggerAudioVoices.begin(); it != triggerAudioVoices.end();) {
        if (!audio->isPlaying(it->second)) it = triggerAudioVoices.erase(it);
        else ++it;
    }
    if (currentMusicState.empty() || !currentMusicVoice ||
        audio->isPlaying(currentMusicVoice)) return;
    auto state = std::find_if(scene.musicStates.begin(), scene.musicStates.end(),
        [&](const SceneMusicState& item) { return item.name == currentMusicState; });
    if (state == scene.musicStates.end() || state->tracks.empty()) {
        currentMusicVoice = 0;
        return;
    }
    const size_t count = state->tracks.size();
    size_t next = currentMusicTrack;
    if (state->randomOrder && count > 1) {
        next = static_cast<size_t>(std::rand()) % count;
        if (next == currentMusicTrack) next = (next + 1) % count;
    } else {
        next = (currentMusicTrack + 1) % count;
    }
    playMusicTrack(next);
}

inline void Sim::playTriggerAudio(int triggerId, int bodyId, uint64_t key) {
    Entity* trigger = scene.get(triggerId);
    Entity* body = scene.get(bodyId);
    if (!trigger || !body || body->owner < 0) return;
    if (trigger->triggerAudioOnce && triggerAudioFired.count(triggerId)) return;
    if (trigger->action == "music_state") {
        if (setMusicState(trigger->triggerMusicState) && trigger->triggerAudioOnce)
            triggerAudioFired.insert(triggerId);
        return;
    }
    if (trigger->action != "play_audio" || trigger->triggerAudioPath.empty()) return;
    if (!audio || !audio->isReady()) return;
    AudioBus bus = trigger->triggerAudioBus == "music" ? AudioBus::Music :
        trigger->triggerAudioBus == "environment" ? AudioBus::Environment : AudioBus::Effects;
    const float volume = std::clamp(std::isfinite(trigger->triggerAudioVolume) ? trigger->triggerAudioVolume : 1.f, 0.f, 1.f);
    uint64_t voice = 0;
    if (trigger->triggerAudioSpatial) {
        const glm::vec3 position(scene.world(*trigger)[3]);
        voice = audio->play3D(trigger->triggerAudioPath, bus,
            position.x, position.y, position.z, volume, trigger->triggerAudioLooping,
            1.f, 30.f, 1.f);
    } else {
        voice = audio->play(trigger->triggerAudioPath, bus, volume, trigger->triggerAudioLooping);
    }
    if (voice) {
        triggerAudioVoices[key] = voice;
        if (trigger->triggerAudioOnce) triggerAudioFired.insert(triggerId);
    }
}

inline void Sim::updatePendingAudioTriggers(float dt) {
    for (auto it = pendingAudioTriggers.begin(); it != pendingAudioTriggers.end();) {
        if (!inside.count(it->key)) { it = pendingAudioTriggers.erase(it); continue; }
        it->remaining -= std::max(0.f, dt);
        if (it->remaining <= 0.f) {
            playTriggerAudio(it->triggerId, it->bodyId, it->key);
            it = pendingAudioTriggers.erase(it);
        } else ++it;
    }
}

inline void Sim::fadeOutSceneAudio(float durationSeconds) {
    if (!audio || !audio->isReady()) {
        sceneAudioVoices.clear();
        triggerAudioVoices.clear();
        pendingAudioTriggers.clear();
        currentMusicVoice = 0;
        legacyMusicVoice = 0;
        currentMusicState.clear();
        return;
    }
    durationSeconds = std::clamp(std::isfinite(durationSeconds) ? durationSeconds : 0.f, 0.f, 30.f);
    for (uint64_t id : sceneAudioVoices)
        if (id) audio->fade(id, 0.f, durationSeconds, true);
    for (const auto& item : triggerAudioVoices)
        if (item.second) audio->fade(item.second, 0.f, durationSeconds, true);
    sceneAudioVoices.clear();
    triggerAudioVoices.clear();
    pendingAudioTriggers.clear();
    currentMusicVoice = 0;
    legacyMusicVoice = 0;
    currentMusicState.clear();
}

inline void Sim::clearAudioSources() {
    if (audio) for (const auto& [id, voice] : audioSourceVoices) {
        (void)id;
        if (voice) audio->stop(voice);
    }
    audioSourceVoices.clear();
    audioSourceStarted.clear();
}

inline void Sim::stopAudioSource(int id) {
    auto it = audioSourceVoices.find(id);
    if (it != audioSourceVoices.end()) {
        if (audio && it->second) audio->stop(it->second);
        audioSourceVoices.erase(it);
    }
    audioSourceStarted.insert(id);
}

inline void Sim::playAudioSource(int id) {
    Entity* entity = scene.get(id);
    if (!entity || entity->audioSource.empty()) return;
    stopAudioSource(id);
    audioSourceStarted.erase(id);
}

inline void Sim::updateAudioSources() {
    if (!audio || !audio->isReady()) return;
    for (auto& [id, entity] : scene.ents) {
        if (entity.audioSource.empty()) {
            auto oldVoice = audioSourceVoices.find(id);
            if (oldVoice != audioSourceVoices.end()) {
                if (audio) audio->stop(oldVoice->second);
                audioSourceVoices.erase(oldVoice);
            }
            audioSourceStarted.erase(id);
            continue;
        }
        const glm::vec3 position(scene.world(entity)[3]);
        auto voice = audioSourceVoices.find(id);
        if (voice != audioSourceVoices.end()) {
            audio->setPosition(voice->second, position.x, position.y, position.z);
            continue;
        }
        if (audioSourceStarted.count(id)) continue;

        AudioBus bus = AudioBus::Environment;
        if (entity.audioBus == "effects") bus = AudioBus::Effects;
        else if (entity.audioBus == "music") bus = AudioBus::Music;
        const uint64_t voiceId = audio->play3D(
            entity.audioSource, bus, position.x, position.y, position.z,
            entity.audioVolume, entity.audioLooping,
            entity.audioMinDistance, entity.audioMaxDistance, entity.audioRolloff);
        if (voiceId) audioSourceVoices[id] = voiceId;
        audioSourceStarted.insert(id);
    }
}

 
inline void Sim::updateAcousticZones() {
    if (!audio || !audio->isReady()) return;

    float weightedReverb = 0.f;
    float weightedDecay = 0.f;
    float totalWeight = 0.f;

    for (const auto& item : scene.ents) {
        const Entity& zone = item.second;
        if (!zone.acousticZoneEnabled) continue;

        const glm::vec3 size = glm::abs(zone.scale);
        if (size.x < 0.001f || size.y < 0.001f || size.z < 0.001f) continue;

        const glm::mat4 world = scene.worldNoAlloc(zone);
        const glm::vec3 local = glm::vec3(glm::inverse(world) *
            glm::vec4(audioListenerPosition, 1.f));
        const glm::vec3 half = size * 0.5f;
        const glm::vec3 excess = glm::max(glm::abs(local) - half, glm::vec3(0.f));
        const float outsideDistance = glm::length(excess * size);
        const float insideDistance = std::min({
            (half.x - std::abs(local.x)) * size.x,
            (half.y - std::abs(local.y)) * size.y,
            (half.z - std::abs(local.z)) * size.z
        });
        const float signedDistance = outsideDistance > 0.f ? outsideDistance : -insideDistance;

        const float blend = std::max(0.f, zone.acousticBlendDistance);
        float weight = signedDistance <= 0.f ? 1.f : 0.f;
        if (blend > 0.f) {
            const float t = std::clamp(0.5f - signedDistance / (2.f * blend), 0.f, 1.f);
            weight = t * t * (3.f - 2.f * t);
        }
        if (weight <= 0.f) continue;

        weightedReverb += std::clamp(zone.acousticReverb, 0.f, 1.f) * weight;
        weightedDecay += std::clamp(zone.acousticDecay, 0.f, 0.95f) * weight;
        totalWeight += weight;
    }

    const float reverb = totalWeight > 0.f ? weightedReverb / totalWeight : 0.f;
    const float decay = totalWeight > 0.f ? weightedDecay / totalWeight : 0.28f;
    audio->setSpatialReverbForAll(reverb, decay);
}

inline void Sim::start() {
    clearAudioSources();
    if (audio) for (const auto& item : triggerAudioVoices)
        if (item.second) audio->stop(item.second);
    triggerAudioVoices.clear();
    triggerAudioFired.clear();
    pendingAudioTriggers.clear();
    currentMusicState.clear();
    currentMusicVoice = 0;
    legacyMusicVoice = 0;
    currentMusicTrack = 0;
    if (L) { lua_close(L); L = nullptr; }
    // Все старые registry refs уничтожены вместе с предыдущим Lua state.
    envs.clear(); started.clear(); inside.clear();
    S = this; L = luaL_newstate(); luaL_openlibs(L);
    static const luaL_Reg fns[] = {
        {"spawn", l_spawn}, {"subtract", l_subtract}, {"set_shape", l_set_shape}, {"set_room", l_set_room}, {"spawn_light", l_spawn_light}, {"set_light", l_set_light}, {"spawn_point", l_spawn_point},
        {"load_scene", l_load_scene}, {"get_name", l_get_name}, {"destroy", l_destroy}, {"exists", l_exists},
        {"configure_player", l_configure_player}, {"player_movement", l_player_movement},
        {"set_pos", l_set_pos}, {"get_pos", l_get_pos}, {"world_pos", l_world_pos}, {"set_rot", l_set_rot}, {"get_rot", l_get_rot},
        {"set_scale", l_set_scale}, {"set_color", l_set_color}, {"set_vel", l_set_vel}, {"add_vel", l_add_vel},
        {"get_vel", l_get_vel}, {"set_body", l_set_body}, {"grounded", l_grounded}, {"surface_friction", l_surface_friction}, {"attach", l_attach},
        {"get_parent", l_get_parent}, {"set_script", l_set_script}, {"set_owner", l_set_owner}, {"get_owner", l_get_owner},
        {"find", l_find}, {"time", l_time}, {"input", l_input}, {"raycast", l_raycast},
        {"set_audio_source", l_engine_set_audio_source}, {"play_audio_source", l_engine_play_audio_source},
        {"stop_audio_source", l_engine_stop_audio_source},
        {"player_audio_event", l_player_audio_event}, {nullptr, nullptr}};
    luaL_newlib(L, fns); lua_setglobal(L, "engine");
    static const luaL_Reg audioFns[] = {
        {"play", l_audio_play}, {"stop", l_audio_stop}, {"stop_all", l_audio_stop_all},
        {"set_master_volume", l_audio_set_master_volume}, {"set_bus_volume", l_audio_set_bus_volume},
        {"set_equalizer", l_audio_set_equalizer},
        {"set_music_state", l_audio_set_music_state},
        {"play_3d", l_audio_play_3d}, {"set_position", l_audio_set_position},
        {nullptr, nullptr}};
    luaL_newlib(L, audioFns); lua_setglobal(L, "audio");
    startSceneAudio();
    if (!scene.gameScript.empty() && (loadLuaFile(L, scene.gameScript) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)) {
        std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 1);
    }
}

inline int Sim::join(int pid) {   // вызывает on_player_join(pid) из game.lua
    S = this; inputs[pid] = Input{};
    lua_getglobal(L, "on_player_join");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return -1; }
    lua_pushinteger(L, pid);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) { std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 1); return -1; }
    int id = (int)lua_tointeger(L, -1); lua_pop(L, 1); return id;
}

inline int Sim::nextSpawnId() {
    std::vector<int> ids;
    for (auto& [k, e] : scene.ents) if (e.type == "spawn") ids.push_back(k);
    if (ids.empty()) return -1;
    std::sort(ids.begin(), ids.end());
    return ids[spawnIdx++ % ids.size()];
}
inline glm::vec3 Sim::nextSpawn() {
    const int id = nextSpawnId();
    const Entity* spawn = scene.get(id);
    return spawn ? glm::vec3(scene.world(*spawn)[3]) : glm::vec3(0, 2, 0);
}

inline void Sim::setScript(int id, const std::string& path) {
    Entity* entity = scene.get(id);
    if (!entity) return;

    auto it = envs.find(id);
    if (it != envs.end()) {
        if (L && it->second != LUA_NOREF && it->second != LUA_REFNIL)
            luaL_unref(L, LUA_REGISTRYINDEX, it->second);
        envs.erase(it);
    }
    started.erase(id);
    entity->script = path;
}

inline void Sim::removeEntity(int id) {
    if (!scene.get(id)) return;

    std::vector<int> pending{ id }, removed;
    std::unordered_set<int> visited;
    while (!pending.empty()) {
        int current = pending.back();
        pending.pop_back();
        if (!visited.insert(current).second) continue;
        removed.push_back(current);
        for (const auto& [childId, entity] : scene.ents)
            if (entity.parent == current && !visited.count(childId))
                pending.push_back(childId);
    }

    for (int entityId : removed) {
        stopAudioSource(entityId);
        audioSourceStarted.erase(entityId);
        auto it = envs.find(entityId);
        if (it != envs.end()) {
            if (L && it->second != LUA_NOREF && it->second != LUA_REFNIL)
                luaL_unref(L, LUA_REGISTRYINDEX, it->second);
            envs.erase(it);
        }
        started.erase(entityId);
    }

    for (auto it = inside.begin(); it != inside.end();) {
        int triggerId = (int)(uint32_t)(*it >> 32);
        int bodyId = (int)(uint32_t)(*it & 0xffffffffu);
        if (visited.count(triggerId) || visited.count(bodyId)) it = inside.erase(it);
        else ++it;
    }
    pendingAudioTriggers.erase(std::remove_if(pendingAudioTriggers.begin(), pendingAudioTriggers.end(),
        [&](const PendingAudioTrigger& pending) {
            const int triggerId = (int)(uint32_t)(pending.key >> 32);
            const int bodyId = (int)(uint32_t)(pending.key & 0xffffffffu);
            return visited.count(triggerId) || visited.count(bodyId);
        }), pendingAudioTriggers.end());
    for (auto it = triggerAudioVoices.begin(); it != triggerAudioVoices.end();) {
        const int triggerId = (int)(uint32_t)(it->first >> 32);
        const int bodyId = (int)(uint32_t)(it->first & 0xffffffffu);
        if (visited.count(triggerId) || visited.count(bodyId)) {
            if (audio && it->second) audio->stop(it->second);
            it = triggerAudioVoices.erase(it);
        } else ++it;
    }
    for (int entityId : removed) triggerAudioFired.erase(entityId);
    for (int entityId : removed) phys.removeEntity(entityId);
    scene.remove(id);
}

inline int Sim::envOf(Entity& e) {
    auto it = envs.find(e.id); if (it != envs.end()) return it->second;
    if (e.script.empty()) return LUA_NOREF;
    int ref = LUA_NOREF;
    {
        lua_newtable(L);                                    // env
        lua_newtable(L); lua_getglobal(L, "_G"); lua_setfield(L, -2, "__index"); lua_setmetatable(L, -2);
        if (loadLuaFile(L, e.script) != LUA_OK) { std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 2); }
        else {
            lua_pushvalue(L, -2); lua_setupvalue(L, -2, 1);  // _ENV чанка = env (у каждой сущности свои переменные)
            if (lua_pcall(L, 0, 0, 0) != LUA_OK) { std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 1); }
            ref = luaL_ref(L, LUA_REGISTRYINDEX);
        }
    }
    envs[e.id] = ref; return ref;
}

inline void Sim::call(int id, const char* fn, float arg, bool hasArg) {
    Entity* e = scene.get(id); if (!e) return;
    int ref = envOf(*e); if (ref == LUA_NOREF) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushstring(L, fn); lua_rawget(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushinteger(L, id); if (hasArg) lua_pushnumber(L, arg);
        if (lua_pcall(L, hasArg ? 2 : 1, 0, 0) != LUA_OK) { std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 1); }
    } else lua_pop(L, 1);
    lua_pop(L, 1);
}

// Сработал триггер tid от тела bid (один раз при входе в зону)
inline void Sim::fire(int tid, int bid) {
    lua_getglobal(L, "on_trigger");                          // необязательный хук из game.lua: on_trigger(trigger_id, body_id)
    if (lua_isfunction(L, -1)) {
        lua_pushinteger(L, tid); lua_pushinteger(L, bid);
        if (lua_pcall(L, 2, 0, 0) != LUA_OK) { std::fprintf(stderr, "[lua] %s\n", lua_tostring(L, -1)); lua_pop(L, 1); }
    } else lua_pop(L, 1);
    Entity* t = scene.get(tid); Entity* b = scene.get(bid); if (!t || !b) return;
    bool player = b->owner >= 0;
    if (t->action == "next_level") { if (player) pendingScene = t->target.empty() ? scene.nextScene : t->target; }
    else if (t->action == "play_audio" || t->action == "music_state") {
        if (!player) return;
        if (t->triggerAudioOnce && triggerAudioFired.count(tid)) return;
        const uint64_t key = triggerKey(tid, bid);
        const float delay = std::clamp(std::isfinite(t->triggerAudioDelay) ? t->triggerAudioDelay : 0.f, 0.f, 60.f);
        if (delay > 0.f) pendingAudioTriggers.push_back({key, tid, bid, delay});
        else playTriggerAudio(tid, bid, key);
    }
    else if (t->action == "respawn") {
        if (player) {
            b->pos = nextSpawn();
            b->vel = glm::vec3(0);
            if (audio && audio->isReady() && !b->playerRespawn.path.empty()) {
                const glm::vec3 position(scene.world(*b)[3]);
                const float minDistance = std::clamp(b->playerAudioMinDistance, 0.01f, 100000.f);
                const float maxDistance = std::max(b->playerAudioMaxDistance, minDistance + 0.01f);
                const float rolloff = std::clamp(b->playerAudioRolloff, 0.f, 10.f);
                audio->play3D(b->playerRespawn.path, AudioBus::Effects,
                    position.x, position.y, position.z,
                    std::clamp(b->playerRespawn.volume, 0.f, 1.f),
                    false, minDistance, maxDistance, rolloff);
            }
        } else removeEntity(bid);
    }
}

inline void Sim::triggers() {
    std::vector<int> trig, bodies;
    for (auto& [k, e] : scene.ents) {
        if (e.type == "trigger") trig.push_back(k);
        else if (e.body && e.dynamic && e.parent < 0) bodies.push_back(k);
    }
    for (int t : trig) for (int b : bodies) {
        Entity* T = scene.get(t); Entity* B = scene.get(b); if (!T || !B) continue;
        uint64_t key = triggerKey(t, b);
        const glm::vec3 triggerCenter = glm::vec3(scene.world(*T)[3]);
        bool in = phys.overlapsBox(triggerCenter, glm::abs(T->scale) * 0.5f,
                                   T->rot, t, b);
        if (!in) {
            inside.erase(key);
            pendingAudioTriggers.erase(std::remove_if(pendingAudioTriggers.begin(), pendingAudioTriggers.end(),
                [&](const PendingAudioTrigger& pending) { return pending.key == key; }), pendingAudioTriggers.end());
            auto voice = triggerAudioVoices.find(key);
            if (voice != triggerAudioVoices.end()) {
                if (T->triggerAudioStopOnExit && audio && audio->isReady())
                    audio->fade(voice->second, 0.f, T->triggerAudioFadeOut, true);
                triggerAudioVoices.erase(voice);
            }
            continue;
        }
        if (!inside.insert(key).second) continue;
        fire(t, b);
        if (!pendingScene.empty()) return;
    }
}

inline bool Sim::saveCurrentScene() const {
    if (!persistentStateEnabled) return true;
    if (scenePath.empty()) return false;
    if (!scene.saveRuntime(scenePath, runtimeStateScope)) {
        std::fprintf(stderr, "[scene] не удалось сохранить состояние: %s\n", scenePath.c_str());
        return false;
    }
    return true;
}

inline void Sim::beginInitialSceneLoad(const std::string& path) {
    if (path.empty()) return;
    loadingScenePath = path;
    sceneLoadError.clear();
    stagedScene.reset();
    stagedPlayerIds.clear();
    roomBuildJob.reset();
    sceneLoadProgress = 0.f;
    initialSceneLoad = true;
    sceneLoadPhase = SceneLoadPhase::Reading;
}

inline void Sim::switchScene(const std::string& path) {
    if (path.empty() || path == scenePath || isSceneLoading()) return;
    initialSceneLoad = false;
    loadingScenePath = path;
    sceneLoadError.clear();
    stagedScene.reset();
    stagedPlayerIds.clear();
    roomBuildJob.reset();
    sceneLoadProgress = 0.f;
    sceneLoadPhase = SceneLoadPhase::Saving;
}

inline void Sim::processSceneTransition() {
    switch (sceneLoadPhase) {
        case SceneLoadPhase::Idle:
        case SceneLoadPhase::Failed:
            return;

        case SceneLoadPhase::Complete:
            sceneLoadPhase = SceneLoadPhase::Idle;
            loadingScenePath.clear();
            return;

        case SceneLoadPhase::Saving:
            if (persistentStateEnabled && !scenePath.empty() && !saveCurrentScene()) {
                sceneLoadError = "Cannot save current scene: " + scenePath;
                sceneLoadPhase = SceneLoadPhase::Failed;
                std::fprintf(stderr, "[scene] %s\\n", sceneLoadError.c_str());
                return;
            }
            sceneLoadProgress = 0.15f;
            sceneLoadPhase = SceneLoadPhase::Reading;
            return;

        case SceneLoadPhase::Reading: {
            stagedScene = std::make_unique<Scene>();
            const bool loaded = persistentStateEnabled
                ? stagedScene->loadRuntime(loadingScenePath, runtimeStateScope)
                : stagedScene->load(loadingScenePath);
            if (!loaded) {
                sceneLoadError = "Cannot load scene: " + loadingScenePath;
                stagedScene.reset();
                sceneLoadPhase = SceneLoadPhase::Failed;
                std::fprintf(stderr, "[scene] %s\\n", sceneLoadError.c_str());
                return;
            }
            sceneLoadProgress = 0.35f;
            sceneLoadPhase = SceneLoadPhase::Geometry;
            return;
        }

        case SceneLoadPhase::Geometry: {
            if (!stagedScene) {
                sceneLoadError = "Staged scene is missing during geometry preparation";
                sceneLoadPhase = SceneLoadPhase::Failed;
                return;
            }
            if (roomBuildJob.stage == RoomBuildJob::Stage::Idle)
                roomBuildJob.begin(*stagedScene);
            const bool done = roomBuildJob.step(8, 64);
            if (!done) {
                sceneLoadProgress = 0.35f + 0.15f * roomBuildJob.progress();
                return;
            }
            static const uint64_t emptyRoomSignature = 1469598103934665603ull;
            const uint64_t signature = roomSignature(*stagedScene);
            if (signature == emptyRoomSignature) {
                stagedScene->rooms.reset();
                stagedScene->roomSig = signature;
            } else {
                stagedScene->rooms = std::move(roomBuildJob.result);
                stagedScene->roomSig = signature;
            }
            roomBuildJob.reset();
            sceneLoadProgress = 0.5f;
            sceneLoadPhase = SceneLoadPhase::Resources;
            return;
        }

        case SceneLoadPhase::Resources:
            return;

        case SceneLoadPhase::Physics:
            if (initialSceneLoad) {
                stagedPlayerIds.clear();
                stagedPlayerIds.push_back(0);
            } else {
                stagedPlayerIds.reserve(inputs.size());
                for (const auto& [pid, input] : inputs) stagedPlayerIds.push_back(pid);
                fadeOutSceneAudio(scene.audioFadeOut);
            }
            clearAudioSources();
            scene = std::move(*stagedScene);
            stagedScene.reset();
            scenePath = loadingScenePath;
            inside.clear();
            spawnIdx = 0;
            rejoined.clear();
            phys.sync(true);
            sceneLoadProgress = 0.85f;
            sceneLoadPhase = SceneLoadPhase::Activating;
            return;

        case SceneLoadPhase::Activating:
            start();
            for (int pid : stagedPlayerIds) rejoined[pid] = join(pid);
            stagedPlayerIds.clear();
            sceneChanged = true;
            initialSceneLoad = false;
            sceneLoadProgress = 1.f;
            sceneLoadPhase = SceneLoadPhase::Complete;
            return;
    }
}

inline void Sim::update(float dt) {
    if (isSceneLoading()) return;
    S = this;
    std::vector<int> ids; for (auto& [k, e] : scene.ents) if (!e.script.empty()) ids.push_back(k);
    for (int id : ids) {
        if (!scene.get(id)) continue;
        if (!started.count(id)) { started.insert(id); call(id, "on_start", 0, false); }
        call(id, "on_update", dt, true);
    }
    phys.step(dt); time += dt;
    triggers();
    updatePendingAudioTriggers(dt);
    updateMusicPlaylist();
    updateAudioSources();
    updateAcousticZones();
    if (!pendingScene.empty()) { std::string p = pendingScene; pendingScene.clear(); switchScene(p); }
}
