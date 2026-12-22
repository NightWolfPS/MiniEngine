#pragma once
#include <GL/glew.h>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
#include "Mesh.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

// GPU resource cache. All OpenGL objects are created and destroyed on the render thread
// while the owning OpenGL context is current.
struct ResourceManager {
    struct GLMesh {
        GLuint vao = 0, vbo = 0;
        int verts = 0;
        uint64_t lastUsedFrame = 0;
    };
    struct Texture {
        GLuint id = 0;
        uint64_t lastUsedFrame = 0;
    };

    std::unordered_map<std::string, Texture> textures;
    std::unordered_map<std::string, GLMesh> meshes;
    uint64_t frame = 0;
    uint64_t unusedFrameLimit = 600; // 10 seconds at 60 FPS; avoids churn when switching scenes/UI panels.

    void beginFrame() { ++frame; }

    GLuint texture(const std::string& path) {
        const std::string key = vfs::norm(path);
        auto it = textures.find(key);
        if (it != textures.end()) {
            it->second.lastUsedFrame = frame;
            return it->second.id;
        }

        int w = 0, h = 0, n = 0;
        unsigned char* data = nullptr;
        std::string bytes;
        if (vfs::read(key, bytes) && !bytes.empty() && bytes.size() <= (size_t)0x7fffffff)
            data = stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4);

        std::vector<unsigned char> checker;
        if (!data) {
            std::fprintf(stderr, "[tex] cannot load %s\n", key.c_str());
            w = h = 8;
            checker.resize(8 * 8 * 4);
            for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
                const bool magenta = ((x / 4) + (y / 4)) % 2 != 0;
                unsigned char* p = &checker[(y * 8 + x) * 4];
                p[0] = magenta ? 255 : 30;
                p[1] = magenta ? 0 : 30;
                p[2] = magenta ? 255 : 30;
                p[3] = 255;
            }
        }

        GLuint id = 0;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     data ? (const void*)data : (const void*)checker.data());
        if (data) stbi_image_free(data);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenerateMipmap(GL_TEXTURE_2D);

        textures.emplace(key, Texture{id, frame});
        return id;
    }

    GLMesh& mesh(const MeshData& data) {
        auto it = meshes.find(data.key);
        if (it != meshes.end()) {
            it->second.lastUsedFrame = frame;
            return it->second;
        }

        GLMesh gpu;
        gpu.verts = (int)data.v.size() / 8;
        gpu.lastUsedFrame = frame;
        glGenVertexArrays(1, &gpu.vao);
        glGenBuffers(1, &gpu.vbo);
        glBindVertexArray(gpu.vao);
        glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
        glBufferData(GL_ARRAY_BUFFER, data.v.size() * sizeof(float), data.v.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24);
        glEnableVertexAttribArray(2);
        return meshes.emplace(data.key, gpu).first->second;
    }

    void reload(const std::string& path) {
        auto it = textures.find(vfs::norm(path));
        if (it == textures.end()) return;
        if (it->second.id) glDeleteTextures(1, &it->second.id);
        textures.erase(it);
    }

    void collectUnused() {
        for (auto it = textures.begin(); it != textures.end();) {
            if (frame >= it->second.lastUsedFrame &&
                frame - it->second.lastUsedFrame > unusedFrameLimit) {
                if (it->second.id) glDeleteTextures(1, &it->second.id);
                it = textures.erase(it);
            } else ++it;
        }
        for (auto it = meshes.begin(); it != meshes.end();) {
            GLMesh& gpu = it->second;
            if (frame >= gpu.lastUsedFrame && frame - gpu.lastUsedFrame > unusedFrameLimit) {
                if (gpu.vbo) glDeleteBuffers(1, &gpu.vbo);
                if (gpu.vao) glDeleteVertexArrays(1, &gpu.vao);
                it = meshes.erase(it);
            } else ++it;
        }
    }

    void clear() {
        for (auto& [key, texture] : textures)
            if (texture.id) glDeleteTextures(1, &texture.id);
        for (auto& [key, gpu] : meshes) {
            if (gpu.vbo) glDeleteBuffers(1, &gpu.vbo);
            if (gpu.vao) glDeleteVertexArrays(1, &gpu.vao);
        }
        textures.clear();
        meshes.clear();
    }
};
