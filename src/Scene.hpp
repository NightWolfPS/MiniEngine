#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstdio>
#include <cmath>
#include "Vfs.hpp"
#include <array>
#include <memory>

// Слой материала на грани: текстура (пусто = сплошной цвет tint), тайлинг, смещение, прозрачность, режим смешивания.
// mode: 0 = mix (обычное наложение), 1 = multiply (умножение), 2 = add (сложение). world = тайлинг "на метр" вместо "на грань".
struct Layer { std::string tex; glm::vec3 tint{1.f}; glm::vec2 scale{1.f}, offset{0.f}; float opacity = 1.f; int mode = 0; bool world = false; float rotation = 0.f; };
using Faces = std::array<std::vector<Layer>, 6>;   // грани: +X, -X, +Y(верх), -Y(низ), +Z, -Z; слои снизу вверх

// Физические и дополнительные визуальные свойства отдельной полигональной поверхности.
// Тип поверхности не зависит от albedo-слоёв: один и тот же материал можно использовать с разными текстурами.
struct SurfaceProperties {
    std::string type = "concrete";
    float friction = 1.f;
    std::string normalMap;
    std::string roughnessMap; // Legacy scene compatibility; roughness is now a numeric value.
    float roughness = 0.65f;
    float reflectionStrength = 0.f;
    int reflectionMode = 0; // 0 = off, 1 = HDRI cubemap, 2 = planar virtual camera.
    std::string reflectionHdri;
    int reflectionResolution = 256;
    bool reflectionAutoResolution = false;
    float reflectionBlur = 0.f;
    float reflectionClipBias = 0.015f;
    std::string displacementMap;
    std::string specularMap;
    std::string ambientMap;
    float displacementScale = 0.05f;
};

struct Input { float fx = 0, fz = 0, yaw = 0, pitch = 0; bool jump = false, fire = false; };

struct PlayerSlot {
    bool enabled = false;
    std::string category = "item";
    std::string name = "Item";
    std::string mesh = "cube";
    std::string script;
    glm::vec3 pos{0.f}, rot{0.f}, scale{0.25f}, color{0.8f};
};

struct PlayerAudioCue {
    std::string path;
    float volume = 1.f;
};

// type: "mesh" (обычный объект), "light" (точечный свет), "spawn" (точка появления игрока),
//       "trigger" (зона: action = next_level | respawn | lua, target = путь сцены)
struct Entity {
    int id = 0, parent = -1, owner = -1;
    std::string name = "Entity", type = "mesh", mesh = "cube", script, action = "next_level", target;
    // Optional spatial audio source attached to this entity (runtime playback is managed by Sim).
    std::string audioSource, audioBus = "environment";
    float audioVolume = 1.f, audioMinDistance = 1.f, audioMaxDistance = 30.f, audioRolloff = 1.f;
    bool audioLooping = true;
    // Trigger audio action settings. Kept on the trigger entity and serialized with the scene.
    std::string triggerAudioPath, triggerMusicState, triggerAudioBus = "effects";
    float triggerAudioVolume = 1.f, triggerAudioDelay = 0.f, triggerAudioFadeOut = 0.5f;
    bool triggerAudioLooping = false, triggerAudioSpatial = false;
    bool triggerAudioStopOnExit = false, triggerAudioOnce = false;
    // Listener-centered acoustic volume affecting spatial voices only.
    bool acousticZoneEnabled = false;
    float acousticReverb = 0.35f, acousticDecay = 0.28f, acousticBlendDistance = 1.5f;
    glm::vec3 pos{0}, rot{0}, scale{1}, color{0.8f}, vel{0};
    bool body = false, dynamic = false, lockrot = false; float mass = 1, intensity = 1, range = 12;
    bool cameraSpace = false; // Legacy: рендер в camera-space.
    bool playerCapsule = true; // Форма CharacterVirtual для FPS-персонажа.
    int cameraPivotId = -1, cameraId = -1; // Runtime-only узлы рига игрока.
    // Player configuration lives on the spawn-point entity and is copied to each spawned player.
    std::string playerMesh = "cube", playerScript = "scripts/player.lua";
    glm::vec3 playerScale{0.8f, 1.8f, 0.8f}, playerColor{0.2f, 0.4f, 0.9f};
    bool playerBody = true, playerDynamic = true, playerLockrot = true;
    float playerMass = 5.f, playerSpeed = 7.f, playerJump = 9.f;
    // Sound profile configured on the spawn point and copied to the runtime player.
    PlayerAudioCue playerFootsteps, playerRunning, playerJumpAudio, playerLanding,
                   playerHurt, playerDeath, playerRespawn;
    float playerAudioMinDistance = 1.f, playerAudioMaxDistance = 24.f, playerAudioRolloff = 1.f;
    std::array<PlayerSlot, 9> playerSlots{};
    bool shadow = true;                              // mesh: отбрасывает тень; light: лампа создаёт тени
    // Параметры формы (mesh = cube | sphere | cone | torus):
    //   cube : sides = число боковых граней (4 = куб, больше = призма/цилиндр)
    //   cone : sides = число боковых граней (4 = пирамида, больше = конус)
    //   sphere: sides = сегменты, rings = кольца
    //   torus: sides = сегменты кольца, rings = сегменты трубки, inner = толщина трубки
    int sides = 4, rings = 8; float inner = 0.3f; bool smooth = false;
    int stairSteps = 8; float stairStepHeight = 0.125f; // число ступеней и высота подъёма в локальных единицах
    bool stairRamp = false, stairSlantedUnderside = false; // сплошная верхняя рампа и наклонное днище
    float ringR = -1.f;                              // служебное: радиус кольца тора для полости комнаты (не сохраняется)
    // Комната: примитив становится полым (толщина стены wall). Перекрывающиеся комнаты со stitch=true сшиваются проходами.
    bool room = false, stitch = true; float wall = 0.3f; glm::vec3 innerColor{0.85f, 0.85f, 0.8f};   // smooth = сглаженные нормали
    Faces faces;                                     // материалы (слоты зависят от формы, см. slotsOf); у комнаты — наружная поверхность
    Faces innerFaces;                                // материалы внутренней поверхности комнаты
    std::vector<std::vector<Layer>> surfaceFaces;     // индивидуальные материалы полигональных поверхностей меша
    std::vector<SurfaceProperties> surfaceProperties; // физический тип и PBR-карты по surface id
    // Geometry produced by Boolean operations; vertex layout: pos(3), normal(3), uv(2).
    std::vector<float> geometry;
    std::vector<int> geometrySurface;                 // surface id per triangle for custom geometry
    std::array<int, 6> geometryFirst{0, 0, 0, 0, 0, 0};
    std::array<int, 6> geometryCount{0, 0, 0, 0, 0, 0};
    // Boolean-edited rooms keep their outer shell in geometry and their cavity separately.
    bool roomBooleanGeometry = false;
    std::vector<float> roomInnerGeometry;
    std::vector<int> roomInnerGeometrySurface;
    std::array<int, 6> roomInnerGeometryFirst{0, 0, 0, 0, 0, 0};
    std::array<int, 6> roomInnerGeometryCount{0, 0, 0, 0, 0, 0};
    bool grounded = false;                           // не сохраняется
    Entity() {
        PlayerSlot& primary = playerSlots[0];
        primary.enabled = true;
        primary.category = "weapon";
        primary.name = "Rifle";
        primary.script = "scripts/weapon.lua";
        primary.pos = {0.4f, 0.4f, -0.6f};
        primary.scale = {0.12f, 0.12f, 0.8f};
        primary.color = {0.15f, 0.15f, 0.15f};
    }
};

// Задаёт форму и параметры по умолчанию для типа меша
inline void defaultShape(Entity& e, const std::string& mesh) {
    e.mesh = mesh;
    if (mesh == "cube")   { e.sides = 4;  e.rings = 8;  e.smooth = false; }
    if (mesh == "cone")   { e.sides = 24; e.rings = 8;  e.smooth = true; }
    if (mesh == "sphere") { e.sides = 24; e.rings = 12; e.smooth = true; }
    if (mesh == "torus")  { e.sides = 28; e.rings = 14; e.inner = 0.3f; e.smooth = true; }
    if (mesh == "stairs") { e.stairSteps = 8; e.stairStepHeight = 0.125f; e.stairRamp = false; e.stairSlantedUnderside = false; e.smooth = false; }
}

struct RoomData;   // см. Rooms.hpp — собранная геометрия комнат

struct SceneAudioLayer {
    std::string path;
    float volume = 1.f;
    bool looping = true;
};

struct SceneMusicTrack {
    std::string path;
    float volume = 1.f;
    bool looping = false;
};

struct SceneMusicState {
    std::string name = "Exploration";
    std::vector<SceneMusicTrack> tracks;
    float fadeSeconds = 1.f;
    bool randomOrder = false;
};

struct Scene {
    // Scene-wide, non-spatial audio. Paths are relative to the project VFS.
    std::string musicPath, ambiencePath;
    float musicVolume = 1.f, ambienceVolume = 1.f;
    bool musicLooping = true, ambienceLooping = true;
    float musicFadeIn = 1.f, ambienceFadeIn = 1.f, audioFadeOut = 1.f;
    std::array<SceneAudioLayer, 4> ambienceLayers{};
    std::string defaultMusicState;
    std::vector<SceneMusicState> musicStates;
    std::unordered_map<int, Entity> ents;
    int next = 1;
    std::string gameScript = "scripts/game.lua", nextScene;   // nextScene: куда ведёт "конец уровня" без явной цели
    glm::vec3 ambient{0.3f}; float sun = 0.8f;
    bool skyboxEnabled = false;
    std::string skyboxHdri;
    float sunYaw = 53.f, sunPitch = 63.f;           // направление солнца: азимут и высота над горизонтом (градусы)
    bool lightIsolation = true; float roomAmbient = 0.25f;   // комнаты герметичны для света; фоновый свет внутри комнат = ambient * roomAmbient
    std::shared_ptr<RoomData> rooms; uint64_t roomSig = 0;     // кэш геометрии комнат (пересобирается при изменении, см. ensureRooms)
    bool shadows = true; int shadowRes = 2048; float shadowDist = 40.f;   // динамические тени: вкл, разрешение, дальность от камеры
    glm::vec3 sunDir() const {                       // направление ОТ поверхности К солнцу
        float y = glm::radians(sunYaw), p = glm::radians(glm::clamp(sunPitch, 5.f, 89.f));
        return glm::vec3(std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p));
    }
    std::unordered_map<int, Faces> imats;            // то же для внутренних поверхностей комнат
    std::unordered_map<int, Faces> mats;             // клиент: материалы, полученные от сервера (id сущности -> слои)

    Entity& add(const std::string& n) { Entity e; e.id = next++; e.name = n; return ents[e.id] = e; }
    Entity* get(int id) { auto it = ents.find(id); return it == ents.end() ? nullptr : &it->second; }
    const Entity* get(int id) const { auto it = ents.find(id); return it == ents.end() ? nullptr : &it->second; }
    // Удаление поддерева без рекурсии: повреждённые циклические связи не приводят к stack overflow.
    void remove(int id) {
        if (!get(id)) return;
        std::vector<int> pending{ id }, order;
        std::unordered_set<int> visited;
        while (!pending.empty()) {
            const int current = pending.back();
            pending.pop_back();
            if (!visited.insert(current).second) continue;
            order.push_back(current);
            for (const auto& [childId, entity] : ents)
                if (entity.parent == current && !visited.count(childId))
                    pending.push_back(childId);
        }
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            ents.erase(*it);
            mats.erase(*it);
            imats.erase(*it);
        }
    }

    // Назначает родителя только если связь не создаёт цикл и обе сущности существуют.
    bool setParent(int childId, int parentId) {
        Entity* child = get(childId);
        if (!child) return false;
        if (parentId < 0) { child->parent = -1; return true; }
        if (childId == parentId || !get(parentId)) return false;

        std::unordered_set<int> visited;
        int current = parentId;
        while (current >= 0) {
            if (current == childId || !visited.insert(current).second) return false;
            const Entity* parent = get(current);
            if (!parent) break;
            current = parent->parent;
        }
        child->parent = parentId;
        return true;
    }

    // Исправляет некорректные связи из старых/повреждённых файлов сцен.
    void validateHierarchy() {
        for (auto& [id, entity] : ents) {
            if (entity.parent >= 0 && !setParent(id, entity.parent))
                entity.parent = -1;
        }
    }

    // Поворот объекта — в том же порядке, что и в world() (Y, X, Z); по нему строится и коллайдер
    static glm::mat3 rotMat(const Entity& e) {
        glm::mat4 m(1.f);
        m = glm::rotate(m, glm::radians(e.rot.y), {0, 1, 0});
        m = glm::rotate(m, glm::radians(e.rot.x), {1, 0, 0});
        m = glm::rotate(m, glm::radians(e.rot.z), {0, 0, 1});
        return glm::mat3(m);
    }
    // Мировая матрица БЕЗ масштаба. Итеративная реализация защищает от циклов в иерархии.
    glm::mat4 world(const Entity& e) {
        std::vector<const Entity*> chain;
        std::unordered_set<int> visited;
        const Entity* current = &e;
        while (current && visited.insert(current->id).second) {
            chain.push_back(current);
            if (current->parent < 0) break;
            current = get(current->parent);
        }

        glm::mat4 result(1.f);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            const Entity& part = **it;
            glm::mat4 local = glm::translate(glm::mat4(1.f), part.pos);
            local = glm::rotate(local, glm::radians(part.rot.y), {0, 1, 0});
            local = glm::rotate(local, glm::radians(part.rot.x), {1, 0, 0});
            local = glm::rotate(local, glm::radians(part.rot.z), {0, 0, 1});
            result *= local;
        }
        return result;
    }

    // Быстрый путь для типичных неглубоких иерархий: цепочка хранится
    // в стеке, поэтому вычисление мировой матрицы не выделяет память.
    // Для глубокой иерархии используется исходный безопасный алгоритм.
    glm::mat4 worldNoAlloc(const Entity& e) {
        std::array<const Entity*, 64> chain{};
        size_t count = 0;
        const Entity* current = &e;
        bool overflow = false;
        while (current) {
            bool seen = false;
            for (size_t i = 0; i < count; ++i) {
                if (chain[i]->id == current->id) { seen = true; break; }
            }
            if (seen) break;
            if (count == chain.size()) { overflow = true; break; }
            chain[count++] = current;
            if (current->parent < 0) break;
            current = get(current->parent);
        }
        if (overflow) return world(e);

        glm::mat4 result(1.f);
        while (count) {
            const Entity& part = *chain[--count];
            glm::mat4 local = glm::translate(glm::mat4(1.f), part.pos);
            local = glm::rotate(local, glm::radians(part.rot.y), {0, 1, 0});
            local = glm::rotate(local, glm::radians(part.rot.x), {1, 0, 0});
            local = glm::rotate(local, glm::radians(part.rot.z), {0, 0, 1});
            result *= local;
        }
        return result;
    }

    static std::string enc(const std::string& s) {      // безопасная запись путей (пробелы и спецсимволы -> %XX)
        if (s.empty()) return "-";
        std::string r; char b[8];
        for (unsigned char c : s) { if (c == ' ' || c == '%' || c == ';' || c == '|' || c == '=' || c < 32) { std::snprintf(b, sizeof b, "%%%02X", c); r += b; } else r += (char)c; }
        return r;
    }
    static std::string dec(const std::string& s) {
        if (s == "-") return "";
        std::string r;
        for (size_t i = 0; i < s.size(); i++) { if (s[i] == '%' && i + 2 < s.size()) { r += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16); i += 2; } else r += s[i]; }
        return r;
    }
    static std::vector<std::string> split(const std::string& s, char d) {
        std::vector<std::string> r; std::string cur; for (char c : s) { if (c == d) { r.push_back(cur); cur.clear(); } else cur += c; } r.push_back(cur); return r;
    }
    static std::string layersStr(const std::vector<Layer>& L) {
        std::string r;
        for (size_t i = 0; i < L.size(); i++) {
            auto& l = L[i]; char b[256];
            std::snprintf(b, sizeof b, "|%.9g,%.9g,%.9g|%.9g,%.9g|%.9g,%.9g|%.9g|%d|%d|%.9g", l.tint.x, l.tint.y, l.tint.z, l.scale.x, l.scale.y, l.offset.x, l.offset.y, l.opacity, l.mode, (int)l.world, l.rotation);
            if (i) r += ';'; r += enc(l.tex) + b;
        }
        return r;
    }
    static std::vector<Layer> parseLayers(const std::string& v) {
        std::vector<Layer> out;
        for (auto& ls : split(v, ';')) {
            auto p = split(ls, '|'); if (p.size() < 7) continue;
            Layer l; l.tex = dec(p[0]); l.tint = v3(p[1]);
            std::sscanf(p[2].c_str(), "%f,%f", &l.scale.x, &l.scale.y); std::sscanf(p[3].c_str(), "%f,%f", &l.offset.x, &l.offset.y);
            l.opacity = std::stof(p[4]); l.mode = std::stoi(p[5]); l.world = p[6] == "1"; if (p.size() > 7) l.rotation = std::stof(p[7]); out.push_back(l);
        }
        return out;
    }

    static std::string tok(std::string s) { if (s.empty()) return "-"; for (auto& c : s) if (c == ' ') c = '_'; return s; }
    static std::string untok(const std::string& s) { return s == "-" ? "" : s; }
    static std::string s3(glm::vec3 v) { char b[96]; std::snprintf(b, sizeof b, "%.9g,%.9g,%.9g", v.x, v.y, v.z); return b; }
    static glm::vec3 v3(const std::string& s) { glm::vec3 r(0); std::sscanf(s.c_str(), "%f,%f,%f", &r.x, &r.y, &r.z); return r; }

    std::string serialize() const {
        std::ostringstream f;
        f << std::setprecision(9);
        f << "scene 2\ngame " << tok(gameScript) << "\nnext " << tok(nextScene) << "\nambient " << s3(ambient) << "\nsun " << sun << "\nsundir " << sunYaw << " " << sunPitch << "\nshadows " << (int)shadows << " " << shadowRes << " " << shadowDist << "\nroomlight " << (int)lightIsolation << " " << roomAmbient << "\nskybox " << (int)skyboxEnabled << " " << enc(skyboxHdri) << "\n";
        f << "sceneaudio music=" << enc(musicPath) << " musicvol=" << musicVolume
          << " musicloop=" << (int)musicLooping << " ambience=" << enc(ambiencePath)
          << " ambiencevol=" << ambienceVolume << " ambienceloop=" << (int)ambienceLooping
          << " musicfade=" << musicFadeIn << " ambiencefade=" << ambienceFadeIn
          << " fadeout=" << audioFadeOut << " defaultstate=" << enc(defaultMusicState) << "\n";
        for (size_t stateIndex = 0; stateIndex < musicStates.size(); ++stateIndex) {
            const auto& state = musicStates[stateIndex];
            f << "music_state index=" << stateIndex << " name=" << enc(state.name)
              << " fade=" << state.fadeSeconds << " random=" << (int)state.randomOrder << "\n";
            for (size_t trackIndex = 0; trackIndex < state.tracks.size(); ++trackIndex) {
                const auto& track = state.tracks[trackIndex];
                f << "music_track state=" << stateIndex << " index=" << trackIndex
                  << " path=" << enc(track.path) << " volume=" << track.volume
                  << " looping=" << (int)track.looping << "\n";
            }
        }
        for (size_t i = 0; i < ambienceLayers.size(); ++i) {
            const auto& layer = ambienceLayers[i];
            f << "ambience_layer index=" << i << " path=" << enc(layer.path)
              << " volume=" << layer.volume << " looping=" << (int)layer.looping << "\n";
        }
        std::vector<int> ids; ids.reserve(ents.size());
        for (const auto& item : ents) ids.push_back(item.first);
        std::sort(ids.begin(), ids.end());
        for (int k : ids) {
            const Entity& e = ents.at(k);
            f << "e id=" << e.id << " parent=" << e.parent << " owner=" << e.owner << " name=" << tok(e.name) << " type=" << tok(e.type)
              << " mesh=" << tok(e.mesh) << " script=" << tok(e.script) << " action=" << tok(e.action) << " target=" << tok(e.target)
              << " pos=" << s3(e.pos) << " rot=" << s3(e.rot) << " scale=" << s3(e.scale) << " color=" << s3(e.color)
              << " body=" << e.body << " dynamic=" << e.dynamic << " lockrot=" << e.lockrot << " mass=" << e.mass << " intensity=" << e.intensity << " range=" << e.range << " shadow=" << (int)e.shadow << " room=" << (int)e.room << " rgeom=" << (int)e.roomBooleanGeometry << " wall=" << e.wall << " stitch=" << (int)e.stitch << " icolor=" << s3(e.innerColor)
              << " shape=" << e.sides << "," << e.rings << "," << e.inner << "," << (int)e.smooth << "," << e.stairSteps << "," << e.stairStepHeight << "," << (int)e.stairRamp << "," << (int)e.stairSlantedUnderside
              << " pmesh=" << enc(e.playerMesh) << " pscript=" << enc(e.playerScript)
              << " pscale=" << s3(e.playerScale) << " pcolor=" << s3(e.playerColor)
              << " pbody=" << (int)e.playerBody << " pdynamic=" << (int)e.playerDynamic
              << " plockrot=" << (int)e.playerLockrot << " pcapsule=" << (int)e.playerCapsule << " pmass=" << e.playerMass
              << " pspeed=" << e.playerSpeed << " pjump=" << e.playerJump
              << " pstep=" << enc(e.playerFootsteps.path) << " pstepvol=" << e.playerFootsteps.volume
              << " prun=" << enc(e.playerRunning.path) << " prunvol=" << e.playerRunning.volume
              << " pjumpfx=" << enc(e.playerJumpAudio.path) << " pjumpvol=" << e.playerJumpAudio.volume
              << " pland=" << enc(e.playerLanding.path) << " plandvol=" << e.playerLanding.volume
              << " phurt=" << enc(e.playerHurt.path) << " phurtvol=" << e.playerHurt.volume
              << " pdeath=" << enc(e.playerDeath.path) << " pdeathvol=" << e.playerDeath.volume
              << " prespawn=" << enc(e.playerRespawn.path) << " prespawnvol=" << e.playerRespawn.volume
              << " paudmin=" << e.playerAudioMinDistance << " paudmax=" << e.playerAudioMaxDistance
              << " paudroll=" << e.playerAudioRolloff
              << " audio=" << enc(e.audioSource) << " abus=" << tok(e.audioBus)
              << " avol=" << e.audioVolume << " aloop=" << (int)e.audioLooping
              << " amin=" << e.audioMinDistance << " amax=" << e.audioMaxDistance
              << " aroll=" << e.audioRolloff
              << " tapath=" << enc(e.triggerAudioPath) << " tastate=" << enc(e.triggerMusicState)
              << " tabus=" << tok(e.triggerAudioBus) << " tavol=" << e.triggerAudioVolume
              << " tadelay=" << e.triggerAudioDelay << " tafade=" << e.triggerAudioFadeOut
              << " taloop=" << (int)e.triggerAudioLooping << " taspatial=" << (int)e.triggerAudioSpatial
              << " tastop=" << (int)e.triggerAudioStopOnExit << " taonce=" << (int)e.triggerAudioOnce;
              << " azone=" << (int)e.acousticZoneEnabled << " areverb=" << e.acousticReverb
              << " adecay=" << e.acousticDecay << " abl=" << e.acousticBlendDistance;
            for (int i = 0; i < 6; i++) if (!e.faces[i].empty()) f << " face" << i << "=" << layersStr(e.faces[i]);
            for (int i = 0; i < 6; i++) if (!e.innerFaces[i].empty()) f << " iface" << i << "=" << layersStr(e.innerFaces[i]);
            f << "\n";
            if (e.type == "spawn") {
                for (int i = 0; i < 9; ++i) {
                    const PlayerSlot& slot = e.playerSlots[i];
                    f << "pslot id=" << e.id << " index=" << i << " enabled=" << (int)slot.enabled
                      << " category=" << enc(slot.category) << " name=" << enc(slot.name)
                      << " mesh=" << enc(slot.mesh) << " script=" << enc(slot.script)
                      << " pos=" << s3(slot.pos) << " rot=" << s3(slot.rot)
                      << " scale=" << s3(slot.scale) << " color=" << s3(slot.color) << "\n";
                }
            }
            for (size_t surface = 0; surface < e.surfaceFaces.size(); ++surface)
                if (!e.surfaceFaces[surface].empty())
                    f << "sf id=" << e.id << " index=" << surface << " layers=" << layersStr(e.surfaceFaces[surface]) << "\n";
            for (size_t surface = 0; surface < e.surfaceProperties.size(); ++surface) {
                const SurfaceProperties& properties = e.surfaceProperties[surface];
                if (properties.type != "concrete" || std::abs(properties.friction - 1.f) > 1e-6f ||
                    !properties.normalMap.empty() || !properties.roughnessMap.empty() ||
                    std::abs(properties.roughness - 0.65f) > 1e-6f || std::abs(properties.reflectionStrength) > 1e-6f || properties.reflectionMode != 0 || !properties.reflectionHdri.empty() || properties.reflectionResolution != 256 || properties.reflectionAutoResolution || std::abs(properties.reflectionBlur) > 1e-6f || std::abs(properties.reflectionClipBias - 0.015f) > 1e-6f || !properties.displacementMap.empty() || !properties.specularMap.empty() ||
                    !properties.ambientMap.empty() || std::abs(properties.displacementScale - 0.05f) > 1e-6f)
                    f << "sp id=" << e.id << " index=" << surface
                      << " type=" << enc(properties.type) << " friction=" << properties.friction
                      << " normal=" << enc(properties.normalMap)
                      << " roughness=" << enc(properties.roughnessMap)
                      << " roughnessValue=" << properties.roughness
                      << " reflection=" << properties.reflectionStrength
                      << " reflectionMode=" << properties.reflectionMode
                      << " reflectionHdri=" << enc(properties.reflectionHdri)
                      << " reflectionResolution=" << properties.reflectionResolution
                      << " reflectionAutoResolution=" << (int)properties.reflectionAutoResolution
                      << " reflectionBlur=" << properties.reflectionBlur
                      << " reflectionClipBias=" << properties.reflectionClipBias
                      << " displacement=" << enc(properties.displacementMap)
                      << " specular=" << enc(properties.specularMap)
                      << " ambient=" << enc(properties.ambientMap)
                      << " displacementScale=" << properties.displacementScale << "\n";
            }
            if (!e.geometry.empty()) {
                f << "g id=" << e.id << " slots=";
                for (int i = 0; i < 6; ++i) { if (i) f << ","; f << e.geometryFirst[i] << "," << e.geometryCount[i]; }
                f << "\n";
                if (!e.geometrySurface.empty()) {
                    constexpr size_t SURFACE_CHUNK = 192;
                    for (size_t offset = 0; offset < e.geometrySurface.size(); offset += SURFACE_CHUNK) {
                        const size_t end = std::min(e.geometrySurface.size(), offset + SURFACE_CHUNK);
                        f << "gs id=" << e.id << " offset=" << offset << " data=";
                        for (size_t i = offset; i < end; ++i) { if (i != offset) f << ","; f << e.geometrySurface[i]; }
                        f << "\n";
                    }
                }
                constexpr size_t CHUNK = 192;
                for (size_t offset = 0; offset < e.geometry.size(); offset += CHUNK) {
                    const size_t end = std::min(e.geometry.size(), offset + CHUNK);
                    f << "g id=" << e.id << " offset=" << offset << " data=";
                    for (size_t i = offset; i < end; ++i) {
                        if (i != offset) f << ",";
                        char number[32]; std::snprintf(number, sizeof(number), "%.9g", e.geometry[i]); f << number;
                    }
                    f << "\n";
                }
            }
            if (e.roomBooleanGeometry) {
                f << "rg id=" << e.id << " slots=";
                for (int i = 0; i < 6; ++i) { if (i) f << ","; f << e.roomInnerGeometryFirst[i] << "," << e.roomInnerGeometryCount[i]; }
                f << "\n";
                if (!e.roomInnerGeometrySurface.empty()) {
                    constexpr size_t SURFACE_CHUNK = 192;
                    for (size_t offset = 0; offset < e.roomInnerGeometrySurface.size(); offset += SURFACE_CHUNK) {
                        const size_t end = std::min(e.roomInnerGeometrySurface.size(), offset + SURFACE_CHUNK);
                        f << "rgs id=" << e.id << " offset=" << offset << " data=";
                        for (size_t i = offset; i < end; ++i) { if (i != offset) f << ","; f << e.roomInnerGeometrySurface[i]; }
                        f << "\n";
                    }
                }
                constexpr size_t CHUNK = 192;
                for (size_t offset = 0; offset < e.roomInnerGeometry.size(); offset += CHUNK) {
                    const size_t end = std::min(e.roomInnerGeometry.size(), offset + CHUNK);
                    f << "rg id=" << e.id << " offset=" << offset << " data=";
                    for (size_t i = offset; i < end; ++i) {
                        if (i != offset) f << ",";
                        char number[32]; std::snprintf(number, sizeof(number), "%.9g", e.roomInnerGeometry[i]); f << number;
                    }
                    f << "\n";
                }
            }
        }
        return f.str();
    }
    bool save(const std::string& path) const {
        const vfs::fs::path outputPath = vfs::writablePath(path);
        if (outputPath.empty()) return false;
        std::error_code ec;
        if (!outputPath.parent_path().empty())
            vfs::fs::create_directories(outputPath.parent_path(), ec);
        if (ec) return false;
        std::ofstream f(outputPath, std::ios::binary);
        if (!f) return false;
        const std::string data = serialize();
        f.write(data.data(), (std::streamsize)data.size());
        return f.good();
    }

    // Runtime state is stored separately from the editable source scene.
    static std::string runtimeStatePath(const std::string& scenePath,
                                        const std::string& scope = "world") {
        // Scope is a single directory name (for example "world" or "server"),
        // never an arbitrary path supplied by scene data.
        if (scope.empty() || scope == "." || scope == ".." ||
            scope.find('/') != std::string::npos ||
            scope.find('\\') != std::string::npos) return {};
        const vfs::fs::path relative = vfs::fs::path(vfs::norm(scenePath)).lexically_normal();
        if (relative.empty() || relative == "." || relative.is_absolute() ||
            relative.has_root_name() || relative.has_root_directory()) return {};
        for (const auto& part : relative) if (part == "..") return {};
        return (vfs::fs::path("saves") / scope / relative).generic_string() + ".state";
    }

    // Save the current world snapshot without runtime-owned entities (players and attached objects).
    // The source .scene file is never modified by gameplay.
    bool saveRuntime(const std::string& path, const std::string& scope = "world") const {
        const std::string statePath = runtimeStatePath(path, scope);
        if (statePath.empty()) return false;
        Scene persistent = *this;
        std::unordered_set<int> transient;
        for (const auto& [id, entity] : persistent.ents)
            if (entity.owner >= 0) transient.insert(id);

        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& [id, entity] : persistent.ents) {
                if (!transient.count(id) && transient.count(entity.parent)) {
                    transient.insert(id);
                    changed = true;
                }
            }
        }
        for (int id : transient) persistent.ents.erase(id);
        return persistent.save(statePath);
    }

    // Load a saved runtime snapshot when available; otherwise load the original scene.
    bool loadRuntime(const std::string& path, const std::string& scope = "world") {
        const std::string statePath = runtimeStatePath(path, scope);
        if (statePath.empty()) return load(path);
        if (vfs::exists(statePath)) return load(statePath);
        return load(path);
    }
    bool load(const std::string& path) {
        std::string data; if (!vfs::read(path, data)) return false;   // с диска или из архива внутри exe
        std::istringstream f(data);
        *this = Scene(); std::string line;
        while (std::getline(f, line)) {
            std::istringstream s(line); std::string t; s >> t;
            if (t == "game") { s >> gameScript; gameScript = untok(gameScript); }
            else if (t == "next") { s >> nextScene; nextScene = untok(nextScene); }
            else if (t == "ambient") { std::string v; s >> v; ambient = v3(v); }
            else if (t == "sun") s >> sun;
            else if (t == "skybox") { int enabled = 0; std::string hdri; s >> enabled >> hdri; skyboxEnabled = enabled != 0; skyboxHdri = dec(hdri); }
            else if (t == "sundir") s >> sunYaw >> sunPitch;
            else if (t == "roomlight") { int on = 1; s >> on >> roomAmbient; lightIsolation = on != 0; }
            else if (t == "shadows") { int on = 1; s >> on >> shadowRes >> shadowDist; shadows = on != 0; }
            else if (t == "sceneaudio") {
                std::string w;
                while (s >> w) {
                    const auto p = w.find('=');
                    if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "music") musicPath = dec(v);
                    else if (k == "musicvol") musicVolume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "musicloop") musicLooping = v == "1";
                    else if (k == "ambience") ambiencePath = dec(v);
                    else if (k == "ambiencevol") ambienceVolume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "ambienceloop") ambienceLooping = v == "1";
                    else if (k == "musicfade") musicFadeIn = std::clamp(std::stof(v), 0.f, 30.f);
                    else if (k == "ambiencefade") ambienceFadeIn = std::clamp(std::stof(v), 0.f, 30.f);
                    else if (k == "fadeout") audioFadeOut = std::clamp(std::stof(v), 0.f, 30.f);
                    else if (k == "defaultstate") defaultMusicState = dec(v);
                }
            }
            else if (t == "music_state") {
                size_t index = musicStates.size();
                SceneMusicState state;
                std::string w;
                while (s >> w) {
                    const auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "index") index = static_cast<size_t>(std::stoul(v));
                    else if (k == "name") state.name = dec(v);
                    else if (k == "fade") state.fadeSeconds = std::clamp(std::stof(v), 0.f, 30.f);
                    else if (k == "random") state.randomOrder = v == "1";
                }
                if (index < 256) {
                    if (musicStates.size() <= index) musicStates.resize(index + 1);
                    musicStates[index] = std::move(state);
                }
            }
            else if (t == "music_track") {
                size_t stateIndex = musicStates.size(), trackIndex = 0;
                SceneMusicTrack track;
                std::string w;
                while (s >> w) {
                    const auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "state") stateIndex = static_cast<size_t>(std::stoul(v));
                    else if (k == "index") trackIndex = static_cast<size_t>(std::stoul(v));
                    else if (k == "path") track.path = dec(v);
                    else if (k == "volume") track.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "looping") track.looping = v == "1";
                }
                if (stateIndex < musicStates.size() && trackIndex < 1024) {
                    auto& tracks = musicStates[stateIndex].tracks;
                    if (tracks.size() <= trackIndex) tracks.resize(trackIndex + 1);
                    tracks[trackIndex] = std::move(track);
                }
            }
            else if (t == "ambience_layer") {
                size_t index = ambienceLayers.size();
                SceneAudioLayer layer;
                std::string w;
                while (s >> w) {
                    const auto p = w.find('=');
                    if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "index") index = static_cast<size_t>(std::stoul(v));
                    else if (k == "path") layer.path = dec(v);
                    else if (k == "volume") layer.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "looping") layer.looping = v == "1";
                }
                if (index < ambienceLayers.size()) ambienceLayers[index] = std::move(layer);
            }
            else if (t == "e") {
                Entity e; std::string w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") e.id = std::stoi(v); else if (k == "parent") e.parent = std::stoi(v); else if (k == "owner") e.owner = std::stoi(v);
                    else if (k == "name") e.name = untok(v); else if (k == "type") e.type = untok(v); else if (k == "mesh") e.mesh = untok(v);
                    else if (k == "script") e.script = untok(v); else if (k == "action") e.action = untok(v); else if (k == "target") e.target = untok(v);
                    else if (k == "pos") e.pos = v3(v); else if (k == "rot") e.rot = v3(v); else if (k == "scale") e.scale = v3(v); else if (k == "color") e.color = v3(v);
                    else if (k == "body") e.body = v == "1"; else if (k == "dynamic") e.dynamic = v == "1"; else if (k == "shadow") e.shadow = v == "1";
                    else if (k == "room") e.room = v == "1"; else if (k == "rgeom") e.roomBooleanGeometry = v == "1"; else if (k == "wall") e.wall = std::stof(v); else if (k == "stitch") e.stitch = v == "1"; else if (k == "icolor") e.innerColor = v3(v); else if (k == "lockrot") e.lockrot = v == "1";
                    else if (k == "mass") e.mass = std::stof(v); else if (k == "intensity") e.intensity = std::stof(v); else if (k == "range") e.range = std::stof(v);
                    else if (k == "shape") { int sm = 0, ramp = 0, slanted = 0; std::sscanf(v.c_str(), "%d,%d,%f,%d,%d,%f,%d,%d", &e.sides, &e.rings, &e.inner, &sm, &e.stairSteps, &e.stairStepHeight, &ramp, &slanted); e.smooth = sm != 0; e.stairRamp = ramp != 0; e.stairSlantedUnderside = slanted != 0; }
                    else if (k == "pmesh") e.playerMesh = dec(v); else if (k == "pscript") e.playerScript = dec(v);
                    else if (k == "pscale") e.playerScale = v3(v); else if (k == "pcolor") e.playerColor = v3(v);
                    else if (k == "pbody") e.playerBody = v == "1"; else if (k == "pdynamic") e.playerDynamic = v == "1";
                    else if (k == "plockrot") e.playerLockrot = v == "1"; else if (k == "pcapsule") e.playerCapsule = v == "1"; else if (k == "pmass") e.playerMass = std::stof(v);
                    else if (k == "pspeed") e.playerSpeed = std::stof(v); else if (k == "pjump") e.playerJump = std::stof(v);
                    else if (k == "pstep") e.playerFootsteps.path = dec(v); else if (k == "pstepvol") e.playerFootsteps.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "prun") e.playerRunning.path = dec(v); else if (k == "prunvol") e.playerRunning.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "pjumpfx") e.playerJumpAudio.path = dec(v); else if (k == "pjumpvol") e.playerJumpAudio.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "pland") e.playerLanding.path = dec(v); else if (k == "plandvol") e.playerLanding.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "phurt") e.playerHurt.path = dec(v); else if (k == "phurtvol") e.playerHurt.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "pdeath") e.playerDeath.path = dec(v); else if (k == "pdeathvol") e.playerDeath.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "prespawn") e.playerRespawn.path = dec(v); else if (k == "prespawnvol") e.playerRespawn.volume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "paudmin") e.playerAudioMinDistance = std::clamp(std::stof(v), 0.01f, 100000.f);
                    else if (k == "paudmax") e.playerAudioMaxDistance = std::clamp(std::stof(v), 0.02f, 100000.f);
                    else if (k == "paudroll") e.playerAudioRolloff = std::clamp(std::stof(v), 0.f, 10.f);
                    else if (k == "audio") e.audioSource = dec(v); else if (k == "abus") e.audioBus = untok(v);
                    else if (k == "avol") e.audioVolume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "aloop") e.audioLooping = v == "1";
                    else if (k == "amin") e.audioMinDistance = std::clamp(std::stof(v), 0.01f, 100000.f);
                    else if (k == "amax") e.audioMaxDistance = std::clamp(std::stof(v), 0.02f, 100000.f);
                    else if (k == "aroll") e.audioRolloff = std::clamp(std::stof(v), 0.f, 10.f);
                    else if (k == "tapath") e.triggerAudioPath = dec(v);
                    else if (k == "tastate") e.triggerMusicState = dec(v);
                    else if (k == "tabus") e.triggerAudioBus = untok(v);
                    else if (k == "tavol") e.triggerAudioVolume = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "tadelay") e.triggerAudioDelay = std::clamp(std::stof(v), 0.f, 60.f);
                    else if (k == "tafade") e.triggerAudioFadeOut = std::clamp(std::stof(v), 0.f, 30.f);
                    else if (k == "taloop") e.triggerAudioLooping = v == "1";
                    else if (k == "taspatial") e.triggerAudioSpatial = v == "1";
                    else if (k == "tastop") e.triggerAudioStopOnExit = v == "1";
                    else if (k == "taonce") e.triggerAudioOnce = v == "1";
                    else if (k == "azone") e.acousticZoneEnabled = v == "1";
                    else if (k == "areverb") e.acousticReverb = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "adecay") e.acousticDecay = std::clamp(std::stof(v), 0.f, 0.95f);
                    else if (k == "abl") e.acousticBlendDistance = std::clamp(std::stof(v), 0.f, 100.f);
                    else if (k.size() == 5 && k.compare(0, 4, "face") == 0 && k[4] >= '0' && k[4] <= '5') e.faces[k[4] - '0'] = parseLayers(v);
                    else if (k.size() == 6 && k.compare(0, 5, "iface") == 0 && k[5] >= '0' && k[5] <= '5') e.innerFaces[k[5] - '0'] = parseLayers(v);
                }
                ents[e.id] = e; if (e.id >= next) next = e.id + 1;
            }
            else if (t == "pslot") {
                int id = -1, index = -1; PlayerSlot slot; std::string w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "index") index = std::stoi(v);
                    else if (k == "enabled") slot.enabled = v == "1";
                    else if (k == "category") slot.category = dec(v);
                    else if (k == "name") slot.name = dec(v);
                    else if (k == "mesh") slot.mesh = dec(v);
                    else if (k == "script") slot.script = dec(v);
                    else if (k == "pos") slot.pos = v3(v);
                    else if (k == "rot") slot.rot = v3(v);
                    else if (k == "scale") slot.scale = v3(v);
                    else if (k == "color") slot.color = v3(v);
                }
                Entity* e = get(id);
                if (e && index >= 0 && index < 9) e->playerSlots[index] = std::move(slot);
            }
            else if (t == "sf") {
                int id = -1; size_t index = 0; std::string layers, w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "index") index = static_cast<size_t>(std::stoull(v));
                    else if (k == "layers") layers = v;
                }
                Entity* e = get(id);
                if (e && index < 1000000u && !layers.empty()) {
                    if (e->surfaceFaces.size() <= index) e->surfaceFaces.resize(index + 1);
                    e->surfaceFaces[index] = parseLayers(layers);
                }
            }
            else if (t == "sp") {
                int id = -1; size_t index = 0; SurfaceProperties properties; std::string w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "index") index = static_cast<size_t>(std::stoull(v));
                    else if (k == "type") properties.type = dec(v);
                    else if (k == "friction") properties.friction = std::clamp(std::stof(v), 0.f, 4.f);
                    else if (k == "normal") properties.normalMap = dec(v);
                    else if (k == "roughness") properties.roughnessMap = dec(v); // Legacy path, ignored by renderer.
                    else if (k == "roughnessValue") properties.roughness = std::clamp(std::stof(v), 0.04f, 1.f);
                    else if (k == "reflection") properties.reflectionStrength = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "reflectionMode") properties.reflectionMode = std::clamp(std::stoi(v), 0, 2);
                    else if (k == "reflectionHdri") properties.reflectionHdri = dec(v);
                    else if (k == "reflectionResolution") properties.reflectionResolution = std::clamp(std::stoi(v), 128, 1024);
                    else if (k == "reflectionAutoResolution") properties.reflectionAutoResolution = std::stoi(v) != 0;
                    else if (k == "reflectionBlur") properties.reflectionBlur = std::clamp(std::stof(v), 0.f, 1.f);
                    else if (k == "reflectionClipBias") properties.reflectionClipBias = std::clamp(std::stof(v), 0.f, 0.25f);
                    else if (k == "displacement") properties.displacementMap = dec(v);
                    else if (k == "specular") properties.specularMap = dec(v);
                    else if (k == "ambient") properties.ambientMap = dec(v);
                    else if (k == "displacementScale") properties.displacementScale = std::clamp(std::stof(v), 0.f, 2.f);
                }
                Entity* e = get(id);
                if (e && index < 1000000u) {
                    if (e->surfaceProperties.size() <= index) e->surfaceProperties.resize(index + 1);
                    e->surfaceProperties[index] = std::move(properties);
                }
            }
            else if (t == "gs") {
                int id = -1; size_t offset = 0; std::string values, w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "offset") offset = static_cast<size_t>(std::stoull(v));
                    else if (k == "data") values = v;
                }
                Entity* e = get(id);
                if (e && !values.empty()) {
                    auto parts = split(values, ',');
                    if (offset + parts.size() <= 10000000u) {
                        if (e->geometrySurface.size() < offset + parts.size()) e->geometrySurface.resize(offset + parts.size());
                        for (size_t i = 0; i < parts.size(); ++i) e->geometrySurface[offset + i] = std::stoi(parts[i]);
                    }
                }
            }
            else if (t == "rgs") {
                int id = -1; size_t offset = 0; std::string values, w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "offset") offset = static_cast<size_t>(std::stoull(v));
                    else if (k == "data") values = v;
                }
                Entity* e = get(id);
                if (e && !values.empty()) {
                    auto parts = split(values, ',');
                    if (offset + parts.size() <= 10000000u) {
                        if (e->roomInnerGeometrySurface.size() < offset + parts.size()) e->roomInnerGeometrySurface.resize(offset + parts.size());
                        for (size_t i = 0; i < parts.size(); ++i) e->roomInnerGeometrySurface[offset + i] = std::stoi(parts[i]);
                    }
                }
            }
            else if (t == "rg") {
                int id = -1; size_t offset = 0; std::string slots, values, w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "offset") offset = static_cast<size_t>(std::stoull(v));
                    else if (k == "slots") slots = v;
                    else if (k == "data") values = v;
                }
                Entity* e = get(id); if (!e) continue;
                e->roomBooleanGeometry = true;
                if (!slots.empty()) {
                    auto parts = split(slots, ',');
                    if (parts.size() == 12) for (int i = 0; i < 6; ++i) {
                        e->roomInnerGeometryFirst[i] = std::stoi(parts[i * 2]);
                        e->roomInnerGeometryCount[i] = std::stoi(parts[i * 2 + 1]);
                    }
                }
                if (!values.empty()) {
                    auto parts = split(values, ',');
                    if (offset + parts.size() > 10000000u) continue;
                    if (e->roomInnerGeometry.size() < offset + parts.size()) e->roomInnerGeometry.resize(offset + parts.size());
                    for (size_t i = 0; i < parts.size(); ++i) e->roomInnerGeometry[offset + i] = std::stof(parts[i]);
                }
            }
            else if (t == "g") {
                int id = -1; size_t offset = 0; std::string slots, values, w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue;
                    const std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "id") id = std::stoi(v);
                    else if (k == "offset") offset = (size_t)std::stoull(v);
                    else if (k == "slots") slots = v;
                    else if (k == "data") values = v;
                }
                Entity* e = get(id); if (!e) continue;
                if (!slots.empty()) {
                    auto parts = split(slots, ',');
                    if (parts.size() == 12) for (int i = 0; i < 6; ++i) {
                        e->geometryFirst[i] = std::stoi(parts[i * 2]);
                        e->geometryCount[i] = std::stoi(parts[i * 2 + 1]);
                    }
                }
                if (!values.empty()) {
                    auto parts = split(values, ',');
                    if (offset + parts.size() > 10000000u) continue;
                    if (e->geometry.size() < offset + parts.size()) e->geometry.resize(offset + parts.size());
                    for (size_t i = 0; i < parts.size(); ++i) e->geometry[offset + i] = std::stof(parts[i]);
                }
            }
            else if (t == "entity") {   // старый формат (v1) — чтобы не потерять прежние сцены
                Entity e; std::string n, m, sc;
                s >> e.id >> e.parent >> e.owner >> n >> m >> sc >> e.pos.x >> e.pos.y >> e.pos.z >> e.rot.x >> e.rot.y >> e.rot.z
                  >> e.scale.x >> e.scale.y >> e.scale.z >> e.color.r >> e.color.g >> e.color.b >> e.body >> e.dynamic >> e.mass;
                e.name = untok(n); e.mesh = untok(m); e.script = untok(sc);
                ents[e.id] = e; if (e.id >= next) next = e.id + 1;
            }
        }
        validateHierarchy();
        return true;
    }
};
