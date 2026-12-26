#pragma once
#include <GL/glew.h>
#include <glm/gtc/type_ptr.hpp>
#include <cstdio>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <limits>
#include "Scene.hpp"
#include "Mesh.hpp"
#include "Rooms.hpp"
#include "ResourceManager.hpp"

struct Renderer {
    GLuint prog = 0, depthProg = 0, skyboxProg = 0, skyboxVao = 0;
    std::unordered_map<std::string, GLuint> environmentCubemaps;
    struct EnvironmentBuild {
        std::shared_ptr<ResourceManager::DecodedHDRI> decoded;
        GLuint cube = 0;
        int nextFace = 0;
    };
    std::unordered_map<std::string, EnvironmentBuild> environmentBuilds;
    std::unordered_set<std::string> environmentFailures;
    // Skybox cubemaps are deliberately independent from material reflection environments.
    std::unordered_map<std::string, GLuint> skyboxCubemaps;
    std::unordered_map<std::string, EnvironmentBuild> skyboxBuilds;
    std::unordered_set<std::string> skyboxFailures;
    struct PlanarTarget { GLuint fbo = 0, color = 0, depth = 0; int width = 0, height = 0; glm::mat4 vp{1.f}; uint64_t lastFrame = 0, lastCaptureFrame = 0; uint64_t cameraHash = 0, sceneHash = 0; int autoResolution = 0, pendingAutoResolution = 0, pendingAutoFrames = 0; };
    std::unordered_map<uint64_t, PlanarTarget> planarTargets;
    uint64_t planarFrame = 0;
    // Динамические тени: карта глубины солнца и две кубические карты для ближайших ламп (пересчитываются каждый кадр)
    GLuint sunFbo = 0, sunTex = 0, pFbo = 0, pCube[4] = {0, 0, 0, 0}; int sunRes = 0; static constexpr int pRes = 512;
    using GLMesh = ResourceManager::GLMesh;
    struct RoomGpuEntry { GLMesh mesh; uint64_t geometryHash = 0, lastSeen = 0; };
    struct RoomGpuUpload { GLMesh mesh; uint64_t geometryHash = 0, lastSeen = 0; size_t nextFloat = 0; };
    struct MeshGpuUpload { GLMesh mesh; size_t nextFloat = 0, totalFloats = 0; };
    std::unordered_map<std::string, MeshGpuUpload> meshUploads;
    std::unordered_map<uint64_t, RoomGpuUpload> roomUploads;
    ResourceManager resources;
    std::unordered_map<uint64_t, RoomGpuEntry> roomGL; // стабильный ключ корзины -> переиспользуемый GPU-буфер
    std::unordered_map<GLuint, std::unordered_map<std::string, GLint>> uniformCache; // program -> uniform name -> location

    GLint uniform(GLuint program, const char* name) {
        auto& uniforms = uniformCache[program];
        auto it = uniforms.find(name);
        if (it != uniforms.end()) return it->second;
        GLint location = glGetUniformLocation(program, name);
        uniforms.emplace(name, location);
        return location;
    }

    static GLuint compile(GLenum type, const char* src) {
        GLuint s = glCreateShader(type); glShaderSource(s, 1, &src, nullptr); glCompileShader(s);
        GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char log[1024]; glGetShaderInfoLog(s, 1024, nullptr, log); std::fprintf(stderr, "[gl] %s\n", log); }
        return s;
    }

    GLuint texture(const std::string& path) { return resources.texture(path); }
    GLMesh& gl(const MeshData& md) { return resources.mesh(md); }
    GLMesh& roomMesh(const RoomData& rd, size_t i) {
        const RoomBucket& b = rd.buckets[i];
        auto pending = roomUploads.find(b.cacheKey);
        if (pending != roomUploads.end()) {
            if (pending->second.mesh.vbo) glDeleteBuffers(1, &pending->second.mesh.vbo);
            if (pending->second.mesh.vao) glDeleteVertexArrays(1, &pending->second.mesh.vao);
            roomUploads.erase(pending);
        }
        auto it = roomGL.find(b.cacheKey);
        if (it != roomGL.end()) {
            if (it->second.geometryHash == b.geometryHash) {
                it->second.lastSeen = rd.version;
                return it->second.mesh;
            }
            if (it->second.mesh.vbo) glDeleteBuffers(1, &it->second.mesh.vbo);
            if (it->second.mesh.vao) glDeleteVertexArrays(1, &it->second.mesh.vao);
            roomGL.erase(it);
        }

        GLMesh g; g.verts = (int)b.v.size() / 8;
        glGenVertexArrays(1, &g.vao); glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao); glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, b.v.size() * sizeof(float), b.v.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0);  glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12); glEnableVertexAttribArray(1);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24); glEnableVertexAttribArray(2);
        auto inserted = roomGL.emplace(b.cacheKey, RoomGpuEntry{g, b.geometryHash, rd.version});
        return inserted.first->second.mesh;
    }

    // Upload one room bucket over multiple frames. The buffer is published to roomGL
    // only after every vertex has reached the GPU, so rendering never sees partial data.
    bool prepareRoomMeshStep(const RoomData& rd, size_t i, size_t maxFloats = 262144) {
        if (i >= rd.buckets.size()) return true;
        const RoomBucket& b = rd.buckets[i];
        auto ready = roomGL.find(b.cacheKey);
        if (ready != roomGL.end()) {
            if (ready->second.geometryHash == b.geometryHash) {
                ready->second.lastSeen = rd.version;
                return true;
            }
            if (ready->second.mesh.vbo) glDeleteBuffers(1, &ready->second.mesh.vbo);
            if (ready->second.mesh.vao) glDeleteVertexArrays(1, &ready->second.mesh.vao);
            roomGL.erase(ready);
        }

        auto it = roomUploads.find(b.cacheKey);
        if (it == roomUploads.end() || it->second.geometryHash != b.geometryHash) {
            if (it != roomUploads.end()) {
                if (it->second.mesh.vbo) glDeleteBuffers(1, &it->second.mesh.vbo);
                if (it->second.mesh.vao) glDeleteVertexArrays(1, &it->second.mesh.vao);
                roomUploads.erase(it);
            }
            RoomGpuUpload upload;
            upload.geometryHash = b.geometryHash;
            upload.lastSeen = rd.version;
            upload.mesh.verts = (int)b.v.size() / 8;
            glGenVertexArrays(1, &upload.mesh.vao);
            glGenBuffers(1, &upload.mesh.vbo);
            glBindVertexArray(upload.mesh.vao);
            glBindBuffer(GL_ARRAY_BUFFER, upload.mesh.vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(b.v.size() * sizeof(float)), nullptr, GL_STATIC_DRAW);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0); glEnableVertexAttribArray(0);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12); glEnableVertexAttribArray(1);
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24); glEnableVertexAttribArray(2);
            it = roomUploads.emplace(b.cacheKey, std::move(upload)).first;
        }

        RoomGpuUpload& upload = it->second;
        upload.lastSeen = rd.version;
        const size_t totalFloats = b.v.size();
        const size_t remaining = totalFloats - upload.nextFloat;
        const size_t chunkFloats = std::min(remaining, std::max<size_t>(8, maxFloats / 8 * 8));
        if (chunkFloats) {
            glBindBuffer(GL_ARRAY_BUFFER, upload.mesh.vbo);
            glBufferSubData(GL_ARRAY_BUFFER,
                (GLintptr)(upload.nextFloat * sizeof(float)),
                (GLsizeiptr)(chunkFloats * sizeof(float)),
                b.v.data() + upload.nextFloat);
            upload.nextFloat += chunkFloats;
        }
        if (upload.nextFloat < totalFloats) return false;

        auto inserted = roomGL.emplace(b.cacheKey,
            RoomGpuEntry{upload.mesh, upload.geometryHash, rd.version});
        upload.mesh.vao = 0;
        upload.mesh.vbo = 0;
        roomUploads.erase(it);
        return inserted.first != roomGL.end();
    }
    bool prepareMeshStep(const MeshData& md, size_t maxFloats = 262144) {
        auto ready = resources.meshes.find(md.key);
        if (ready != resources.meshes.end()) {
            ready->second.lastUsedFrame = resources.frame;
            auto pending = meshUploads.find(md.key);
            if (pending != meshUploads.end()) {
                if (pending->second.mesh.vbo) glDeleteBuffers(1, &pending->second.mesh.vbo);
                if (pending->second.mesh.vao) glDeleteVertexArrays(1, &pending->second.mesh.vao);
                meshUploads.erase(pending);
            }
            return true;
        }
        if (md.v.empty()) { resources.meshes.emplace(md.key, GLMesh{}); return true; }

        auto it = meshUploads.find(md.key);
        if (it == meshUploads.end()) {
            MeshGpuUpload upload;
            upload.totalFloats = md.v.size();
            upload.mesh.verts = (int)(md.v.size() / 8);
            upload.mesh.lastUsedFrame = resources.frame;
            glGenVertexArrays(1, &upload.mesh.vao);
            glGenBuffers(1, &upload.mesh.vbo);
            glBindVertexArray(upload.mesh.vao);
            glBindBuffer(GL_ARRAY_BUFFER, upload.mesh.vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(md.v.size() * sizeof(float)), nullptr, GL_STATIC_DRAW);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0); glEnableVertexAttribArray(0);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12); glEnableVertexAttribArray(1);
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24); glEnableVertexAttribArray(2);
            it = meshUploads.emplace(md.key, std::move(upload)).first;
        }
        MeshGpuUpload& upload = it->second;
        const size_t remaining = upload.totalFloats - upload.nextFloat;
        const size_t chunkFloats = std::min(remaining, std::max<size_t>(8, maxFloats / 8 * 8));
        if (chunkFloats) {
            glBindBuffer(GL_ARRAY_BUFFER, upload.mesh.vbo);
            glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(upload.nextFloat * sizeof(float)),
                (GLsizeiptr)(chunkFloats * sizeof(float)), md.v.data() + upload.nextFloat);
            upload.nextFloat += chunkFloats;
        }
        if (upload.nextFloat < upload.totalFloats) return false;
        upload.mesh.lastUsedFrame = resources.frame;
        auto inserted = resources.meshes.emplace(md.key, upload.mesh);
        if (!inserted.second) {
            if (upload.mesh.vbo) glDeleteBuffers(1, &upload.mesh.vbo);
            if (upload.mesh.vao) glDeleteVertexArrays(1, &upload.mesh.vao);
        }
        upload.mesh.vao = 0; upload.mesh.vbo = 0;
        meshUploads.erase(it);
        return true;
    }

    void reload(const std::string& path) {
        const std::string key = vfs::norm(path);
        resources.reload(key);
        auto it = environmentCubemaps.find(key);
        if (it != environmentCubemaps.end()) { if (it->second) glDeleteTextures(1, &it->second); environmentCubemaps.erase(it); }
        auto build = environmentBuilds.find(key);
        if (build != environmentBuilds.end()) {
            if (build->second.cube) glDeleteTextures(1, &build->second.cube);
            environmentBuilds.erase(build);
        }
        environmentFailures.erase(key);
        auto skybox = skyboxCubemaps.find(key);
        if (skybox != skyboxCubemaps.end()) { if (skybox->second) glDeleteTextures(1, &skybox->second); skyboxCubemaps.erase(skybox); }
        auto skyboxBuild = skyboxBuilds.find(key);
        if (skyboxBuild != skyboxBuilds.end()) { if (skyboxBuild->second.cube) glDeleteTextures(1, &skyboxBuild->second.cube); skyboxBuilds.erase(skyboxBuild); }
        skyboxFailures.erase(key);
    }

    // Non-blocking lookup used by rendering. Scene preparation performs the actual
    // cubemap conversion in bounded face-sized steps.
    GLuint environmentCubemap(const std::string& path) {
        const std::string key = vfs::norm(path);
        auto found = environmentCubemaps.find(key);
        if (found != environmentCubemaps.end()) return found->second;
        if (environmentFailures.count(key)) return 0;

        // Also support HDRI assigned after the scene's initial preparation
        // (for example, while editing material properties in the viewport).
        resources.requestHDRIDecode(key);
        prepareEnvironmentStep(key);

        found = environmentCubemaps.find(key);
        return found != environmentCubemaps.end() ? found->second : 0;
    }

    void requestEnvironmentPreparation(const std::string& path) {
        if (path.empty()) return;
        const std::string key = vfs::norm(path);
        if (environmentCubemaps.find(key) != environmentCubemaps.end() ||
            environmentFailures.count(key)) return;
        resources.requestHDRIDecode(key);
    }

    float environmentPreparationProgress(const std::string& path) const {
        if (path.empty()) return 0.f;
        const std::string key = vfs::norm(path);
        if (environmentCubemaps.find(key) != environmentCubemaps.end() ||
            environmentFailures.count(key)) return 1.f;
        auto it = environmentBuilds.find(key);
        return it == environmentBuilds.end()
            ? 0.f
            : std::clamp((float)it->second.nextFace / 6.f, 0.f, 1.f);
    }

    bool environmentPreparationFailed(const std::string& path) const {
        return !path.empty() && environmentFailures.count(vfs::norm(path)) != 0;
    }

    // Converts at most one cubemap face per call. All OpenGL calls stay on the
    // render thread; the panorama itself is decoded by ResourceManager's worker.
    bool prepareEnvironmentStep(const std::string& path) {
        const std::string key = vfs::norm(path);
        if (environmentCubemaps.find(key) != environmentCubemaps.end()) return true;

        auto buildIt = environmentBuilds.find(key);
        if (buildIt == environmentBuilds.end()) {
            auto decoded = resources.takeDecodedHDRI(key);
            if (!decoded) return false;
            if (!decoded->valid || decoded->width < 4 || decoded->height < 2) {
                std::fprintf(stderr, "[reflection] invalid panorama: %s\\n", key.c_str());
                environmentFailures.insert(key);
                return true;
            }
            EnvironmentBuild build;
            build.decoded = std::move(decoded);
            glGenTextures(1, &build.cube);
            glBindTexture(GL_TEXTURE_CUBE_MAP, build.cube);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            buildIt = environmentBuilds.emplace(key, std::move(build)).first;
        }

        EnvironmentBuild& build = buildIt->second;
        const int w = build.decoded->width;
        const int h = build.decoded->height;
        const float* pixels = build.decoded->pixels.data();
        constexpr int faceSize = 256;
        const int face = build.nextFace;
        std::vector<float> facePixels((size_t)faceSize * faceSize * 3);
        auto sample = [&](float u, float v, int channel) -> float {
            u -= std::floor(u);
            v = std::clamp(v, 0.f, 1.f);
            const float fx = u * (float)(w - 1), fy = (1.f - v) * (float)(h - 1);
            const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
            const int x1 = (x0 + 1) % w, y1 = std::min(y0 + 1, h - 1);
            const float tx = fx - x0, ty = fy - y0;
            auto at = [&](int x, int y) { return pixels[((size_t)y * w + x) * 3 + channel]; };
            return (at(x0,y0)*(1.f-tx)+at(x1,y0)*tx)*(1.f-ty) +
                   (at(x0,y1)*(1.f-tx)+at(x1,y1)*tx)*ty;
        };
        for (int y = 0; y < faceSize; ++y) for (int x = 0; x < faceSize; ++x) {
            const float u = 2.f * ((x + 0.5f) / faceSize) - 1.f;
            const float v = 2.f * ((y + 0.5f) / faceSize) - 1.f;
            glm::vec3 d;
            switch (face) {
                case 0: d = { 1.f, -v, -u}; break;
                case 1: d = {-1.f, -v,  u}; break;
                case 2: d = { u,  1.f,  v}; break;
                case 3: d = { u, -1.f, -v}; break;
                case 4: d = { u, -v,  1.f}; break;
                default:d = {-u, -v, -1.f}; break;
            }
            d = glm::normalize(d);
            const float pu = std::atan2(d.z, d.x) * 0.15915494309189535f + 0.5f;
            const float pv = std::asin(std::clamp(d.y, -1.f, 1.f)) * 0.3183098861837907f + 0.5f;
            const size_t index = ((size_t)y * faceSize + x) * 3;
            for (int channel = 0; channel < 3; ++channel)
                facePixels[index + channel] = sample(pu, pv, channel);
        }

        glBindTexture(GL_TEXTURE_CUBE_MAP, build.cube);
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB16F,
                     faceSize, faceSize, 0, GL_RGB, GL_FLOAT, facePixels.data());
        ++build.nextFace;
        if (build.nextFace < 6) return false;

        glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
        environmentCubemaps.emplace(key, build.cube);
        build.cube = 0;
        environmentBuilds.erase(buildIt);
        return true;
    }


    GLuint skyboxCubemap(const std::string& path) {
        if (path.empty()) return 0;
        const std::string key = vfs::norm(path);
        auto found = skyboxCubemaps.find(key);
        if (found != skyboxCubemaps.end()) return found->second;
        if (skyboxFailures.count(key)) return 0;
        resources.requestHDRIDecode(key);
        prepareSkyboxStep(key);
        found = skyboxCubemaps.find(key);
        return found != skyboxCubemaps.end() ? found->second : 0;
    }

    void requestSkyboxPreparation(const std::string& path) {
        if (path.empty()) return;
        const std::string key = vfs::norm(path);
        if (skyboxCubemaps.count(key) || skyboxFailures.count(key)) return;
        resources.requestHDRIDecode(key);
    }

    float skyboxPreparationProgress(const std::string& path) const {
        if (path.empty()) return 0.f;
        const std::string key = vfs::norm(path);
        if (skyboxCubemaps.count(key) || skyboxFailures.count(key)) return 1.f;
        auto it = skyboxBuilds.find(key);
        return it == skyboxBuilds.end() ? 0.f :
            std::clamp((float)it->second.nextFace / 6.f, 0.f, 1.f);
    }

    bool skyboxPreparationFailed(const std::string& path) const {
        return !path.empty() && skyboxFailures.count(vfs::norm(path)) != 0;
    }

    bool prepareSkyboxStep(const std::string& path) {
        const std::string key = vfs::norm(path);
        if (skyboxCubemaps.find(key) != skyboxCubemaps.end()) return true;

        auto buildIt = skyboxBuilds.find(key);
        if (buildIt == skyboxBuilds.end()) {
            auto decoded = resources.takeDecodedHDRI(key);
            if (!decoded) return false;
            if (!decoded->valid || decoded->width < 4 || decoded->height < 2) {
                std::fprintf(stderr, "[skybox] invalid panorama: %s\\n", key.c_str());
                skyboxFailures.insert(key);
                return true;
            }
            EnvironmentBuild build;
            build.decoded = std::move(decoded);
            glGenTextures(1, &build.cube);
            glBindTexture(GL_TEXTURE_CUBE_MAP, build.cube);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            buildIt = skyboxBuilds.emplace(key, std::move(build)).first;
        }

        EnvironmentBuild& build = buildIt->second;
        const int w = build.decoded->width;
        const int h = build.decoded->height;
        const float* pixels = build.decoded->pixels.data();
        constexpr int faceSize = 256;
        const int face = build.nextFace;
        std::vector<float> facePixels((size_t)faceSize * faceSize * 3);
        auto sample = [&](float u, float v, int channel) -> float {
            u -= std::floor(u);
            v = std::clamp(v, 0.f, 1.f);
            const float fx = u * (float)(w - 1), fy = (1.f - v) * (float)(h - 1);
            const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
            const int x1 = (x0 + 1) % w, y1 = std::min(y0 + 1, h - 1);
            const float tx = fx - x0, ty = fy - y0;
            auto at = [&](int x, int y) { return pixels[((size_t)y * w + x) * 3 + channel]; };
            return (at(x0,y0)*(1.f-tx)+at(x1,y0)*tx)*(1.f-ty) +
                   (at(x0,y1)*(1.f-tx)+at(x1,y1)*tx)*ty;
        };
        for (int y = 0; y < faceSize; ++y) for (int x = 0; x < faceSize; ++x) {
            const float u = 2.f * ((x + 0.5f) / faceSize) - 1.f;
            const float v = 2.f * ((y + 0.5f) / faceSize) - 1.f;
            glm::vec3 d;
            switch (face) {
                case 0: d = { 1.f, -v, -u}; break;
                case 1: d = {-1.f, -v,  u}; break;
                case 2: d = { u,  1.f,  v}; break;
                case 3: d = { u, -1.f, -v}; break;
                case 4: d = { u, -v,  1.f}; break;
                default:d = {-u, -v, -1.f}; break;
            }
            d = glm::normalize(d);
            const float pu = std::atan2(d.z, d.x) * 0.15915494309189535f + 0.5f;
            const float pv = std::asin(std::clamp(d.y, -1.f, 1.f)) * 0.3183098861837907f + 0.5f;
            const size_t index = ((size_t)y * faceSize + x) * 3;
            for (int channel = 0; channel < 3; ++channel)
                facePixels[index + channel] = sample(pu, pv, channel);
        }

        glBindTexture(GL_TEXTURE_CUBE_MAP, build.cube);
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB16F,
                     faceSize, faceSize, 0, GL_RGB, GL_FLOAT, facePixels.data());
        ++build.nextFace;
        if (build.nextFace < 6) return false;

        glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
        skyboxCubemaps.emplace(key, build.cube);
        build.cube = 0;
        skyboxBuilds.erase(buildIt);
        return true;
    }

    // Incremental shadow target allocation: one cubemap face per preparation step.
    int shadowCubeFacesReady = 0;

    bool prepareShadowMapsStep(int res) {
        res = std::clamp(res, 512, 4096);
        if (!pFbo) {
            glGenFramebuffers(1, &pFbo);
            glGenTextures(4, pCube);
            shadowCubeFacesReady = 0;
            for (int k = 0; k < 4; ++k) {
                glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[k]);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            }
        }

        if (shadowCubeFacesReady < 24) {
            const int cube = shadowCubeFacesReady / 6;
            const int face = shadowCubeFacesReady % 6;
            glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[cube]);
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_DEPTH_COMPONENT24,
                         pRes, pRes, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            ++shadowCubeFacesReady;
            if (shadowCubeFacesReady < 24) {
                glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
                return false;
            }
            glBindFramebuffer(GL_FRAMEBUFFER, pFbo);
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }

        if (res != sunRes) {
            if (sunTex) glDeleteTextures(1, &sunTex);
            glGenTextures(1, &sunTex);
            glBindTexture(GL_TEXTURE_2D, sunTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, res, res, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
            float border[4] = {1, 1, 1, 1};
            glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            if (!sunFbo) glGenFramebuffers(1, &sunFbo);
            glBindFramebuffer(GL_FRAMEBUFFER, sunFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sunTex, 0);
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                std::fprintf(stderr, "[gl] shadow framebuffer incomplete\n");
            sunRes = res;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        return true;
    }

    float shadowMapsPreparationProgress(int res) const {
        res = std::clamp(res, 512, 4096);
        if (!pFbo) return 0.f;
        const float sunReady = sunRes == res ? 1.f : 0.f;
        return std::clamp(((float)std::min(shadowCubeFacesReady, 24) + sunReady) / 25.f, 0.f, 1.f);
    }

    // Synchronous fallback for normal rendering. Scene preparation uses the step API above.
    void ensureShadowMaps(int res) {
        while (!prepareShadowMapsStep(res)) {}
    }


    struct ScenePrepareTask {
        enum class Type { Mesh, Texture, Environment, Skybox, RoomMesh, ShadowMaps } type;
        Entity* entity = nullptr;
        RoomData* rooms = nullptr;
        size_t index = 0;
        std::string path;
        const MeshData* meshData = nullptr;
    };
    Scene* scenePrepareTarget = nullptr;
    std::vector<ScenePrepareTask> scenePrepareTasks;
    size_t scenePrepareCursor = 0;
    std::vector<uint8_t> scenePrepareDone;
    size_t scenePrepareCompleted = 0;

    // Build a lightweight work list first. Actual decoding and GPU uploads are performed
    // incrementally by prepareSceneStep(), on the render thread.
    void beginScenePreparation(Scene& s) {
        scenePrepareTarget = &s;
        scenePrepareTasks.clear();
        scenePrepareCursor = 0;
        scenePrepareCompleted = 0;
        scenePrepareDone.clear();
        resources.beginFrame();

        std::unordered_set<std::string> texturePaths;
        std::unordered_set<std::string> environmentPaths;
        auto addTexture = [&](const std::string& path) {
            if (!path.empty()) {
                const std::string key = vfs::norm(path);
                if (texturePaths.insert(key).second)
                    scenePrepareTasks.push_back({ScenePrepareTask::Type::Texture, nullptr, nullptr, 0, key});
            }
        };
        auto addLayers = [&](const std::vector<Layer>& layers) {
            for (const Layer& layer : layers) addTexture(layer.tex);
        };

        for (auto& [id, entity] : s.ents) {
            if (entity.type == "mesh" && entity.mesh != "none" && !entity.room)
                scenePrepareTasks.push_back({ScenePrepareTask::Type::Mesh, &entity, nullptr, 0, {}});
            for (const auto& face : entity.faces) addLayers(face);
            for (const auto& face : entity.innerFaces) addLayers(face);
            for (const auto& surface : entity.surfaceFaces) addLayers(surface);
            for (const SurfaceProperties& properties : entity.surfaceProperties) {
                addTexture(properties.normalMap);
                addTexture(properties.roughnessMap);
                addTexture(properties.displacementMap);
                addTexture(properties.specularMap);
                addTexture(properties.ambientMap);
                if (properties.reflectionMode == 1 && !properties.reflectionHdri.empty()) {
                    const std::string key = vfs::norm(properties.reflectionHdri);
                    if (environmentPaths.insert(key).second)
                        scenePrepareTasks.push_back({ScenePrepareTask::Type::Environment, nullptr, nullptr, 0, key});
                }
            }
        }

        if (s.skyboxEnabled && !s.skyboxHdri.empty()) {
            const std::string key = vfs::norm(s.skyboxHdri);
            scenePrepareTasks.push_back({ScenePrepareTask::Type::Skybox, nullptr, nullptr, 0, key});
        }

        if (s.rooms) {
            for (size_t i = 0; i < s.rooms->buckets.size(); ++i)
                scenePrepareTasks.push_back({ScenePrepareTask::Type::RoomMesh, nullptr, s.rooms.get(), i, {}});
        }
        if (s.shadows)
            scenePrepareTasks.push_back({ScenePrepareTask::Type::ShadowMaps, nullptr, nullptr, 0, {}});

        scenePrepareDone.assign(scenePrepareTasks.size(), 0);
        for (const ScenePrepareTask& task : scenePrepareTasks) {
            if (task.type == ScenePrepareTask::Type::Texture)
                resources.requestTextureDecode(task.path);
            else if (task.type == ScenePrepareTask::Type::Environment || task.type == ScenePrepareTask::Type::Skybox)
                resources.requestHDRIDecode(task.path);
        }
    }

    // Returns true when all scene resources are ready. Texture rows and mip levels,
    // as well as HDRI cubemap faces, are processed in bounded per-frame steps.
    bool prepareSceneStep(Scene& s, size_t maxTasks = 1) {
        if (scenePrepareTarget != &s) beginScenePreparation(s);
        size_t processed = 0;
        const size_t budget = std::max<size_t>(1, maxTasks);
        for (size_t i = 0; i < scenePrepareTasks.size() && processed < budget; ++i) {
            if (scenePrepareDone[i]) continue;
            ScenePrepareTask& task = scenePrepareTasks[i];
            switch (task.type) {
                case ScenePrepareTask::Type::Mesh:
                    if (task.entity) {
                        if (!task.meshData) {
                            task.meshData = &getMesh(*task.entity);
                            task.path = task.meshData->key;
                        }
                        if (!prepareMeshStep(*task.meshData)) { ++processed; continue; }
                    }
                    break;
                case ScenePrepareTask::Type::Texture:
                    if (!resources.uploadDecodedTexture(task.path)) {
                        if (resources.textureUploadProgress(task.path) > 0.f) ++processed;
                        continue;
                    }
                    break;
                case ScenePrepareTask::Type::Environment:
                    if (!prepareEnvironmentStep(task.path)) {
                        auto it = environmentBuilds.find(task.path);
                        if (it != environmentBuilds.end()) ++processed;
                        continue;
                    }
                    break;
                case ScenePrepareTask::Type::Skybox:
                    if (!prepareSkyboxStep(task.path)) {
                        auto it = skyboxBuilds.find(task.path);
                        if (it != skyboxBuilds.end()) ++processed;
                        continue;
                    }
                    break;
                case ScenePrepareTask::Type::RoomMesh:
                    if (task.rooms && !prepareRoomMeshStep(*task.rooms, task.index)) {
                        ++processed;
                        continue;
                    }
                    break;
                case ScenePrepareTask::Type::ShadowMaps:
                    if (s.shadows && !prepareShadowMapsStep(s.shadowRes)) {
                        ++processed;
                        continue;
                    }
                    break;
            }
            scenePrepareDone[i] = 1;
            ++scenePrepareCompleted;
            ++processed;
        }
        scenePrepareCursor = scenePrepareCompleted;
        return scenePrepareCompleted >= scenePrepareTasks.size();
    }

    float scenePreparationProgress() const {
        if (scenePrepareTasks.empty()) return scenePrepareTarget ? 1.f : 0.f;
        float partial = 0.f;
        for (size_t i = 0; i < scenePrepareTasks.size(); ++i) {
            if (scenePrepareDone[i]) continue;
            const ScenePrepareTask& task = scenePrepareTasks[i];
            if (task.type == ScenePrepareTask::Type::Mesh && !task.path.empty()) {
                auto upload = meshUploads.find(task.path);
                if (upload != meshUploads.end() && upload->second.totalFloats > 0)
                    partial += std::clamp((float)upload->second.nextFloat / (float)upload->second.totalFloats, 0.f, 1.f);
            } else if (task.type == ScenePrepareTask::Type::Environment) {
                auto it = environmentBuilds.find(task.path);
                if (it != environmentBuilds.end())
                    partial += (float)it->second.nextFace / 6.f;
            } else if (task.type == ScenePrepareTask::Type::Skybox) {
                auto it = skyboxBuilds.find(task.path);
                if (it != skyboxBuilds.end()) partial += (float)it->second.nextFace / 6.f;
            } else if (task.type == ScenePrepareTask::Type::Texture) {
                partial += resources.textureUploadProgress(task.path);
            } else if (task.type == ScenePrepareTask::Type::RoomMesh && task.rooms &&
                       task.index < task.rooms->buckets.size()) {
                const RoomBucket& bucket = task.rooms->buckets[task.index];
                auto upload = roomUploads.find(bucket.cacheKey);
                if (upload != roomUploads.end() && !bucket.v.empty())
                    partial += std::clamp((float)upload->second.nextFloat /
                                          (float)bucket.v.size(), 0.f, 1.f);
            } else if (task.type == ScenePrepareTask::Type::ShadowMaps && scenePrepareTarget) {
                partial += shadowMapsPreparationProgress(scenePrepareTarget->shadowRes);
            }
        }
        return std::clamp(((float)scenePrepareCompleted + partial) /
                          (float)scenePrepareTasks.size(), 0.f, 1.f);
    }

    void init() {
        const char* vs = R"(#version 330 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aN; layout(location=2) in vec2 aUV;
uniform mat4 uM; uniform mat3 uN; uniform mat4 uVP; uniform vec4 uClipPlane; uniform float uClipEnabled;
uniform sampler2D uDisplacementMap; uniform float uHasDisplacementMap; uniform float uDisplacementScale;
uniform vec2 uSurfaceUVScale; uniform vec2 uSurfaceUVOffset; uniform float uSurfaceUVRotation;
out vec3 vN; out vec3 vP; out vec2 vUV;
vec2 materialUV(vec2 uv){ vec2 p=uv*uSurfaceUVScale; float a=radians(uSurfaceUVRotation); if(abs(a)>1e-6){ float cs=cos(a), sn=sin(a); mat2 r=mat2(cs,-sn,sn,cs); p= uSurfaceUVScale*0.5 + r*(p-uSurfaceUVScale*0.5); } return p+uSurfaceUVOffset; }
void main(){ vec3 localPos=aPos; if(uHasDisplacementMap>0.5){ float h=textureLod(uDisplacementMap,materialUV(aUV),0.0).r; localPos += normalize(aN)*(h*uDisplacementScale); } vec4 w=uM*vec4(localPos,1); vP=w.xyz; vN=normalize(uN*aN); vUV=aUV; gl_ClipDistance[0] = uClipEnabled > 0.5 ? dot(w, uClipPlane) : 1.0; gl_Position=uVP*w; })";
        const char* fs = R"(#version 330 core
in vec3 vN; in vec3 vP; in vec2 vUV; layout(location=0) out vec4 o;
uniform vec3 uColor; uniform float uHL; uniform vec3 uCam; uniform float uUnlit;
uniform vec3 uAmbient; uniform float uSun;
uniform int uNL; uniform vec3 uLP[8]; uniform vec3 uLC[8]; uniform float uLR[8];
// динамические тени
uniform sampler2DShadow uSunShadow; uniform samplerCubeShadow uPCube0; uniform samplerCubeShadow uPCube1; uniform samplerCubeShadow uPCube2; uniform samplerCubeShadow uPCube3;
uniform mat4 uSunVP; uniform vec3 uSunDir; uniform float uSunOn; uniform float uSunRes; uniform float uSunTexel;
uniform float uLSh[8]; uniform float uLFar[4];
uniform int uZone; uniform int uLZone[8]; uniform float uRoomAmb;   // зоны света: комната = своя зона, снаружи 0
float sunShadow(vec3 N){
  if(uSunOn<0.5) return 1.0;
  float ndl = max(dot(N,uSunDir),0.0);
  vec3 p = vP + N*(uSunTexel*1.5);                       // сдвиг вдоль нормали убирает «рябь» теней
  vec4 lp = uSunVP*vec4(p,1.0); vec3 pc = lp.xyz/lp.w*0.5+0.5;
  if(pc.x<0.0||pc.x>1.0||pc.y<0.0||pc.y>1.0||pc.z>1.0) return 1.0;
  float bias = 0.0002 + 0.0006*(1.0-ndl);
  float vis = 0.0;
  for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++) vis += texture(uSunShadow, vec3(pc.xy+vec2(x,y)/uSunRes, pc.z-bias));
  vis /= 9.0;
  float e = min(min(pc.x,1.0-pc.x),min(pc.y,1.0-pc.y));
  return mix(1.0, vis, smoothstep(0.0,0.08,e));         // плавное затухание на краю карты
}
float pointShadow(int k, vec3 lpos, float fp, vec3 N){
  vec3 d = (vP + N*0.05) - lpos; vec3 ad = abs(d); float m = max(ad.x,max(ad.y,ad.z));
  m -= 0.04 + 0.01*m; float nr = 0.1;
  if(m>=fp) return 1.0;
  float ref = ((fp+nr)/(fp-nr) - 2.0*fp*nr/((fp-nr)*m))*0.5+0.5;
  vec3 t1 = normalize(cross(d, abs(d.y)>0.9*length(d) ? vec3(1.0,0.0,0.0) : vec3(0.0,1.0,0.0))); vec3 t2 = normalize(cross(d,t1)); float e = 0.012*m;
  float v = 0.0;
  if(k==0){ v += texture(uPCube0,vec4(d,ref)); v += texture(uPCube0,vec4(d+t1*e,ref)); v += texture(uPCube0,vec4(d-t1*e,ref)); v += texture(uPCube0,vec4(d+t2*e,ref)); v += texture(uPCube0,vec4(d-t2*e,ref)); }
  else if(k==1){ v += texture(uPCube1,vec4(d,ref)); v += texture(uPCube1,vec4(d+t1*e,ref)); v += texture(uPCube1,vec4(d-t1*e,ref)); v += texture(uPCube1,vec4(d+t2*e,ref)); v += texture(uPCube1,vec4(d-t2*e,ref)); }
  else if(k==2){ v += texture(uPCube2,vec4(d,ref)); v += texture(uPCube2,vec4(d+t1*e,ref)); v += texture(uPCube2,vec4(d-t1*e,ref)); v += texture(uPCube2,vec4(d+t2*e,ref)); v += texture(uPCube2,vec4(d-t2*e,ref)); }
  else         { v += texture(uPCube3,vec4(d,ref)); v += texture(uPCube3,vec4(d+t1*e,ref)); v += texture(uPCube3,vec4(d-t1*e,ref)); v += texture(uPCube3,vec4(d+t2*e,ref)); v += texture(uPCube3,vec4(d-t2*e,ref)); }
  return v/5.0;
}
// слои материала грани (до 4)
uniform sampler2D uTex0; uniform sampler2D uTex1; uniform sampler2D uTex2; uniform sampler2D uTex3;
uniform sampler2D uNormalMap; uniform sampler2D uSpecularMap; uniform sampler2D uAmbientMap;
uniform samplerCube uEnvironment; uniform float uReflectionMode;
uniform sampler2D uPlanarReflection; uniform mat4 uPlanarVP; uniform float uPlanarEnabled; uniform float uReflectionBlur;
uniform float uHasNormalMap; uniform float uHasSpecularMap; uniform float uHasAmbientMap; uniform float uRoughness; uniform float uReflectionStrength;
uniform vec2 uSurfaceUVScale; uniform vec2 uSurfaceUVOffset; uniform float uSurfaceUVRotation;
vec2 materialUV(vec2 uv){ vec2 p=uv*uSurfaceUVScale; float a=radians(uSurfaceUVRotation); if(abs(a)>1e-6){ float cs=cos(a), sn=sin(a); mat2 r=mat2(cs,-sn,sn,cs); p=uSurfaceUVScale*0.5+r*(p-uSurfaceUVScale*0.5); } return p+uSurfaceUVOffset; }
uniform int uNLay; uniform vec3 uLTint[4]; uniform vec2 uLScale[4]; uniform vec2 uLOff[4];
uniform float uLOp[4]; uniform float uLMode[4]; uniform float uLWorld[4]; uniform float uLHas[4]; uniform float uLRot[4]; uniform vec2 uFaceSize;
vec4 samp(int i, vec2 uv){ if(i==0) return texture(uTex0,uv); if(i==1) return texture(uTex1,uv); if(i==2) return texture(uTex2,uv); return texture(uTex3,uv); }
void main(){
  vec3 base = uColor;
  for(int i=0;i<4;i++){
    if(i>=uNLay) break;
    vec2 uvExtent = (uLWorld[i]>0.5 ? uFaceSize : vec2(1.0))*uLScale[i];
    vec2 uv = vUV*uvExtent;
    float angle = radians(uLRot[i]);
    if(abs(angle) > 1e-6){
      float cs = cos(angle), sn = sin(angle);
      mat2 rotation = mat2(cs, -sn, sn, cs);
      vec2 pivot = uvExtent*0.5;
      uv = pivot + rotation*(uv-pivot);
    }
    uv += uLOff[i];
    vec4 t = uLHas[i]>0.5 ? samp(i,uv) : vec4(1.0);
    vec3 lc = t.rgb*uLTint[i]; float a = t.a*uLOp[i];
    if(uLMode[i]<0.5) base = mix(base, lc, a);
    else if(uLMode[i]<1.5) base = mix(base, base*lc, a);
    else base += lc*a;
  }
  vec2 surfaceUV = materialUV(vUV);
  vec3 N = normalize(vN);
  if(uHasNormalMap > 0.5){
    vec3 dp1 = dFdx(vP), dp2 = dFdy(vP);
    vec2 duv1 = dFdx(surfaceUV), duv2 = dFdy(surfaceUV);
    float uvDet = duv1.x*duv2.y - duv1.y*duv2.x;
    vec3 T = dp1*duv2.y - dp2*duv1.y;
    T -= N*dot(N,T);

    // Blend toward a stable tangent as the screen-space tangent degenerates.
    // A hard fallback threshold can itself create a visible line on the surface.
    float tangentLen2 = dot(T,T);
    vec3 axis = abs(N.y) < 0.999 ? vec3(0.0,1.0,0.0) : vec3(1.0,0.0,0.0);
    vec3 fallbackT = normalize(cross(axis,N));
    float referenceLen2 = max(dot(dp1,dp1), dot(dp2,dp2));
    float tangentRatio = tangentLen2 / max(referenceLen2, 1e-12);
    float tangentWeight = smoothstep(1e-6, 1e-3, tangentRatio);
    vec3 primaryT = tangentLen2 > 1e-20 ? T*inversesqrt(tangentLen2) : fallbackT;
    if(dot(primaryT,fallbackT) < 0.0) primaryT = -primaryT;
    T = normalize(mix(fallbackT, primaryT, tangentWeight));

    float handedness = uvDet < 0.0 ? -1.0 : 1.0;
    vec3 B = normalize(cross(N,T))*handedness;
    vec3 mapped = texture(uNormalMap, surfaceUV).xyz*2.0-1.0;
    N = normalize(mat3(T, B, N)*mapped);
  }
  float roughness = clamp(uRoughness, 0.04, 1.0);
  float specPower = mix(128.0, 4.0, roughness*roughness);
  float specStrength = mix(0.45, 0.015, roughness);
  float specularMask = uHasSpecularMap > 0.5 ? texture(uSpecularMap, surfaceUV).r : 1.0;
  float ambientMask = uHasAmbientMap > 0.5 ? texture(uAmbientMap, surfaceUV).r : 1.0;
  vec3 V = normalize(uCam-vP);
  vec3 Ls = uSunDir;
  float sv = (uZone == 0) ? sunShadow(N) : 0.0;                 // солнце светит только снаружи: внутри комнат его нет
  vec3 light = uAmbient*ambientMask*(uZone != 0 ? uRoomAmb : 1.0) + vec3(uSun*max(dot(N,Ls),0.0)*sv);
  vec3 spec = vec3(pow(max(dot(N,normalize(Ls+V)),0.0),specPower)*specStrength*uSun*sv)*specularMask;
  for(int i=0;i<uNL;i++){
    if(uLZone[i] != uZone) continue;                            // свет не проходит сквозь стены комнат ни внутрь, ни наружу
    vec3 Lv = uLP[i]-vP; float dist = length(Lv); vec3 Ld = Lv/max(dist,1e-4);
    float a = clamp(1.0-dist/uLR[i],0.0,1.0); a *= a;
    float vis = 1.0;
    if(uLSh[i] > -0.5){ int k = int(uLSh[i]+0.5); vis = pointShadow(k, uLP[i], uLFar[k], N); }
    light += uLC[i]*max(dot(N,Ld),0.0)*a*vis;
    spec  += uLC[i]*pow(max(dot(N,normalize(Ld+V)),0.0),specPower)*specStrength*a*vis*specularMask;
  }
  vec3 c = base*light+spec;
  if(uReflectionMode > 0.5){
    vec3 reflectedDir = reflect(-V, N);
    vec3 env = textureLod(uEnvironment, reflectedDir, roughness * 8.0).rgb;
    c = mix(c, env, clamp(uReflectionStrength, 0.0, 1.0));
  }
  if(uPlanarEnabled > 0.5){
    vec4 planarClip = uPlanarVP * vec4(vP, 1.0);
    if(planarClip.w > 1e-5){
      vec2 planarUV = planarClip.xy / planarClip.w * 0.5 + 0.5;
      if(planarUV.x >= 0.0 && planarUV.x <= 1.0 && planarUV.y >= 0.0 && planarUV.y <= 1.0){
        vec2 planarSize = vec2(textureSize(uPlanarReflection, 0));
        float maxLod = floor(log2(max(planarSize.x, planarSize.y)));
        vec3 planar = textureLod(uPlanarReflection, planarUV, max(roughness, uReflectionBlur) * maxLod).rgb;
        c = mix(c, planar, clamp(uReflectionStrength, 0.0, 1.0));
      }
    }
  }
  if(uUnlit>0.5) c = uColor;
  c = mix(c, vec3(1.0,0.7,0.1), uHL*0.5);
  o = vec4(c,1.0);
})";
        prog = glCreateProgram();
        GLuint a = compile(GL_VERTEX_SHADER, vs), b = compile(GL_FRAGMENT_SHADER, fs);
        glAttachShader(prog, a); glAttachShader(prog, b); glLinkProgram(prog);
        glUseProgram(prog);
        for (int i = 0; i < 4; i++) glUniform1i(uniform(prog, ("uTex" + std::to_string(i)).c_str()), i);
        glUniform1i(uniform(prog, "uSunShadow"), 4); glUniform1i(uniform(prog, "uPCube0"), 5); glUniform1i(uniform(prog, "uPCube1"), 6); glUniform1i(uniform(prog, "uPCube2"), 7); glUniform1i(uniform(prog, "uPCube3"), 8);
        glUniform1i(uniform(prog, "uEnvironment"), 14);
        glUniform1i(uniform(prog, "uPlanarReflection"), 15);

        const char* skyVs = R"(#version 330 core
out vec2 vUV;
void main(){
    vec2 p = gl_VertexID == 0 ? vec2(-1.0,-1.0) :
             (gl_VertexID == 1 ? vec2(3.0,-1.0) : vec2(-1.0,3.0));
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 1.0, 1.0);
})";
        const char* skyFs = R"(#version 330 core
in vec2 vUV;
out vec4 o;
uniform samplerCube uSkybox;
uniform mat4 uSkyboxInvVP;
uniform vec3 uSkyboxCamera;
void main(){
    vec2 ndc = vUV * 2.0 - 1.0;
    vec4 farPoint = uSkyboxInvVP * vec4(ndc, 1.0, 1.0);
    vec3 worldPoint = farPoint.xyz / max(abs(farPoint.w), 1e-7) * sign(farPoint.w);
    vec3 direction = normalize(worldPoint - uSkyboxCamera);
    o = vec4(texture(uSkybox, direction).rgb, 1.0);
})";
        skyboxProg = glCreateProgram();
        GLuint skyVertex = compile(GL_VERTEX_SHADER, skyVs);
        GLuint skyFragment = compile(GL_FRAGMENT_SHADER, skyFs);
        glAttachShader(skyboxProg, skyVertex);
        glAttachShader(skyboxProg, skyFragment);
        glLinkProgram(skyboxProg);
        glDeleteShader(skyVertex);
        glDeleteShader(skyFragment);
        GLint skyLinked = GL_FALSE;
        glGetProgramiv(skyboxProg, GL_LINK_STATUS, &skyLinked);
        if (!skyLinked) {
            char log[1024]; glGetProgramInfoLog(skyboxProg, sizeof(log), nullptr, log);
            std::fprintf(stderr, "[gl] skybox shader link failed: %s\\n", log);
        }
        glUseProgram(skyboxProg);
        glUniform1i(glGetUniformLocation(skyboxProg, "uSkybox"), 0);
        glGenVertexArrays(1, &skyboxVao);
        // шейдер прохода теней: только глубина
        const char* dvs = "#version 330 core\nlayout(location=0) in vec3 aPos; uniform mat4 uM; uniform mat4 uVP; void main(){ gl_Position = uVP*uM*vec4(aPos,1.0); }";
        const char* dfs = "#version 330 core\nvoid main(){}";
        depthProg = glCreateProgram(); GLuint da = compile(GL_VERTEX_SHADER, dvs), db = compile(GL_FRAGMENT_SHADER, dfs);
        glAttachShader(depthProg, da); glAttachShader(depthProg, db); glLinkProgram(depthProg);

        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

        glEnable(GL_DEPTH_TEST);
    }

    void draw(Scene& s, const glm::mat4& view, const glm::mat4& proj, glm::vec3 cam, int selected, int skipId, bool gizmos, const std::unordered_set<int>* selectedMany = nullptr, bool surfaceMode = false, int surfaceEntity = -1, int surfaceId = -1, const std::unordered_map<int, std::unordered_set<int>>* selectedSurfaces = nullptr, bool planarCapture = false, glm::vec4 captureClipPlane = glm::vec4(0.f)) {
        if (!planarCapture) resources.beginFrame();
        glClearColor(0.45f * (0.2f + s.sun), 0.62f * (0.2f + s.sun), 0.85f * (0.2f + s.sun), 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (s.skyboxEnabled && !s.skyboxHdri.empty()) {
            const GLuint sky = skyboxCubemap(s.skyboxHdri);
            if (sky && skyboxProg && skyboxVao) {
                const GLboolean depthWasEnabled = glIsEnabled(GL_DEPTH_TEST);
                GLboolean depthWriteWasEnabled = GL_TRUE;
                glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteWasEnabled);
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glUseProgram(skyboxProg);
                const glm::mat4 inverseVP = glm::inverse(proj * view);
                glUniformMatrix4fv(glGetUniformLocation(skyboxProg, "uSkyboxInvVP"), 1, GL_FALSE, glm::value_ptr(inverseVP));
                glUniform3fv(glGetUniformLocation(skyboxProg, "uSkyboxCamera"), 1, glm::value_ptr(cam));
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_CUBE_MAP, sky);
                glBindVertexArray(skyboxVao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
                glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
                glDepthMask(depthWriteWasEnabled);
                if (depthWasEnabled) glEnable(GL_DEPTH_TEST);
                glUseProgram(prog);
            }
        }
        glUseProgram(prog);
        auto U = [&](const char* n) { return uniform(prog, n); };
        // World matrices are computed at most once per entity during this frame,
        // even when the same object participates in several shadow and color passes.
        std::unordered_map<int, glm::mat4> worldCache;
        worldCache.reserve(s.ents.size());
        auto worldOf = [&](const Entity& e) -> const glm::mat4& {
            auto it = worldCache.find(e.id);
            if (it != worldCache.end()) return it->second;
            return worldCache.emplace(e.id, s.world(e)).first->second;
        };
        glUniformMatrix4fv(U("uVP"), 1, GL_FALSE, glm::value_ptr(proj * view));
        glUniform1f(U("uClipEnabled"), planarCapture ? 1.f : 0.f);
        glUniform4fv(U("uClipPlane"), 1, glm::value_ptr(captureClipPlane));
        glUniform3fv(U("uCam"), 1, glm::value_ptr(cam));
        glUniform3fv(U("uAmbient"), 1, glm::value_ptr(s.ambient)); glUniform1f(U("uSun"), s.sun);

        // Визуальная геометрия комнаты должна следовать за трансформацией без 250 мс задержки.
        // Физические коллайдеры синхронизируются отдельно с ограниченной частотой.
        ensureRooms(s, false);

        // Build one reflection capture per unique world-space plane. Surface IDs
        // already group coplanar triangles, so coplanar mirrors share one target.
        std::unordered_map<uint64_t, uint64_t> planarSurfaceKeys;
        std::unordered_map<uint64_t, glm::vec4> planarPlanes;
        std::unordered_map<uint64_t, glm::vec3> planarBoundsMin, planarBoundsMax;
        std::unordered_map<uint64_t, int> planarResolutions;
        std::unordered_map<uint64_t, bool> planarAutoResolution;
        std::unordered_map<uint64_t, float> planarClipBiases;
        auto surfaceLookupKey = [](int entityId, int sid) {
            return ((uint64_t)(uint32_t)entityId << 32) | (uint32_t)sid;
        };
        auto canonicalPlaneKey = [](glm::vec4 plane) -> uint64_t {
            glm::vec3 n(plane);
            if (n.x < -1e-6f || (std::abs(n.x) <= 1e-6f &&
                (n.y < -1e-6f || (std::abs(n.y) <= 1e-6f && n.z < 0.f)))) plane = -plane;
            uint64_t h = 1469598103934665603ull;
            const int q[4] = {
                (int)std::lround(plane.x * 10000.f), (int)std::lround(plane.y * 10000.f),
                (int)std::lround(plane.z * 10000.f), (int)std::lround(plane.w * 10000.f)
            };
            for (int v : q) { h ^= (uint32_t)v; h *= 1099511628211ull; }
            return h ? h : 1ull;
        };
        auto planeFromMeshSurface = [&](const MeshData& md, const glm::mat4& model, int sid, glm::vec4& out, glm::vec3& boundsMin, glm::vec3& boundsMax) {
            boundsMin = glm::vec3(std::numeric_limits<float>::max());
            boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
            bool found = false;
            for (size_t tri = 0; tri < md.triangleSurface.size(); ++tri) {
                if (md.triangleSurface[tri] != sid) continue;
                const size_t i = tri * 24;
                if (i + 23 >= md.v.size()) continue;
                glm::vec3 p[3];
                for (int vertex = 0; vertex < 3; ++vertex) {
                    const size_t v = i + (size_t)vertex * 8;
                    p[vertex] = glm::vec3(model * glm::vec4(md.v[v], md.v[v + 1], md.v[v + 2], 1.f));
                    boundsMin = glm::min(boundsMin, p[vertex]);
                    boundsMax = glm::max(boundsMax, p[vertex]);
                }
                if (!found) {
                    glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
                    const float len = glm::length(n);
                    if (len < 1e-7f) continue;
                    n /= len; out = glm::vec4(n, -glm::dot(n, p[0])); found = true;
                }
            }
            return found;
        };
        auto registerPlanarSurface = [&](int entityId, int sid, const SurfaceProperties& properties, glm::vec4 plane, glm::vec3 boundsMin, glm::vec3 boundsMax) {
            glm::vec3 n(plane);
            if (glm::dot(n, cam) + plane.w < 0.f) plane = -plane;
            const uint64_t key = canonicalPlaneKey(plane);
            planarSurfaceKeys[surfaceLookupKey(entityId, sid)] = key;
            planarPlanes.emplace(key, plane);
            auto boundsIt = planarBoundsMin.find(key);
            if (boundsIt == planarBoundsMin.end()) {
                planarBoundsMin.emplace(key, boundsMin);
                planarBoundsMax.emplace(key, boundsMax);
            } else {
                boundsIt->second = glm::min(boundsIt->second, boundsMin);
                planarBoundsMax[key] = glm::max(planarBoundsMax[key], boundsMax);
            }
            int resolution = std::clamp(properties.reflectionResolution, 128, 1024);
            resolution = 1 << (int)std::round(std::log2((float)resolution));
            auto it = planarResolutions.find(key);
            if (it == planarResolutions.end()) planarResolutions.emplace(key, resolution);
            else it->second = std::max(it->second, resolution);
            auto autoIt = planarAutoResolution.find(key);
            if (autoIt == planarAutoResolution.end()) planarAutoResolution.emplace(key, properties.reflectionAutoResolution);
            else autoIt->second = autoIt->second && properties.reflectionAutoResolution;
            auto biasIt = planarClipBiases.find(key);
            if (biasIt == planarClipBiases.end()) planarClipBiases.emplace(key, properties.reflectionClipBias);
            else biasIt->second = std::max(biasIt->second, properties.reflectionClipBias);
        };
        if (!planarCapture) {
            for (const auto& [id, entity] : s.ents) {
                if (entity.type != "mesh" || entity.mesh == "none" || entity.room || entity.surfaceProperties.empty()) continue;
                const MeshData& md = getMesh(entity);
                const glm::mat4 model = worldOf(entity) * glm::scale(glm::mat4(1.f), entity.scale);
                for (size_t sid = 0; sid < entity.surfaceProperties.size(); ++sid) {
                    const SurfaceProperties& properties = entity.surfaceProperties[sid];
                    if (properties.reflectionMode != 2 || properties.reflectionStrength <= 0.003f) continue;
                    glm::vec4 plane;
                    glm::vec3 boundsMin, boundsMax;
                    if (planeFromMeshSurface(md, model, (int)sid, plane, boundsMin, boundsMax))
                        registerPlanarSurface(id, (int)sid, properties, plane, boundsMin, boundsMax);
                }
            }
            if (s.rooms) for (const RoomBucket& bucket : s.rooms->buckets) {
                const Entity* entity = s.get(bucket.ent);
                if (!entity || bucket.surface < 0 || (size_t)bucket.surface >= entity->surfaceProperties.size()) continue;
                const SurfaceProperties& properties = entity->surfaceProperties[(size_t)bucket.surface];
                if (properties.reflectionMode != 2 || properties.reflectionStrength <= 0.003f || bucket.v.size() < 24) continue;
                glm::vec3 p0(bucket.v[0], bucket.v[1], bucket.v[2]);
                glm::vec3 p1(bucket.v[8], bucket.v[9], bucket.v[10]);
                glm::vec3 p2(bucket.v[16], bucket.v[17], bucket.v[18]);
                glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
                const float len = glm::length(n);
                if (len > 1e-7f) {
                    n /= len;
                    glm::vec3 boundsMin(std::numeric_limits<float>::max());
                    glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
                    for (size_t v = 0; v + 7 < bucket.v.size(); v += 8) {
                        const glm::vec3 p(bucket.v[v], bucket.v[v + 1], bucket.v[v + 2]);
                        boundsMin = glm::min(boundsMin, p);
                        boundsMax = glm::max(boundsMax, p);
                    }
                    registerPlanarSurface(bucket.ent, bucket.surface, properties, glm::vec4(n, -glm::dot(n, p0)), boundsMin, boundsMax);
                }
            }

            ++planarFrame;

            // Reflection captures are expensive. Reuse each target while the camera
            // and scene remain stable, with a periodic refresh as a safety net for
            // edits that do not change the lightweight scene signature.
            auto hashMix = [](uint64_t& hash, uint64_t value) {
                hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
            };
            auto hashFloat = [&](uint64_t& hash, float value) {
                hashMix(hash, (uint64_t)(int64_t)std::llround((double)value * 10000.0));
            };
            uint64_t cameraHash = 1469598103934665603ull;
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) {
                hashFloat(cameraHash, view[c][r]);
                hashFloat(cameraHash, proj[c][r]);
            }
            hashFloat(cameraHash, cam.x); hashFloat(cameraHash, cam.y); hashFloat(cameraHash, cam.z);

            uint64_t sceneHash = 1099511628211ull;
            hashFloat(sceneHash, s.ambient.x); hashFloat(sceneHash, s.ambient.y); hashFloat(sceneHash, s.ambient.z);
            hashFloat(sceneHash, s.sun);
            hashFloat(sceneHash, s.sunYaw);
            hashFloat(sceneHash, s.sunPitch);
            hashFloat(sceneHash, s.roomAmbient);
            hashMix(sceneHash, s.lightIsolation ? 1ull : 0ull);
            hashMix(sceneHash, s.skyboxEnabled ? 1ull : 0ull);
            hashMix(sceneHash, std::hash<std::string>{}(s.skyboxHdri));
            hashMix(sceneHash, s.rooms ? s.rooms->version : 0ull);
            for (const auto& [entityId, entity] : s.ents) {
                hashMix(sceneHash, (uint64_t)(uint32_t)entityId);
                hashMix(sceneHash, (uint64_t)(uint32_t)entity.parent);
                for (int axis = 0; axis < 3; ++axis) {
                    hashFloat(sceneHash, entity.pos[axis]);
                    hashFloat(sceneHash, entity.rot[axis]);
                    hashFloat(sceneHash, entity.scale[axis]);
                    hashFloat(sceneHash, entity.color[axis]);
                }
                hashMix(sceneHash, std::hash<std::string>{}(entity.type));
                hashMix(sceneHash, std::hash<std::string>{}(entity.mesh));
                hashMix(sceneHash, entity.geometry.size());
                hashMix(sceneHash, entity.geometrySurface.size());
                hashFloat(sceneHash, entity.intensity);
                hashFloat(sceneHash, entity.range);
                for (const SurfaceProperties& properties : entity.surfaceProperties) {
                    hashMix(sceneHash, std::hash<std::string>{}(properties.normalMap));
                    hashMix(sceneHash, std::hash<std::string>{}(properties.displacementMap));
                    hashMix(sceneHash, std::hash<std::string>{}(properties.specularMap));
                    hashMix(sceneHash, std::hash<std::string>{}(properties.ambientMap));
                    hashFloat(sceneHash, properties.roughness);
                    hashFloat(sceneHash, properties.displacementScale);
                }
            }

            std::vector<uint64_t> orderedPlanarKeys;
            orderedPlanarKeys.reserve(planarPlanes.size());
            for (const auto& entry : planarPlanes) orderedPlanarKeys.push_back(entry.first);
            std::sort(orderedPlanarKeys.begin(), orderedPlanarKeys.end());
            auto projectPlanarBounds = [&](uint64_t key, float& screenArea, float& distanceSq) {
                const glm::vec3 bmin = planarBoundsMin.at(key);
                const glm::vec3 bmax = planarBoundsMax.at(key);
                const glm::vec3 center = (bmin + bmax) * 0.5f;
                distanceSq = glm::dot(center - cam, center - cam);
                const glm::mat4 vp = proj * view;
                glm::vec4 clip[8];
                int index = 0;
                for (int x = 0; x < 2; ++x) for (int y = 0; y < 2; ++y) for (int z = 0; z < 2; ++z) {
                    const glm::vec3 p(x ? bmax.x : bmin.x, y ? bmax.y : bmin.y, z ? bmax.z : bmin.z);
                    clip[index++] = vp * glm::vec4(p, 1.f);
                }
                const auto outside = [&](auto test) {
                    for (const glm::vec4& p : clip) if (test(p) >= 0.f) return false;
                    return true;
                };
                if (outside([](const glm::vec4& p) { return p.x + p.w; }) ||
                    outside([](const glm::vec4& p) { return p.w - p.x; }) ||
                    outside([](const glm::vec4& p) { return p.y + p.w; }) ||
                    outside([](const glm::vec4& p) { return p.w - p.y; }) ||
                    outside([](const glm::vec4& p) { return p.z + p.w; }) ||
                    outside([](const glm::vec4& p) { return p.w - p.z; })) {
                    screenArea = 0.f;
                    return false;
                }
                float minX = 1.f, minY = 1.f, maxX = -1.f, maxY = -1.f;
                bool crossesCameraPlane = false;
                for (const glm::vec4& p : clip) {
                    if (p.w <= 1e-5f) { crossesCameraPlane = true; continue; }
                    const float x = p.x / p.w, y = p.y / p.w;
                    minX = std::min(minX, x); maxX = std::max(maxX, x);
                    minY = std::min(minY, y); maxY = std::max(maxY, y);
                }
                if (crossesCameraPlane) screenArea = 1.f;
                else {
                    const float width = std::clamp(std::min(maxX, 1.f) - std::max(minX, -1.f), 0.f, 2.f);
                    const float height = std::clamp(std::min(maxY, 1.f) - std::max(minY, -1.f), 0.f, 2.f);
                    screenArea = width * height * 0.25f;
                }
                return true;
            };

            struct PlanarCandidate { uint64_t key; float priority; };
            std::vector<PlanarCandidate> candidates;
            candidates.reserve(orderedPlanarKeys.size());
            for (uint64_t key : orderedPlanarKeys) {
                float screenArea = 0.f, distanceSq = 0.f;
                if (!projectPlanarBounds(key, screenArea, distanceSq)) {
                    // Invisible mirrors do not retain GPU targets. When they re-enter
                    // the view, a fresh target is allocated and captured immediately.
                    auto invisibleTarget = planarTargets.find(key);
                    if (invisibleTarget != planarTargets.end()) {
                        if (invisibleTarget->second.color) glDeleteTextures(1, &invisibleTarget->second.color);
                        if (invisibleTarget->second.depth) glDeleteTextures(1, &invisibleTarget->second.depth);
                        if (invisibleTarget->second.fbo) glDeleteFramebuffers(1, &invisibleTarget->second.fbo);
                        planarTargets.erase(invisibleTarget);
                    }
                    continue;
                }
                PlanarTarget& target = planarTargets[key];
                target.lastFrame = planarFrame;
                if (planarAutoResolution[key]) {
                    int desiredResolution = target.autoResolution;
                    if (desiredResolution == 0) {
                        desiredResolution = screenArea >= 0.20f ? 1024 :
                            (screenArea >= 0.06f ? 512 : (screenArea >= 0.015f ? 256 : 128));
                        target.autoResolution = desiredResolution;
                        target.pendingAutoResolution = 0;
                        target.pendingAutoFrames = 0;
                    } else {
                        // Hysteresis: use wider thresholds when stepping down than when stepping up.
                        if (desiredResolution == 128 && screenArea >= 0.018f) desiredResolution = 256;
                        else if (desiredResolution == 256) {
                            if (screenArea >= 0.072f) desiredResolution = 512;
                            else if (screenArea < 0.012f) desiredResolution = 128;
                        } else if (desiredResolution == 512) {
                            if (screenArea >= 0.24f) desiredResolution = 1024;
                            else if (screenArea < 0.054f) desiredResolution = 256;
                        } else if (desiredResolution == 1024 && screenArea < 0.18f) desiredResolution = 512;
                        if (desiredResolution == target.autoResolution) {
                            target.pendingAutoResolution = 0;
                            target.pendingAutoFrames = 0;
                        } else if (target.pendingAutoResolution != desiredResolution) {
                            target.pendingAutoResolution = desiredResolution;
                            target.pendingAutoFrames = 1;
                        } else if (++target.pendingAutoFrames >= 8) {
                            target.autoResolution = desiredResolution;
                            target.pendingAutoResolution = 0;
                            target.pendingAutoFrames = 0;
                        }
                    }
                    planarResolutions[key] = target.autoResolution;
                } else {
                    target.autoResolution = 0;
                    target.pendingAutoResolution = 0;
                    target.pendingAutoFrames = 0;
                }
                const uint64_t age = target.lastCaptureFrame ? planarFrame - target.lastCaptureFrame : 120ull;
                const bool periodicRefresh = !target.lastCaptureFrame || age >= 30ull;
                const int requestedResolution = planarResolutions[key];
                const bool targetInvalid = !target.color || !target.fbo ||
                    target.width != requestedResolution || target.height != requestedResolution;
                const bool needsCapture = targetInvalid ||
                    target.cameraHash != cameraHash ||
                    target.sceneHash != sceneHash ||
                    periodicRefresh;
                if (!needsCapture) continue;
                const float agePriority = (float)std::min<uint64_t>(age, 120ull) * 0.01f;
                const float distancePriority = 1.f / (1.f + distanceSq * 0.0001f);
                const float priority = screenArea * distancePriority + agePriority;
                candidates.push_back({key, priority});
            }
            std::stable_sort(candidates.begin(), candidates.end(), [](const PlanarCandidate& a, const PlanarCandidate& b) {
                return a.priority > b.priority;
            });

            const size_t captureBudget = 2; // At most two planar scene renders per frame.
            size_t capturesThisFrame = 0;
            for (const PlanarCandidate& candidate : candidates) {
                if (capturesThisFrame >= captureBudget) break;
                const uint64_t key = candidate.key;
                const glm::vec4& sourcePlane = planarPlanes.at(key);
                const int resolution = planarResolutions[key];
                PlanarTarget& target = planarTargets[key];
                GLint allocationFramebuffer = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &allocationFramebuffer);
                if (target.width != resolution || target.height != resolution || !target.fbo) {
                    if (target.color) glDeleteTextures(1, &target.color);
                    if (target.depth) glDeleteTextures(1, &target.depth);
                    if (target.fbo) glDeleteFramebuffers(1, &target.fbo);
                    target = PlanarTarget{};
                    target.width = target.height = resolution;
                    glGenFramebuffers(1, &target.fbo);
                    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
                    glGenTextures(1, &target.color);
                    glBindTexture(GL_TEXTURE_2D, target.color);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, resolution, resolution, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.color, 0);
                    glGenTextures(1, &target.depth);
                    glBindTexture(GL_TEXTURE_2D, target.depth);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, resolution, resolution, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, target.depth, 0);
                    glDrawBuffer(GL_COLOR_ATTACHMENT0);
                    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                        std::fprintf(stderr, "[reflection] planar framebuffer incomplete for plane %llu\\n", (unsigned long long)key);
                }
                glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)allocationFramebuffer);
                target.lastFrame = planarFrame;

                glm::vec4 plane = sourcePlane;
                glm::vec3 n(plane);
                glm::mat4 mirror(1.f);
                for (int col = 0; col < 3; ++col)
                    for (int row = 0; row < 3; ++row)
                        mirror[col][row] -= 2.f * n[row] * n[col];
                mirror[3] = glm::vec4(-2.f * plane.w * n, 1.f);
                const glm::mat4 reflectedView = view * mirror;
                const glm::vec3 reflectedCam = cam - 2.f * (glm::dot(n, cam) + plane.w) * n;
                target.vp = proj * reflectedView;

                GLint oldFramebuffer = 0, oldViewport[4];
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldFramebuffer);
                glGetIntegerv(GL_VIEWPORT, oldViewport);
                glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
                glViewport(0, 0, resolution, resolution);
                glDrawBuffer(GL_COLOR_ATTACHMENT0);
                glEnable(GL_CLIP_DISTANCE0);
                glm::vec4 clipPlane = plane;
                clipPlane.w -= planarClipBiases[key];
                draw(s, reflectedView, proj, reflectedCam, -1, skipId, false, nullptr, false, -1, -1, nullptr, true, clipPlane);
                glDisable(GL_CLIP_DISTANCE0);
                glBindTexture(GL_TEXTURE_2D, target.color);
                glGenerateMipmap(GL_TEXTURE_2D);
                glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)oldFramebuffer);
                glViewport(oldViewport[0], oldViewport[1], oldViewport[2], oldViewport[3]);
                glActiveTexture(GL_TEXTURE0);
                target.cameraHash = cameraHash;
                target.sceneHash = sceneHash;
                target.lastCaptureFrame = planarFrame;
                ++capturesThisFrame;
            }

            for (auto it = planarTargets.begin(); it != planarTargets.end();) {
                if (it->second.lastFrame + 120 < planarFrame) {
                    if (it->second.color) glDeleteTextures(1, &it->second.color);
                    if (it->second.depth) glDeleteTextures(1, &it->second.depth);
                    if (it->second.fbo) glDeleteFramebuffers(1, &it->second.fbo);
                    it = planarTargets.erase(it);
                } else ++it;
            }
            // A nested capture changes the active camera uniforms; restore the
            // editor/game camera before the regular color pass begins.
            glUseProgram(prog);
            glUniformMatrix4fv(U("uVP"), 1, GL_FALSE, glm::value_ptr(proj * view));
            glUniform3fv(U("uCam"), 1, glm::value_ptr(cam));
            glUniform1f(U("uClipEnabled"), 0.f);
            glUniform4f(U("uClipPlane"), 0.f, 0.f, 0.f, 0.f);
            glUniform3fv(U("uAmbient"), 1, glm::value_ptr(s.ambient));
            glUniform1f(U("uSun"), s.sun);
        }
        const bool iso = s.lightIsolation && s.rooms;   // изоляция света включена и комнаты есть
        // до 8 ближайших к камере источников света
        struct Lt { glm::vec3 p, c; float r, d; bool sh; int zone; }; std::vector<Lt> ls;
        for (auto& [k, e] : s.ents) if (e.type == "light" && e.intensity > 0.001f) {
            glm::vec3 p = glm::vec3(worldOf(e)[3]); ls.push_back({p, e.color * e.intensity, e.range, glm::length(p - cam), e.shadow, iso ? s.rooms->zoneAt(p) : 0});
        }
        std::sort(ls.begin(), ls.end(), [](const Lt& a, const Lt& b) { return a.d < b.d; });
        if (ls.size() > 8) ls.resize(8);
        glm::vec3 lp[8], lc[8]; float lr[8];
        for (size_t i = 0; i < ls.size(); i++) { lp[i] = ls[i].p; lc[i] = ls[i].c; lr[i] = ls[i].r; }
        glUniform1i(U("uNL"), (int)ls.size());
        if (!ls.empty()) { glUniform3fv(U("uLP"), (GLsizei)ls.size(), &lp[0].x); glUniform3fv(U("uLC"), (GLsizei)ls.size(), &lc[0].x); glUniform1fv(U("uLR"), (GLsizei)ls.size(), lr); }

        // ---------- динамические тени: карты глубины перерисовываются каждый кадр ----------
        float lsh[8], lfar[4] = {1.f, 1.f, 1.f, 1.f}; int lzone[8] = {0, 0, 0, 0, 0, 0, 0, 0}; for (int i = 0; i < 8; i++) lsh[i] = -1.f;
        for (size_t i = 0; i < ls.size(); i++) lzone[i] = ls[i].zone;
        glm::mat4 sunVP(1.f); float sunTexel = 0.1f; bool sunOn = false;
        GLint vpOld[4]; glGetIntegerv(GL_VIEWPORT, vpOld);
        GLint framebufferOld = 0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebufferOld);
        if (s.shadows && !planarCapture) {
            ensureShadowMaps(std::max(512, std::min(4096, s.shadowRes)));
            glUseProgram(depthProg);
            glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(2.f, 4.f);
            auto drawCasters = [&](const glm::mat4& vpm, const glm::vec3* lightPos, float lightRange) {
                glUniformMatrix4fv(uniform(depthProg, "uVP"), 1, GL_FALSE, glm::value_ptr(vpm));
                for (auto& [k, e] : s.ents) {
                    if (e.type != "mesh" || e.mesh == "none" || !e.shadow || e.room || e.cameraSpace || (skipId >= 0 && e.parent == skipId && e.name == "PlayerModel")) continue;
                    const MeshData& md = getMesh(e); glm::mat4 m = worldOf(e) * glm::scale(glm::mat4(1), e.scale);
                    if (lightPos) {   // у лампы: пропускаем объекты вне её радиуса
                        float rad = md.bound * std::max(e.scale.x, std::max(e.scale.y, e.scale.z));
                        if (glm::length(glm::vec3(m[3]) - *lightPos) > lightRange + rad) continue;
                    }
                    GLMesh& g = gl(md); glBindVertexArray(g.vao);
                    glUniformMatrix4fv(uniform(depthProg, "uM"), 1, GL_FALSE, glm::value_ptr(m)); glDrawArrays(GL_TRIANGLES, 0, g.verts);
                }
                if (s.rooms) for (size_t bi = 0; bi < s.rooms->buckets.size(); bi++) {   // стены комнат отбрасывают тени (обе поверхности)
                    const RoomBucket& b = s.rooms->buckets[bi]; const Entity* re = s.get(b.ent); if (!re || !re->shadow) continue;
                    if (lightPos) { glm::vec3 c = (b.lo + b.hi) * 0.5f; if (glm::length(c - *lightPos) > lightRange + glm::length(b.hi - b.lo) * 0.5f) continue; }
                    GLMesh& g = roomMesh(*s.rooms, bi); glBindVertexArray(g.vao);
                    glUniformMatrix4fv(uniform(depthProg, "uM"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.f))); glDrawArrays(GL_TRIANGLES, 0, g.verts);
                }
            };
            // солнце: ортографическая карта вокруг камеры, привязка к сетке текселей убирает мерцание краёв при движении
            glm::vec3 L = s.sunDir(); float Rr = std::max(5.f, s.shadowDist);
            glm::vec3 fw = -glm::vec3(view[0][2], view[1][2], view[2][2]), fh(fw.x, 0, fw.z);
            fh = glm::length(fh) > 1e-3f ? glm::normalize(fh) : glm::vec3(0, 0, -1);
            glm::vec3 center = cam + fh * Rr * 0.4f; center.y = cam.y - 1.5f;
            glm::vec3 up = std::abs(L.y) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            glm::mat4 lv = glm::lookAt(center + L * Rr * 2.f, center, up), lpj = glm::ortho(-Rr, Rr, -Rr, Rr, 0.1f, Rr * 4.f);
            glm::vec4 sc = lpj * lv * glm::vec4(center, 1); float tx = 2.f / sunRes;
            sunVP = glm::translate(glm::mat4(1), glm::vec3(std::round(sc.x / tx) * tx - sc.x, std::round(sc.y / tx) * tx - sc.y, 0)) * lpj * lv;
            sunTexel = 2.f * Rr / sunRes; sunOn = true;
            glBindFramebuffer(GL_FRAMEBUFFER, sunFbo); glViewport(0, 0, sunRes, sunRes); glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_CLAMP); drawCasters(sunVP, nullptr, 0.f); glDisable(GL_DEPTH_CLAMP);
            // до двух ближайших ламп с включёнными тенями: 6 граней кубической карты
            static const glm::vec3 dirs[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}, ups[6] = {{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};
            int k = 0;
            for (size_t i = 0; i < ls.size() && k < 4; i++) {
                if (!ls[i].sh) continue;
                lsh[i] = (float)k; lfar[k] = ls[i].r;
                glBindFramebuffer(GL_FRAMEBUFFER, pFbo); glViewport(0, 0, pRes, pRes);
                glm::mat4 pr = glm::perspective(glm::radians(90.f), 1.f, 0.1f, ls[i].r);
                for (int f = 0; f < 6; f++) {
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, pCube[k], 0);
                    glClear(GL_DEPTH_BUFFER_BIT); drawCasters(pr * glm::lookAt(ls[i].p, ls[i].p + dirs[f], ups[f]), &ls[i].p, ls[i].r);
                }
                k++;
            }
            glDisable(GL_POLYGON_OFFSET_FILL); glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebufferOld); glViewport(vpOld[0], vpOld[1], vpOld[2], vpOld[3]);
            glUseProgram(prog);
        }
        glUniformMatrix4fv(U("uSunVP"), 1, GL_FALSE, glm::value_ptr(sunVP)); glUniform3fv(U("uSunDir"), 1, glm::value_ptr(s.sunDir()));
        glUniform1f(U("uSunOn"), sunOn ? 1.f : 0.f); glUniform1f(U("uSunRes"), (float)std::max(sunRes, 1)); glUniform1f(U("uSunTexel"), sunTexel);
        glUniform1fv(U("uLSh"), 8, lsh); glUniform1fv(U("uLFar"), 4, lfar); glUniform1iv(U("uLZone"), 8, lzone); glUniform1f(U("uRoomAmb"), iso ? s.roomAmbient : 1.f);
        if (s.shadows) {
            glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, sunTex);
            glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[0]);
            glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[1]);
            glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[2]);
            glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[3]);
            glActiveTexture(GL_TEXTURE0);
        }

        auto drawRange = [&](const glm::mat4& m, glm::vec3 color, float hl, float unlit, int first, int count) {
            glm::mat3 n = glm::mat3(glm::transpose(glm::inverse(m)));
            glUniformMatrix4fv(U("uM"), 1, GL_FALSE, glm::value_ptr(m)); glUniformMatrix3fv(U("uN"), 1, GL_FALSE, glm::value_ptr(n));
            glUniform3fv(U("uColor"), 1, glm::value_ptr(color)); glUniform1f(U("uHL"), hl); glUniform1f(U("uUnlit"), unlit);
            glDrawArrays(GL_TRIANGLES, first, count);
        };
        // Карты поверхности: 9 normal, 11 displacement, 12 specular, 13 ambient; roughness is a scalar uniform.
        auto setSurfaceMaps = [&](const SurfaceProperties* properties) {
            const GLuint normal = properties && !properties->normalMap.empty() ? texture(properties->normalMap) : 0;
            const GLuint displacement = properties && !properties->displacementMap.empty() ? texture(properties->displacementMap) : 0;
            const GLuint specular = properties && !properties->specularMap.empty() ? texture(properties->specularMap) : 0;
            const GLuint ambient = properties && !properties->ambientMap.empty() ? texture(properties->ambientMap) : 0;
            glActiveTexture(GL_TEXTURE9); glBindTexture(GL_TEXTURE_2D, normal);
            glActiveTexture(GL_TEXTURE11); glBindTexture(GL_TEXTURE_2D, displacement);
            glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, specular);
            glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, ambient);
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(U("uNormalMap"), 9);
            glUniform1i(U("uDisplacementMap"), 11); glUniform1i(U("uSpecularMap"), 12); glUniform1i(U("uAmbientMap"), 13);
            glUniform1f(U("uHasNormalMap"), normal ? 1.f : 0.f);
            glUniform1f(U("uRoughness"), properties ? properties->roughness : 0.65f);
            glUniform1f(U("uReflectionStrength"), properties && !planarCapture ? properties->reflectionStrength : 0.f);
            glUniform1f(U("uReflectionBlur"), properties && !planarCapture ? properties->reflectionBlur : 0.f);
            const int reflectionMode = properties && !planarCapture ? properties->reflectionMode : 0;
            const GLuint environment = properties && !planarCapture && reflectionMode == 1 && !properties->reflectionHdri.empty() ? environmentCubemap(properties->reflectionHdri) : 0;
            glActiveTexture(GL_TEXTURE15); glBindTexture(GL_TEXTURE_2D, 0);
            glUniform1f(U("uPlanarEnabled"), 0.f);
            glUniformMatrix4fv(U("uPlanarVP"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.f)));
            glActiveTexture(GL_TEXTURE14); glBindTexture(GL_TEXTURE_CUBE_MAP, environment);
            glUniform1f(U("uReflectionMode"), environment ? (float)reflectionMode : 0.f);
            glUniform1f(U("uHasDisplacementMap"), displacement ? 1.f : 0.f);
            glUniform1f(U("uHasSpecularMap"), specular ? 1.f : 0.f);
            glUniform1f(U("uHasAmbientMap"), ambient ? 1.f : 0.f);
            glUniform1f(U("uDisplacementScale"), properties ? properties->displacementScale : 0.05f);
        };
        // слои одной грани -> uniform'ы и текстурные юниты 0..3
        static const std::vector<Layer> noLayers;
        auto setPlanarSurface = [&](const SurfaceProperties* properties, uint64_t surfaceKey) {
            if (planarCapture || !properties || properties->reflectionMode != 2 || properties->reflectionStrength <= 0.003f) {
                glActiveTexture(GL_TEXTURE15); glBindTexture(GL_TEXTURE_2D, 0); glActiveTexture(GL_TEXTURE0);
                glUniform1f(U("uPlanarEnabled"), 0.f); return;
            }
            auto it = planarTargets.find(surfaceKey);
            if (it == planarTargets.end() || !it->second.color) {
                glUniform1f(U("uPlanarEnabled"), 0.f); return;
            }
            glActiveTexture(GL_TEXTURE15); glBindTexture(GL_TEXTURE_2D, it->second.color); glActiveTexture(GL_TEXTURE0);
            glUniformMatrix4fv(U("uPlanarVP"), 1, GL_FALSE, glm::value_ptr(it->second.vp));
            glUniform1f(U("uPlanarEnabled"), 1.f);
        };
        auto setLayers = [&](const std::vector<Layer>& L, glm::vec2 faceSize) {
            int n = (int)std::min<size_t>(4, L.size());
            glm::vec3 tint[4]; glm::vec2 sc[4], of[4]; float op[4] = {}, md[4] = {}, wd[4] = {}, hs[4] = {}, rot[4] = {};
            for (int i = 0; i < 4; i++) { tint[i] = glm::vec3(1); sc[i] = glm::vec2(1); of[i] = glm::vec2(0); }
            for (int i = 0; i < n; i++) {
                const Layer& l = L[i]; tint[i] = l.tint; sc[i] = l.scale; of[i] = l.offset; op[i] = l.opacity; md[i] = (float)l.mode; wd[i] = l.world ? 1.f : 0.f; rot[i] = l.rotation;
                GLuint t = l.tex.empty() ? 0 : texture(l.tex); hs[i] = t ? 1.f : 0.f;
                glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, t);
            }
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(U("uNLay"), n); glUniform2f(U("uFaceSize"), faceSize.x, faceSize.y);
            if (n > 0) {
                const Layer& mainLayer = L[0];
                const glm::vec2 uvScale = (mainLayer.world ? faceSize : glm::vec2(1.f)) * mainLayer.scale;
                glUniform2f(U("uSurfaceUVScale"), uvScale.x, uvScale.y);
                glUniform2f(U("uSurfaceUVOffset"), mainLayer.offset.x, mainLayer.offset.y);
                glUniform1f(U("uSurfaceUVRotation"), mainLayer.rotation);
            } else {
                glUniform2f(U("uSurfaceUVScale"), 1.f, 1.f);
                glUniform2f(U("uSurfaceUVOffset"), 0.f, 0.f);
                glUniform1f(U("uSurfaceUVRotation"), 0.f);
            }
            glUniform3fv(U("uLTint"), 4, &tint[0].x); glUniform2fv(U("uLScale"), 4, &sc[0].x); glUniform2fv(U("uLOff"), 4, &of[0].x);
            glUniform1fv(U("uLOp"), 4, op); glUniform1fv(U("uLMode"), 4, md); glUniform1fv(U("uLWorld"), 4, wd); glUniform1fv(U("uLHas"), 4, hs); glUniform1fv(U("uLRot"), 4, rot);
        };

        for (auto& [k, e] : s.ents) {
            setSurfaceMaps(nullptr);
            if (e.type != "mesh" || e.mesh == "none" || k == skipId || e.room || (skipId >= 0 && e.parent == skipId && e.name == "PlayerModel")) continue;
            const MeshData& md = getMesh(e); GLMesh& g = gl(md); glBindVertexArray(g.vao);
            glm::mat4 m;
            if (e.cameraSpace) {
                // Camera-space model: local slot coordinates are transformed by the
                // inverse view matrix, so camera rotation cannot move the weapon on screen.
                glm::mat4 local = glm::translate(glm::mat4(1.f), e.pos);
                local = glm::rotate(local, glm::radians(e.rot.y), {0, 1, 0});
                local = glm::rotate(local, glm::radians(e.rot.x), {1, 0, 0});
                local = glm::rotate(local, glm::radians(e.rot.z), {0, 0, 1});
                m = glm::inverse(view) * local * glm::scale(glm::mat4(1.f), e.scale);
            } else {
                m = worldOf(e) * glm::scale(glm::mat4(1), e.scale);
            }
            const bool objectSelected = k == selected || (selectedMany && selectedMany->count(k));
            const bool hasSurfaceLayerMaterials = !e.surfaceFaces.empty() &&
                std::any_of(e.surfaceFaces.begin(), e.surfaceFaces.end(), [](const auto& layers) { return !layers.empty(); });
            const bool hasSurfacePbrProperties = !e.surfaceProperties.empty() &&
                std::any_of(e.surfaceProperties.begin(), e.surfaceProperties.end(), [](const SurfaceProperties& properties) {
                    return properties.type != "concrete" || std::abs(properties.friction - 1.f) > 1e-6f ||
                        !properties.normalMap.empty() || !properties.roughnessMap.empty() || std::abs(properties.roughness - 0.65f) > 1e-6f || std::abs(properties.reflectionStrength) > 1e-6f ||
                        !properties.displacementMap.empty() || !properties.specularMap.empty() ||
                        !properties.ambientMap.empty();
                });
            const bool hasSurfaceMaterials = hasSurfaceLayerMaterials || hasSurfacePbrProperties;
            const float objectHighlight = surfaceMode ? 0.f : (objectSelected ? 1.f : 0.f);
            glUniform1i(U("uZone"), iso ? s.rooms->zoneAt(glm::vec3(m[3])) : 0);
            bool anyFaceLayers = false;
            for (const auto& face : e.faces) if (!face.empty()) { anyFaceLayers = true; break; }
            if (!hasSurfaceMaterials && !anyFaceLayers && !surfaceMode) {
                glUniform1i(U("uNLay"), 0);
                drawRange(m, e.color, surfaceMode && surfaceEntity == k && surfaceId >= 0 ? 1.f : objectHighlight, 0.f, 0, g.verts);
                continue;
            }

            glm::vec3 a = glm::abs(e.scale);
            if (!hasSurfaceMaterials && !surfaceMode) {
                for (int f = 0; f < 6; ++f) {
                    if (md.count[f] == 0) continue;
                    if (e.faces[f].empty()) glUniform1i(U("uNLay"), 0);
                    else setLayers(e.faces[f], glm::vec2(glm::dot(a, md.wU[f]), glm::dot(a, md.wV[f])));
                    drawRange(m, e.color, objectHighlight, 0.f, md.first[f], md.count[f]);
                }
                continue;
            }

            // Поверхностные материалы переопределяют материал слота только для выбранных полигонов.
            for (int slot = 0; slot < 6; ++slot) {
                const int firstVertex = md.first[slot], vertexCount = md.count[slot];
                if (vertexCount <= 0) continue;
                const size_t firstTriangle = static_cast<size_t>(firstVertex / 3);
                const size_t triangleCount = static_cast<size_t>(vertexCount / 3);
                size_t run = 0;
                while (run < triangleCount) {
                    const size_t tri = firstTriangle + run;
                    const int sid = tri < md.triangleSurface.size()
                        ? md.triangleSurface[tri] : static_cast<int>(tri);
                    const std::vector<Layer>* layers = nullptr;
                    if (sid >= 0 && static_cast<size_t>(sid) < e.surfaceFaces.size() &&
                        !e.surfaceFaces[static_cast<size_t>(sid)].empty())
                        layers = &e.surfaceFaces[static_cast<size_t>(sid)];
                    // Old custom scenes stored one material entry per triangle.
                    // If the grouped surface has no direct entry, reuse the first
                    // non-empty legacy entry belonging to any triangle on that plane.
                    if (!layers && e.mesh == "custom" && e.geometrySurface.empty() &&
                        !e.surfaceFaces.empty()) {
                        for (size_t legacyTri = 0; legacyTri < md.triangleSurface.size(); ++legacyTri) {
                            if (md.triangleSurface[legacyTri] != sid ||
                                legacyTri >= e.surfaceFaces.size() || e.surfaceFaces[legacyTri].empty()) continue;
                            layers = &e.surfaceFaces[legacyTri];
                            break;
                        }
                    }
                    if (!layers && !e.faces[slot].empty())
                        layers = &e.faces[slot];

                    const SurfaceProperties* surfaceProperties =
                        sid >= 0 && static_cast<size_t>(sid) < e.surfaceProperties.size()
                            ? &e.surfaceProperties[static_cast<size_t>(sid)] : nullptr;
                    size_t end = run + 1;
                    while (end < triangleCount) {
                        const size_t nextTri = firstTriangle + end;
                        const int nextId = nextTri < md.triangleSurface.size()
                            ? md.triangleSurface[nextTri] : static_cast<int>(nextTri);
                        const std::vector<Layer>* nextLayers = nullptr;
                        if (nextId >= 0 && static_cast<size_t>(nextId) < e.surfaceFaces.size() &&
                            !e.surfaceFaces[static_cast<size_t>(nextId)].empty())
                            nextLayers = &e.surfaceFaces[static_cast<size_t>(nextId)];
                        if (!nextLayers && e.mesh == "custom" && e.geometrySurface.empty() &&
                            !e.surfaceFaces.empty()) {
                            for (size_t legacyTri = 0; legacyTri < md.triangleSurface.size(); ++legacyTri) {
                                if (md.triangleSurface[legacyTri] != nextId ||
                                    legacyTri >= e.surfaceFaces.size() || e.surfaceFaces[legacyTri].empty()) continue;
                                nextLayers = &e.surfaceFaces[legacyTri];
                                break;
                            }
                        }
                        if (!nextLayers && !e.faces[slot].empty())
                            nextLayers = &e.faces[slot];
                        const auto selectedIt = surfaceMode && selectedSurfaces ? selectedSurfaces->find(k) : (selectedSurfaces ? selectedSurfaces->end() : std::unordered_map<int, std::unordered_set<int>>::const_iterator{});
                        const bool hasEntitySelection = surfaceMode && selectedSurfaces && selectedIt != selectedSurfaces->end();
                        const bool currentSelected = hasEntitySelection ? selectedIt->second.count(sid) != 0 : (surfaceMode && surfaceEntity == k && surfaceId >= 0 && sid == surfaceId);
                        const bool nextSelected = hasEntitySelection ? selectedIt->second.count(nextId) != 0 : (surfaceMode && surfaceEntity == k && surfaceId >= 0 && nextId == surfaceId);
                        const SurfaceProperties* nextProperties =
                            nextId >= 0 && static_cast<size_t>(nextId) < e.surfaceProperties.size()
                                ? &e.surfaceProperties[static_cast<size_t>(nextId)] : nullptr;
                        // A draw range may only combine adjacent triangles when all
                        // per-surface shader inputs match. Otherwise the first surface's
                        // roughness/maps would incorrectly bleed onto following surfaces.
                        if (nextLayers != layers || nextSelected != currentSelected ||
                            nextProperties != surfaceProperties) break;
                        ++end;
                    }

                    const glm::vec2 faceSize(glm::dot(a, md.wU[slot]), glm::dot(a, md.wV[slot]));
                    if (layers) setLayers(*layers, faceSize);
                    else setLayers(noLayers, faceSize);
                    setSurfaceMaps(surfaceProperties);
                    const uint64_t lookup = surfaceLookupKey(k, sid);
                    setPlanarSurface(surfaceProperties, planarSurfaceKeys.count(lookup) ? planarSurfaceKeys[lookup] : 0ull);
                    const auto selectedIt = surfaceMode && selectedSurfaces ? selectedSurfaces->find(k) : (selectedSurfaces ? selectedSurfaces->end() : std::unordered_map<int, std::unordered_set<int>>::const_iterator{});
                    const bool faceSelected = surfaceMode && selectedSurfaces && selectedIt != selectedSurfaces->end() ? selectedIt->second.count(sid) != 0 : (surfaceMode && surfaceEntity == k && surfaceId >= 0 && sid == surfaceId);
                    drawRange(m, e.color, faceSelected ? 1.f : objectHighlight, 0.f,
                        static_cast<int>(tri * 3), static_cast<int>((end - run) * 3));
                    run = end;
                }
            }
        }
        setSurfaceMaps(nullptr);
        if (s.rooms) for (size_t bi = 0; bi < s.rooms->buckets.size(); bi++) {   // комнаты: сшитая геометрия, снаружи и изнутри свои материалы
            const RoomBucket& b = s.rooms->buckets[bi]; const Entity* re = s.get(b.ent); if (!re) continue;
            GLMesh& g = roomMesh(*s.rooms, bi); glBindVertexArray(g.vao);
            const Faces& FS = b.kind ? re->innerFaces : re->faces; glm::vec3 col = b.kind ? re->innerColor : re->color;
            glUniform1i(U("uZone"), iso ? b.zone : 0);
            const std::vector<Layer>* roomLayers = nullptr;
            if (b.surface >= 0 && static_cast<size_t>(b.surface) < re->surfaceFaces.size() &&
                !re->surfaceFaces[static_cast<size_t>(b.surface)].empty())
                roomLayers = &re->surfaceFaces[static_cast<size_t>(b.surface)];
            if (roomLayers) {
                const MeshData& md = getMesh(*re); glm::vec3 a = glm::abs(re->scale);
                setLayers(*roomLayers, glm::vec2(glm::dot(a, md.wU[b.slot]), glm::dot(a, md.wV[b.slot])));
            } else if (FS[b.slot].empty()) {
                const MeshData& md = getMesh(*re); glm::vec3 a = glm::abs(re->scale);
                setLayers(noLayers, glm::vec2(glm::dot(a, md.wU[b.slot]), glm::dot(a, md.wV[b.slot])));
            } else { const MeshData& md = getMesh(*re); glm::vec3 a = glm::abs(re->scale); setLayers(FS[b.slot], glm::vec2(glm::dot(a, md.wU[b.slot]), glm::dot(a, md.wV[b.slot]))); }
            const SurfaceProperties* roomProperties = b.surface >= 0 && static_cast<size_t>(b.surface) < re->surfaceProperties.size()
                ? &re->surfaceProperties[static_cast<size_t>(b.surface)] : nullptr;
            setSurfaceMaps(roomProperties);
            const uint64_t roomLookup = surfaceLookupKey(b.ent, b.surface);
            setPlanarSurface(roomProperties, planarSurfaceKeys.count(roomLookup) ? planarSurfaceKeys[roomLookup] : 0ull);
            const auto roomSelectionIt = surfaceMode && selectedSurfaces ? selectedSurfaces->find(b.ent) : (selectedSurfaces ? selectedSurfaces->end() : std::unordered_map<int, std::unordered_set<int>>::const_iterator{});
            const bool roomSurfaceSelected = surfaceMode && selectedSurfaces && roomSelectionIt != selectedSurfaces->end() ? roomSelectionIt->second.count(b.surface) != 0 : (surfaceMode && surfaceEntity == b.ent && surfaceId >= 0 && b.surface == surfaceId);
            const float roomHighlight = surfaceMode
                ? (roomSurfaceSelected ? 1.f : 0.f)
                : ((b.ent == selected || (selectedMany && selectedMany->count(b.ent))) ? 1.f : 0.f);
            drawRange(glm::mat4(1.f), col, roomHighlight, 0.f, 0, g.verts);
        }
        glUniform1i(U("uZone"), 0);
        glUniform1i(U("uNLay"), 0);
        setSurfaceMaps(nullptr); // Gizmos must not inherit the last room surface reflection/material state.
        if (gizmos) {   // каркасы для света / спавна / триггеров (только в редакторе)
            static Entity boxEnt; const MeshData& bm = getMesh(boxEnt); GLMesh& bg = gl(bm); glBindVertexArray(bg.vao);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            for (auto& [k, e] : s.ents) {
                if (e.type == "mesh") continue;
                glm::vec3 size = e.type == "trigger" ? e.scale : (e.type == "spawn" ? glm::vec3(0.8f, 1.8f, 0.8f) : glm::vec3(0.4f));
                glm::vec3 col = e.type == "light" ? e.color : (e.type == "spawn" ? glm::vec3(0.2f, 1, 0.3f) : glm::vec3(1, 0.45f, 0.1f));
                drawRange(worldOf(e) * glm::scale(glm::mat4(1), size), col, (k == selected || (selectedMany && selectedMany->count(k))) ? 1.f : 0.f, 1.f, 0, bg.verts);
            }
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }
        const uint64_t activeRoomVersion = s.rooms ? s.rooms->version : 0;
        for (auto it = roomGL.begin(); it != roomGL.end();) {
            if (it->second.lastSeen != activeRoomVersion) {
                if (it->second.mesh.vbo) glDeleteBuffers(1, &it->second.mesh.vbo);
                if (it->second.mesh.vao) glDeleteVertexArrays(1, &it->second.mesh.vao);
                it = roomGL.erase(it);
            } else {
                ++it;
            }
        }
        if (!planarCapture) resources.collectUnused();
    }

    // Release GPU caches owned by the active scene while keeping renderer programs and shadow targets.
    // The next scene will lazily rebuild the resources it actually needs.
    void releaseSceneResources() {
        scenePrepareTarget = nullptr;
        scenePrepareTasks.clear();
        scenePrepareCursor = 0;
        scenePrepareDone.clear();
        scenePrepareCompleted = 0;
        resources.clear();
        for (auto& [key, upload] : meshUploads) {
            if (upload.mesh.vbo) glDeleteBuffers(1, &upload.mesh.vbo);
            if (upload.mesh.vao) glDeleteVertexArrays(1, &upload.mesh.vao);
        }
        meshUploads.clear();
        for (auto& [key, build] : environmentBuilds)
            if (build.cube) glDeleteTextures(1, &build.cube);
        environmentBuilds.clear();
        environmentFailures.clear();
        for (auto& entry : environmentCubemaps)
            if (entry.second) glDeleteTextures(1, &entry.second);
        environmentCubemaps.clear();
        for (auto& [key, build] : skyboxBuilds) if (build.cube) glDeleteTextures(1, &build.cube);
        skyboxBuilds.clear();
        skyboxFailures.clear();
        for (auto& entry : skyboxCubemaps) if (entry.second) glDeleteTextures(1, &entry.second);
        skyboxCubemaps.clear();
        for (auto& entry : planarTargets) {
            if (entry.second.color) glDeleteTextures(1, &entry.second.color);
            if (entry.second.depth) glDeleteTextures(1, &entry.second.depth);
            if (entry.second.fbo) glDeleteFramebuffers(1, &entry.second.fbo);
        }
        planarTargets.clear();
        for (auto& [key, upload] : roomUploads) {
            if (upload.mesh.vbo) glDeleteBuffers(1, &upload.mesh.vbo);
            if (upload.mesh.vao) glDeleteVertexArrays(1, &upload.mesh.vao);
        }
        roomUploads.clear();
        for (auto& [key, entry] : roomGL) {
            if (entry.mesh.vbo) glDeleteBuffers(1, &entry.mesh.vbo);
            if (entry.mesh.vao) glDeleteVertexArrays(1, &entry.mesh.vao);
        }
        roomGL.clear();
        planarFrame = 0;
    }

    // Call while the OpenGL context is still current.
    void shutdown() {
        resources.clear();
        for (auto& [key, upload] : meshUploads) {
            if (upload.mesh.vbo) glDeleteBuffers(1, &upload.mesh.vbo);
            if (upload.mesh.vao) glDeleteVertexArrays(1, &upload.mesh.vao);
        }
        meshUploads.clear();
        for (auto& [key, build] : environmentBuilds)
            if (build.cube) glDeleteTextures(1, &build.cube);
        environmentBuilds.clear();
        environmentFailures.clear();
        for (auto& entry : environmentCubemaps) if (entry.second) glDeleteTextures(1, &entry.second);
        environmentCubemaps.clear();
        for (auto& [key, build] : skyboxBuilds) if (build.cube) glDeleteTextures(1, &build.cube);
        skyboxBuilds.clear();
        skyboxFailures.clear();
        for (auto& entry : skyboxCubemaps) if (entry.second) glDeleteTextures(1, &entry.second);
        skyboxCubemaps.clear();
        for (auto& entry : planarTargets) {
            if (entry.second.color) glDeleteTextures(1, &entry.second.color);
            if (entry.second.depth) glDeleteTextures(1, &entry.second.depth);
            if (entry.second.fbo) glDeleteFramebuffers(1, &entry.second.fbo);
        }
        planarTargets.clear();
        for (auto& [key, entry] : roomGL) {
            if (entry.mesh.vbo) glDeleteBuffers(1, &entry.mesh.vbo);
            if (entry.mesh.vao) glDeleteVertexArrays(1, &entry.mesh.vao);
        }
        roomGL.clear();
        if (sunTex) glDeleteTextures(1, &sunTex);
        if (pCube[0] || pCube[1] || pCube[2] || pCube[3]) glDeleteTextures(4, pCube);
        if (sunFbo) glDeleteFramebuffers(1, &sunFbo);
        if (pFbo) glDeleteFramebuffers(1, &pFbo);
        if (prog) glDeleteProgram(prog);
        if (depthProg) glDeleteProgram(depthProg);
        if (skyboxProg) glDeleteProgram(skyboxProg);
        if (skyboxVao) glDeleteVertexArrays(1, &skyboxVao);
        sunTex = sunFbo = pFbo = prog = depthProg = skyboxProg = skyboxVao = 0;
        pCube[0] = pCube[1] = pCube[2] = pCube[3] = 0;
        sunRes = 0; shadowCubeFacesReady = 0; uniformCache.clear();
    }
};
