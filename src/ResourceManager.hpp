#pragma once
#include <GL/glew.h>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
#include <deque>
#include <memory>
#include <limits>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <utility>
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
    // External owners (for example UI documents) keep cached textures alive
    // independently of their last-used frame.
    std::unordered_map<std::string, std::size_t> textureReferences;
    std::unordered_map<std::string, GLMesh> meshes;
    uint64_t frame = 0;
    uint64_t unusedFrameLimit = 600; // 10 seconds at 60 FPS; avoids churn when switching scenes/UI panels.

    struct DecodedTexture {
        int width = 0, height = 0;
        std::vector<unsigned char> pixels;
        bool ready = false, valid = false;
    };
    struct DecodeJob {
        std::string path;
        uint64_t generation = 0;
        std::shared_ptr<DecodedTexture> result;
    };
    std::mutex decodeMutex;
    std::condition_variable decodeWake;
    std::deque<DecodeJob> decodeQueue;
    std::unordered_map<std::string, std::shared_ptr<DecodedTexture>> decodedTextures;
    std::thread decodeThread;
    bool decodeStopping = false;
    uint64_t decodeGeneration = 1;

    struct TextureUpload {
        std::shared_ptr<DecodedTexture> decoded;
        GLuint id = 0;
        int width = 0, height = 0;
        int level = 0, levels = 1, row = 0;
        size_t uploadedPixels = 0, totalPixels = 0;
        std::vector<unsigned char> sourcePixels;
        std::vector<unsigned char> nextPixels;
    };
    std::unordered_map<std::string, TextureUpload> textureUploads;

    struct DecodedHDRI {
        int width = 0, height = 0;
        std::vector<float> pixels;
        bool ready = false, valid = false;
    };
    std::mutex hdriMutex;
    std::condition_variable hdriWake;
    std::deque<std::pair<std::string, uint64_t>> hdriQueue;
    std::unordered_map<std::string, std::shared_ptr<DecodedHDRI>> decodedHDRIs;
    std::thread hdriThread;
    bool hdriStopping = false;
    uint64_t hdriGeneration = 1;

    ResourceManager()
        : decodeThread([this]() { decodeWorker(); }),
          hdriThread([this]() { hdriDecodeWorker(); }) {}
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;
    ~ResourceManager() { stopDecodeWorker(); stopHDRIWorker(); }

    void stopDecodeWorker() {
        {
            std::lock_guard<std::mutex> lock(decodeMutex);
            decodeStopping = true;
            decodeQueue.clear();
        }
        decodeWake.notify_all();
        if (decodeThread.joinable()) decodeThread.join();
    }

    void stopHDRIWorker() {
        {
            std::lock_guard<std::mutex> lock(hdriMutex);
            hdriStopping = true;
            hdriQueue.clear();
        }
        hdriWake.notify_all();
        if (hdriThread.joinable()) hdriThread.join();
    }

    void hdriDecodeWorker() {
        for (;;) {
            std::string path;
            uint64_t generation = 0;
            std::shared_ptr<DecodedHDRI> result;
            {
                std::unique_lock<std::mutex> lock(hdriMutex);
                hdriWake.wait(lock, [&]() {
                    if (hdriStopping) return true;
                    for (const auto& entry : decodedHDRIs)
                        if (entry.second->ready) return false;
                    return !hdriQueue.empty();
                });
                if (hdriStopping) return;
                path = std::move(hdriQueue.front().first);
                generation = hdriQueue.front().second;
                hdriQueue.pop_front();
                auto it = decodedHDRIs.find(path);
                if (it == decodedHDRIs.end()) continue;
                result = it->second;
            }

            std::string bytes;
            DecodedHDRI decoded;
            if (vfs::read(path, bytes) && !bytes.empty() && bytes.size() <= (size_t)0x7fffffff) {
                int channels = 0;
                float* data = stbi_loadf_from_memory(
                    (const stbi_uc*)bytes.data(), (int)bytes.size(),
                    &decoded.width, &decoded.height, &channels, 3);
                if (data && decoded.width >= 4 && decoded.height >= 2) {
                    const size_t count = (size_t)decoded.width * (size_t)decoded.height * 3;
                    decoded.pixels.assign(data, data + count);
                    decoded.valid = true;
                }
                if (data) stbi_image_free(data);
            }

            {
                std::lock_guard<std::mutex> lock(hdriMutex);
                auto it = decodedHDRIs.find(path);
                if (generation == hdriGeneration && it != decodedHDRIs.end() && it->second == result) {
                    result->width = decoded.width;
                    result->height = decoded.height;
                    result->pixels = std::move(decoded.pixels);
                    result->valid = decoded.valid;
                    result->ready = true;
                }
            }
        }
    }

    void requestHDRIDecode(const std::string& path0) {
        const std::string key = vfs::norm(path0);
        if (key.empty()) return;
        {
            std::lock_guard<std::mutex> lock(hdriMutex);
            if (hdriStopping || decodedHDRIs.find(key) != decodedHDRIs.end()) return;
            auto result = std::make_shared<DecodedHDRI>();
            decodedHDRIs.emplace(key, result);
            hdriQueue.emplace_back(key, hdriGeneration);
        }
        hdriWake.notify_one();
    }

    std::shared_ptr<DecodedHDRI> takeDecodedHDRI(const std::string& path0) {
        const std::string key = vfs::norm(path0);
        std::lock_guard<std::mutex> lock(hdriMutex);
        auto it = decodedHDRIs.find(key);
        if (it == decodedHDRIs.end() || !it->second->ready) return {};
        auto result = std::move(it->second);
        decodedHDRIs.erase(it);
        hdriWake.notify_one();
        return result;
    }

    void discardDecodedHDRIs() {
        std::lock_guard<std::mutex> lock(hdriMutex);
        ++hdriGeneration;
        hdriQueue.clear();
        decodedHDRIs.clear();
    }

    void decodeWorker() {
        for (;;) {
            DecodeJob job;
            {
                std::unique_lock<std::mutex> lock(decodeMutex);
                decodeWake.wait(lock, [&]() {
                    if (decodeStopping) return true;
                    size_t readyCount = 0;
                    for (const auto& entry : decodedTextures)
                        if (entry.second->ready) ++readyCount;
                    return !decodeQueue.empty() && readyCount < 2;
                });
                if (decodeStopping) return;
                job = std::move(decodeQueue.front());
                decodeQueue.pop_front();
            }

            std::string bytes;
            DecodedTexture decoded;
            if (vfs::read(job.path, bytes) && !bytes.empty() && bytes.size() <= (size_t)0x7fffffff) {
                int channels = 0;
                unsigned char* data = stbi_load_from_memory(
                    (const stbi_uc*)bytes.data(), (int)bytes.size(),
                    &decoded.width, &decoded.height, &channels, 4);
                if (data && decoded.width > 0 && decoded.height > 0) {
                    const size_t byteCount = (size_t)decoded.width * (size_t)decoded.height * 4;
                    decoded.pixels.assign(data, data + byteCount);
                    decoded.valid = true;
                }
                if (data) stbi_image_free(data);
            }

            {
                std::lock_guard<std::mutex> lock(decodeMutex);
                auto it = decodedTextures.find(job.path);
                if (job.generation == decodeGeneration && it != decodedTextures.end() && it->second == job.result) {
                    job.result->width = decoded.width;
                    job.result->height = decoded.height;
                    job.result->pixels = std::move(decoded.pixels);
                    job.result->valid = decoded.valid;
                    job.result->ready = true;
                }
            }
        }
    }

    void requestTextureDecode(const std::string& path0) {
        const std::string key = vfs::norm(path0);
        if (key.empty() || textures.find(key) != textures.end() ||
            textureUploads.find(key) != textureUploads.end()) return;
        {
            std::lock_guard<std::mutex> lock(decodeMutex);
            if (decodeStopping || decodedTextures.find(key) != decodedTextures.end()) return;
            auto result = std::make_shared<DecodedTexture>();
            decodedTextures.emplace(key, result);
            decodeQueue.push_back({key, decodeGeneration, std::move(result)});
        }
        decodeWake.notify_one();
    }

    void discardDecodedTextures() {
        std::lock_guard<std::mutex> lock(decodeMutex);
        ++decodeGeneration;
        decodeQueue.clear();
        decodedTextures.clear();
    }

    GLuint createTexture(const std::string& key, int w, int h, const unsigned char* pixels) {
        GLuint id = 0;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenerateMipmap(GL_TEXTURE_2D);
        textures.emplace(key, Texture{id, frame});
        return id;
    }

    bool uploadDecodedTexture(const std::string& path0) {
        const std::string key = vfs::norm(path0);
        if (textures.find(key) != textures.end()) return true;

        auto uploadIt = textureUploads.find(key);
        if (uploadIt == textureUploads.end()) {
            std::shared_ptr<DecodedTexture> decoded;
            {
                std::lock_guard<std::mutex> lock(decodeMutex);
                auto it = decodedTextures.find(key);
                if (it == decodedTextures.end() || !it->second->ready) return false;
                decoded = it->second;
            }

            if (!decoded->valid || decoded->width <= 0 || decoded->height <= 0 ||
                decoded->pixels.empty()) {
                {
                    std::lock_guard<std::mutex> lock(decodeMutex);
                    auto it = decodedTextures.find(key);
                    if (it != decodedTextures.end() && it->second == decoded)
                        decodedTextures.erase(it);
                }
                decodeWake.notify_one();
                std::fprintf(stderr, "[tex] cannot load %s\\n", key.c_str());
                std::vector<unsigned char> checker(8 * 8 * 4);
                for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
                    const bool magenta = ((x / 4) + (y / 4)) % 2 != 0;
                    unsigned char* p = &checker[(y * 8 + x) * 4];
                    p[0] = magenta ? 255 : 30; p[1] = magenta ? 0 : 30;
                    p[2] = magenta ? 255 : 30; p[3] = 255;
                }
                createTexture(key, 8, 8, checker.data());
                return true;
            }

            TextureUpload upload;
            upload.decoded = decoded;
            upload.width = decoded->width;
            upload.height = decoded->height;
            upload.sourcePixels = std::move(decoded->pixels);
            for (int w = upload.width, h = upload.height;;) {
                upload.totalPixels += (size_t)w * (size_t)h;
                ++upload.levels;
                if (w == 1 && h == 1) break;
                w = std::max(1, w / 2);
                h = std::max(1, h / 2);
            }
            upload.levels = std::max(1, upload.levels - 1);

            glGenTextures(1, &upload.id);
            glBindTexture(GL_TEXTURE_2D, upload.id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, upload.levels - 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, upload.width, upload.height,
                         0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            uploadIt = textureUploads.emplace(key, std::move(upload)).first;
        }

        TextureUpload& upload = uploadIt->second;
        constexpr size_t maxPixelsPerStep = 262144;
        glBindTexture(GL_TEXTURE_2D, upload.id);

        if (upload.level == 0) {
            const int rows = std::max(1, (int)(maxPixelsPerStep / (size_t)upload.width));
            const int rowCount = std::min(rows, upload.height - upload.row);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, upload.row, upload.width, rowCount,
                            GL_RGBA, GL_UNSIGNED_BYTE,
                            upload.sourcePixels.data() + (size_t)upload.row * upload.width * 4);
            upload.row += rowCount;
            upload.uploadedPixels += (size_t)upload.width * rowCount;
            if (upload.row < upload.height) return false;
            if (upload.levels == 1) {
                textures.emplace(key, Texture{upload.id, frame});
                upload.id = 0;
                auto decoded = upload.decoded;
                textureUploads.erase(uploadIt);
                {
                    std::lock_guard<std::mutex> lock(decodeMutex);
                    auto it = decodedTextures.find(key);
                    if (it != decodedTextures.end() && it->second == decoded)
                        decodedTextures.erase(it);
                }
                decodeWake.notify_one();
                return true;
            }
            upload.level = 1;
            upload.row = 0;
            return false;
        }

        const int nextWidth = std::max(1, upload.width / 2);
        const int nextHeight = std::max(1, upload.height / 2);
        if (upload.nextPixels.empty()) {
            upload.nextPixels.resize((size_t)nextWidth * nextHeight * 4);
            glTexImage2D(GL_TEXTURE_2D, upload.level, GL_RGBA8, nextWidth, nextHeight,
                         0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }

        const int rows = std::max(1, (int)(maxPixelsPerStep / (size_t)nextWidth));
        const int rowCount = std::min(rows, nextHeight - upload.row);
        for (int y = upload.row; y < upload.row + rowCount; ++y) {
            const int sy0 = std::min(y * 2, upload.height - 1);
            const int sy1 = std::min(sy0 + 1, upload.height - 1);
            for (int x = 0; x < nextWidth; ++x) {
                const int sx0 = std::min(x * 2, upload.width - 1);
                const int sx1 = std::min(sx0 + 1, upload.width - 1);
                const size_t dst = ((size_t)y * nextWidth + x) * 4;
                const size_t p00 = ((size_t)sy0 * upload.width + sx0) * 4;
                const size_t p10 = ((size_t)sy0 * upload.width + sx1) * 4;
                const size_t p01 = ((size_t)sy1 * upload.width + sx0) * 4;
                const size_t p11 = ((size_t)sy1 * upload.width + sx1) * 4;
                for (int c = 0; c < 4; ++c) {
                    const unsigned sum = (unsigned)upload.sourcePixels[p00 + c] +
                        (unsigned)upload.sourcePixels[p10 + c] +
                        (unsigned)upload.sourcePixels[p01 + c] +
                        (unsigned)upload.sourcePixels[p11 + c];
                    upload.nextPixels[dst + c] = (unsigned char)((sum + 2u) / 4u);
                }
            }
        }

        glTexSubImage2D(GL_TEXTURE_2D, upload.level, 0, upload.row, nextWidth, rowCount,
                        GL_RGBA, GL_UNSIGNED_BYTE,
                        upload.nextPixels.data() + (size_t)upload.row * nextWidth * 4);
        upload.row += rowCount;
        upload.uploadedPixels += (size_t)nextWidth * rowCount;
        if (upload.row < nextHeight) return false;

        upload.sourcePixels.swap(upload.nextPixels);
        upload.nextPixels.clear();
        upload.width = nextWidth;
        upload.height = nextHeight;
        upload.row = 0;
        ++upload.level;
        if (upload.level < upload.levels) return false;

        textures.emplace(key, Texture{upload.id, frame});
        upload.id = 0;
        auto decoded = upload.decoded;
        textureUploads.erase(uploadIt);
        {
            std::lock_guard<std::mutex> lock(decodeMutex);
            auto it = decodedTextures.find(key);
            if (it != decodedTextures.end() && it->second == decoded)
                decodedTextures.erase(it);
        }
        decodeWake.notify_one();
        return true;
    }

    float textureUploadProgress(const std::string& path0) const {
        const std::string key = vfs::norm(path0);
        if (textures.find(key) != textures.end()) return 1.f;
        auto it = textureUploads.find(key);
        if (it == textureUploads.end() || it->second.totalPixels == 0) return 0.f;
        return std::clamp((float)it->second.uploadedPixels /
                          (float)it->second.totalPixels, 0.f, 1.f);
    }

    void beginFrame() { ++frame; }

    bool retainTexture(const std::string& path) {
        const std::string key = vfs::norm(path);
        if (key.empty()) return false;

        auto& references = textureReferences[key];
        if (references == std::numeric_limits<std::size_t>::max()) return false;
        ++references;
        return true;
    }

    bool releaseTexture(const std::string& path) {
        const std::string key = vfs::norm(path);
        if (key.empty()) return false;

        auto it = textureReferences.find(key);
        if (it == textureReferences.end()) return false;
        if (it->second > 1) {
            --it->second;
        } else {
            textureReferences.erase(it);
        }
        return true;
    }

    std::size_t textureReferenceCount(const std::string& path) const {
        const std::string key = vfs::norm(path);
        const auto it = textureReferences.find(key);
        return it == textureReferences.end() ? 0 : it->second;
    }

    GLuint texture(const std::string& path) {
        const std::string key = vfs::norm(path);
        auto it = textures.find(key);
        if (it != textures.end()) {
            it->second.lastUsedFrame = frame;
            return it->second.id;
        }

        int w = 0, h = 0, channels = 0;
        unsigned char* data = nullptr;
        std::string bytes;
        if (vfs::read(key, bytes) && !bytes.empty() && bytes.size() <= (size_t)0x7fffffff)
            data = stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, &channels, 4);
        if (data) {
            GLuint id = createTexture(key, w, h, data);
            stbi_image_free(data);
            return id;
        }

        std::fprintf(stderr, "[tex] cannot load %s\\n", key.c_str());
        std::vector<unsigned char> checker(8 * 8 * 4);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            const bool magenta = ((x / 4) + (y / 4)) % 2 != 0;
            unsigned char* p = &checker[(y * 8 + x) * 4];
            p[0] = magenta ? 255 : 30; p[1] = magenta ? 0 : 30;
            p[2] = magenta ? 255 : 30; p[3] = 255;
        }
        return createTexture(key, 8, 8, checker.data());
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
        const std::string key = vfs::norm(path);
        auto pending = textureUploads.find(key);
        if (pending != textureUploads.end()) {
            if (pending->second.id) glDeleteTextures(1, &pending->second.id);
            textureUploads.erase(pending);
        }
        {
            std::lock_guard<std::mutex> lock(decodeMutex);
            decodedTextures.erase(key);
        }
        decodeWake.notify_one();
        auto it = textures.find(key);
        if (it == textures.end()) return;
        if (it->second.id) glDeleteTextures(1, &it->second.id);
        textures.erase(it);
    }

    void collectUnused() {
        for (auto it = textures.begin(); it != textures.end();) {
            const auto references = textureReferences.find(it->first);
            const bool retained = references != textureReferences.end() && references->second > 0;
            if (!retained && frame >= it->second.lastUsedFrame &&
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
        for (auto& [key, upload] : textureUploads)
            if (upload.id) glDeleteTextures(1, &upload.id);
        textureUploads.clear();
        discardDecodedTextures();
        discardDecodedHDRIs();
        for (auto& [key, texture] : textures)
            if (texture.id) glDeleteTextures(1, &texture.id);
        for (auto& [key, gpu] : meshes) {
            if (gpu.vbo) glDeleteBuffers(1, &gpu.vbo);
            if (gpu.vao) glDeleteVertexArrays(1, &gpu.vao);
        }
        textures.clear();
        textureReferences.clear();
        meshes.clear();
    }
};
