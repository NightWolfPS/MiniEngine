#pragma once

#include <GL/glew.h>

#include "UIPaintCommand.hpp"
#include "../ResourceManager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace ui {

// OpenGL 3.3 renderer for Screen Space Overlay paint commands.
// Coordinates are canvas pixels with a top-left origin.
// Rotation is expressed in degrees. Text and Nine-Slice are handled by later stages.
class UIRenderer {
public:
    UIRenderer() = default;
    UIRenderer(const UIRenderer&) = delete;
    UIRenderer& operator=(const UIRenderer&) = delete;

    bool initialize() {
        if (program_ && vao_ && vbo_) return true;

        static const char* vertexSource = R"(
#version 330 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;

uniform vec2 uViewport;

out vec2 vUV;
out vec4 vColor;

void main() {
    vec2 ndc = vec2(
        (aPosition.x / uViewport.x) * 2.0 - 1.0,
        1.0 - (aPosition.y / uViewport.y) * 2.0
    );
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUV = aUV;
    vColor = aColor;
}
)";

        static const char* fragmentSource = R"(
#version 330 core
in vec2 vUV;
in vec4 vColor;

uniform sampler2D uTexture;
uniform int uTextured;

out vec4 FragColor;

void main() {
    vec4 sampleColor = uTextured != 0 ? texture(uTexture, vUV) : vec4(1.0);
    FragColor = sampleColor * vColor;
}
)";

        const GLuint vertex = compileShader(GL_VERTEX_SHADER, vertexSource);
        const GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentSource);
        if (!vertex || !fragment) {
            if (vertex) glDeleteShader(vertex);
            if (fragment) glDeleteShader(fragment);
            return false;
        }

        const GLuint program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        glDeleteShader(vertex);
        glDeleteShader(fragment);

        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[2048]{};
            glGetProgramInfoLog(program, (GLsizei)sizeof(log), nullptr, log);
            std::fprintf(stderr, "[ui] shader link failed: %s\n", log);
            glDeleteProgram(program);
            return false;
        }

        GLint previousVao = 0;
        GLint previousArrayBuffer = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);

        GLuint vao = 0;
        GLuint vbo = 0;
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 8 * 6, nullptr, GL_STREAM_DRAW);

        constexpr GLsizei stride = (GLsizei)(sizeof(float) * 8);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void*)(sizeof(float) * 2));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void*)(sizeof(float) * 4));

        glBindVertexArray((GLuint)previousVao);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)previousArrayBuffer);

        program_ = program;
        vao_ = vao;
        vbo_ = vbo;
        viewportLocation_ = glGetUniformLocation(program_, "uViewport");
        textureLocation_ = glGetUniformLocation(program_, "uTexture");
        texturedLocation_ = glGetUniformLocation(program_, "uTextured");
        return true;
    }

    void shutdown() {
        if (vbo_) glDeleteBuffers(1, &vbo_);
        if (vao_) glDeleteVertexArrays(1, &vao_);
        if (program_) glDeleteProgram(program_);
        vbo_ = vao_ = program_ = 0;
        viewportLocation_ = textureLocation_ = texturedLocation_ = -1;
    }

    bool ready() const { return program_ != 0 && vao_ != 0 && vbo_ != 0; }

    void draw(const UIPaintCommandList& commands,
              int viewportWidth,
              int viewportHeight,
              ResourceManager& resources) {
        if (!ready() || viewportWidth <= 0 || viewportHeight <= 0 || commands.empty())
            return;

        struct Vertex {
            float x, y, u, v;
            float r, g, b, a;
        };
        struct Batch {
            GLint first = 0;
            GLsizei count = 0;
            GLuint texture = 0;
            bool textured = false;
        };

        std::vector<Vertex> vertices;
        std::vector<Batch> batches;
        vertices.reserve(commands.size() * 6);
        batches.reserve(commands.size());

        auto finite = [](float value, float fallback) {
            return std::isfinite(value) ? value : fallback;
        };

        auto addQuad = [&](const UIPaintCommand& command, GLuint texture,
                           bool textured, float u0, float v0, float u1, float v1) {
            const float x = finite(command.rect.position.x, 0.f);
            const float y = finite(command.rect.position.y, 0.f);
            const float width = std::max(0.f, finite(command.rect.size.x, 0.f));
            const float height = std::max(0.f, finite(command.rect.size.y, 0.f));
            if (width <= 0.f || height <= 0.f) return;

            const float sx = finite(command.scale.x, 1.f);
            const float sy = finite(command.scale.y, 1.f);
            const float px = x + width * std::clamp(finite(command.pivot.x, 0.5f), 0.f, 1.f);
            const float py = y + height * std::clamp(finite(command.pivot.y, 0.5f), 0.f, 1.f);
            const float angle = finite(command.rotation, 0.f) * 0.01745329251994329577f;
            const float cosine = std::cos(angle);
            const float sine = std::sin(angle);

            auto transformPoint = [&](float localX, float localY) -> UIVec2 {
                const float scaledX = localX * sx;
                const float scaledY = localY * sy;
                return {
                    px + scaledX * cosine - scaledY * sine,
                    py + scaledX * sine + scaledY * cosine
                };
            };

            const UIColor color{
                std::clamp(finite(command.color.r, 1.f), 0.f, 1.f),
                std::clamp(finite(command.color.g, 1.f), 0.f, 1.f),
                std::clamp(finite(command.color.b, 1.f), 0.f, 1.f),
                std::clamp(finite(command.color.a, 1.f), 0.f, 1.f)
            };

            const UIVec2 p0 = transformPoint(-width * finite(command.pivot.x, 0.5f),
                                             -height * finite(command.pivot.y, 0.5f));
            const UIVec2 p1 = transformPoint(width * (1.f - finite(command.pivot.x, 0.5f)),
                                             -height * finite(command.pivot.y, 0.5f));
            const UIVec2 p2 = transformPoint(width * (1.f - finite(command.pivot.x, 0.5f)),
                                             height * (1.f - finite(command.pivot.y, 0.5f)));
            const UIVec2 p3 = transformPoint(-width * finite(command.pivot.x, 0.5f),
                                             height * (1.f - finite(command.pivot.y, 0.5f)));

            const Vertex quad[6] = {
                {p0.x,p0.y,u0,v0,color.r,color.g,color.b,color.a},
                {p1.x,p1.y,u1,v0,color.r,color.g,color.b,color.a},
                {p2.x,p2.y,u1,v1,color.r,color.g,color.b,color.a},
                {p0.x,p0.y,u0,v0,color.r,color.g,color.b,color.a},
                {p2.x,p2.y,u1,v1,color.r,color.g,color.b,color.a},
                {p3.x,p3.y,u0,v1,color.r,color.g,color.b,color.a}
            };

            const GLint first = (GLint)vertices.size();
            vertices.insert(vertices.end(), std::begin(quad), std::end(quad));
            if (!batches.empty() &&
                batches.back().texture == texture &&
                batches.back().textured == textured &&
                batches.back().first + batches.back().count == first) {
                batches.back().count += 6;
            } else {
                batches.push_back({first, 6, texture, textured});
            }
        };

        // Capture state before resolving textures: ResourceManager may bind new textures.
        GLint previousProgram = 0, previousVao = 0, previousArrayBuffer = 0;
        GLint previousActiveTexture = 0, previousTexture0 = 0;
        GLint previousBlendSrcRGB = 0, previousBlendDstRGB = 0;
        GLint previousBlendSrcAlpha = 0, previousBlendDstAlpha = 0;
        GLint previousBlendEquationRGB = 0, previousBlendEquationAlpha = 0;
        GLboolean previousBlend = glIsEnabled(GL_BLEND);
        GLboolean previousDepth = glIsEnabled(GL_DEPTH_TEST);
        GLboolean previousCull = glIsEnabled(GL_CULL_FACE);
        GLboolean previousScissor = glIsEnabled(GL_SCISSOR_TEST);
        GLboolean previousDepthMask = GL_TRUE;
        GLboolean previousColorMask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
        GLint previousScissorBox[4]{};
        glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
        glGetIntegerv(GL_BLEND_SRC_RGB, &previousBlendSrcRGB);
        glGetIntegerv(GL_BLEND_DST_RGB, &previousBlendDstRGB);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &previousBlendSrcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &previousBlendDstAlpha);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &previousBlendEquationRGB);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &previousBlendEquationAlpha);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthMask);
        glGetBooleanv(GL_COLOR_WRITEMASK, previousColorMask);
        glGetIntegerv(GL_SCISSOR_BOX, previousScissorBox);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture0);

        for (const UIPaintCommand& command : commands.commands()) {
            if (command.type == UIPaintCommandType::FillRect) {
                addQuad(command, 0, false, 0.f, 0.f, 1.f, 1.f);
            } else if (command.type == UIPaintCommandType::Image) {
                if (command.resourceId.empty()) continue;
                const GLuint texture = resources.texture(command.resourceId);
                if (!texture) continue;

                float u0 = 0.f, v0 = 1.f, u1 = 1.f, v1 = 0.f;
                if (command.hasSourceRect) {
                    GLint textureWidth = 0, textureHeight = 0;
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
                    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);
                    if (textureWidth > 0 && textureHeight > 0) {
                        const float sx = finite(command.sourceRect.position.x, 0.f);
                        const float sy = finite(command.sourceRect.position.y, 0.f);
                        const float sw = std::max(0.f, finite(command.sourceRect.size.x, 0.f));
                        const float sh = std::max(0.f, finite(command.sourceRect.size.y, 0.f));
                        u0 = std::clamp(sx / textureWidth, 0.f, 1.f);
                        u1 = std::clamp((sx + sw) / textureWidth, 0.f, 1.f);
                        v0 = 1.f - std::clamp(sy / textureHeight, 0.f, 1.f);
                        v1 = 1.f - std::clamp((sy + sh) / textureHeight, 0.f, 1.f);
                    }
                }
                addQuad(command, texture, true, u0, v0, u1, v1);
            }
            // Text and Nine-Slice intentionally remain for their dedicated stages.
        }

        if (!vertices.empty()) {
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glUseProgram(program_);
            glUniform2f(viewportLocation_, (float)viewportWidth, (float)viewportHeight);
            glUniform1i(textureLocation_, 0);
            glBindVertexArray(vao_);
            glBindBuffer(GL_ARRAY_BUFFER, vbo_);
            glBufferData(GL_ARRAY_BUFFER,
                         (GLsizeiptr)(vertices.size() * sizeof(Vertex)),
                         vertices.data(), GL_STREAM_DRAW);

            for (const Batch& batch : batches) {
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, batch.texture);
                glUniform1i(texturedLocation_, batch.textured ? 1 : 0);
                glDrawArrays(GL_TRIANGLES, batch.first, batch.count);
            }
        }

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, (GLuint)previousTexture0);
        glActiveTexture((GLenum)previousActiveTexture);
        glBindVertexArray((GLuint)previousVao);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)previousArrayBuffer);
        glUseProgram((GLuint)previousProgram);

        if (previousBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (previousDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (previousCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        if (previousScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        glBlendEquationSeparate((GLenum)previousBlendEquationRGB, (GLenum)previousBlendEquationAlpha);
        glBlendFuncSeparate((GLenum)previousBlendSrcRGB, (GLenum)previousBlendDstRGB,
                            (GLenum)previousBlendSrcAlpha, (GLenum)previousBlendDstAlpha);
        glDepthMask(previousDepthMask);
        glColorMask(previousColorMask[0], previousColorMask[1],
                    previousColorMask[2], previousColorMask[3]);
        glScissor(previousScissorBox[0], previousScissorBox[1],
                  previousScissorBox[2], previousScissorBox[3]);
    }

private:
    static GLuint compileShader(GLenum type, const char* source) {
        const GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);

        GLint compiled = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            char log[2048]{};
            glGetShaderInfoLog(shader, (GLsizei)sizeof(log), nullptr, log);
            std::fprintf(stderr, "[ui] shader compile failed: %s\n", log);
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLint viewportLocation_ = -1;
    GLint textureLocation_ = -1;
    GLint texturedLocation_ = -1;
};

} // namespace ui
