#pragma once

#include <GL/glew.h>

#include "UIPaintCommand.hpp"
#include "UIFontManager.hpp"
#include "../ResourceManager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace ui {

// OpenGL 3.3 renderer for Screen Space Overlay paint commands.
// Coordinates are canvas pixels with a top-left origin.
// Rotation is expressed in degrees. Image Nine-Slice borders are source-pixel units.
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
uniform int uTextured; // 0 = solid, 1 = RGBA image, 2 = grayscale glyph

out vec4 FragColor;

void main() {
    if (uTextured == 2) {
        float coverage = texture(uTexture, vUV).r;
        FragColor = vec4(vColor.rgb, vColor.a * coverage);
    } else {
        vec4 sampleColor = uTextured == 1 ? texture(uTexture, vUV) : vec4(1.0);
        FragColor = sampleColor * vColor;
    }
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
        for (GLuint texture : glyphTextures_) if (texture) glDeleteTextures(1, &texture);
        glyphTextures_.clear();
        glyphAtlasRevisions_.clear();
        vbo_ = vao_ = program_ = 0;
        viewportLocation_ = textureLocation_ = texturedLocation_ = -1;
    }

    bool ready() const { return program_ != 0 && vao_ != 0 && vbo_ != 0; }

    void draw(const UIPaintCommandList& commands,
              int viewportWidth,
              int viewportHeight,
              ResourceManager& resources,
              UIFontManager& fonts) {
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
            int textureMode = 0;
            bool hasClipRect = false;
            UIRect clipRect{};
        };

        std::vector<Vertex> vertices;
        std::vector<Batch> batches;
        vertices.reserve(commands.size() * 6);
        batches.reserve(commands.size());

        auto finite = [](float value, float fallback) {
            return std::isfinite(value) ? value : fallback;
        };

        auto addQuadRegion = [&](const UIPaintCommand& command, GLuint texture,
                                 int textureMode, float u0, float v0, float u1, float v1,
                                 float regionX, float regionY,
                                 float regionWidth, float regionHeight) {
            const float x = finite(command.rect.position.x, 0.f);
            const float y = finite(command.rect.position.y, 0.f);
            const float width = std::max(0.f, finite(command.rect.size.x, 0.f));
            const float height = std::max(0.f, finite(command.rect.size.y, 0.f));
            if (width <= 0.f || height <= 0.f ||
                regionWidth <= 0.f || regionHeight <= 0.f) return;

            const float pivotX = std::clamp(finite(command.pivot.x, 0.5f), 0.f, 1.f);
            const float pivotY = std::clamp(finite(command.pivot.y, 0.5f), 0.f, 1.f);
            const float sx = finite(command.scale.x, 1.f);
            const float sy = finite(command.scale.y, 1.f);
            const float px = x + width * pivotX;
            const float py = y + height * pivotY;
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

            const float left = regionX - width * pivotX;
            const float top = regionY - height * pivotY;
            const float right = left + regionWidth;
            const float bottom = top + regionHeight;
            const UIVec2 p0 = transformPoint(left, top);
            const UIVec2 p1 = transformPoint(right, top);
            const UIVec2 p2 = transformPoint(right, bottom);
            const UIVec2 p3 = transformPoint(left, bottom);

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
            const bool sameClip = !batches.empty() &&
                batches.back().hasClipRect == command.hasClipRect &&
                (!command.hasClipRect ||
                 (batches.back().clipRect.position.x == command.clipRect.position.x &&
                  batches.back().clipRect.position.y == command.clipRect.position.y &&
                  batches.back().clipRect.size.x == command.clipRect.size.x &&
                  batches.back().clipRect.size.y == command.clipRect.size.y));
            if (!batches.empty() &&
                batches.back().texture == texture &&
                batches.back().textureMode == textureMode &&
                batches.back().first + batches.back().count == first &&
                sameClip) {
                batches.back().count += 6;
            } else {
                batches.push_back({first, 6, texture, textureMode,
                                   command.hasClipRect, command.clipRect});
            }
        };

        auto addQuad = [&](const UIPaintCommand& command, GLuint texture,
                           int textureMode, float u0, float v0, float u1, float v1) {
            addQuadRegion(command, texture, textureMode, u0, v0, u1, v1,
                          0.f, 0.f,
                          std::max(0.f, finite(command.rect.size.x, 0.f)),
                          std::max(0.f, finite(command.rect.size.y, 0.f)));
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
        const GLint previousUnpackAlignment = [&]() { GLint value = 4; glGetIntegerv(GL_UNPACK_ALIGNMENT, &value); return value; }();
        // Prepare each text command once. The resulting glyph quads are kept
        // until atlas synchronization finishes, then emitted in paint order.
        struct PendingTextQuad {
            UIPaintCommand command;
            std::size_t atlasPage = 0;
            float u0 = 0.f, v0 = 0.f, u1 = 1.f, v1 = 0.f;
        };
        std::vector<std::vector<PendingTextQuad>> pendingText(commands.size());
        for (std::size_t i = 0; i < commands.size(); ++i) {
            const UIPaintCommand& command = commands.commands()[i];
            if (command.type != UIPaintCommandType::Text) continue;
            auto collectQuad = [&](const UIPaintCommand& quad, std::size_t page,
                                   int, float u0, float v0, float u1, float v1) {
                pendingText[i].push_back({quad, page, u0, v0, u1, v1});
            };
            drawText(command, fonts, collectQuad);
        }
        syncGlyphAtlas(fonts);

        for (std::size_t commandIndex = 0; commandIndex < commands.size(); ++commandIndex) {
            const UIPaintCommand& command = commands.commands()[commandIndex];
            if (command.type == UIPaintCommandType::FillRect) {
                addQuad(command, 0, 0, 0.f, 0.f, 1.f, 1.f);
            } else if (command.type == UIPaintCommandType::Image) {
                if (command.resourceId.empty()) continue;
                const GLuint texture = resources.texture(command.resourceId);
                if (!texture) continue;

                GLint textureWidth = 0, textureHeight = 0;
                if (command.hasSourceRect || command.nineSliceEnabled || command.tileEnabled ||
                    command.imageFitMode != UIImageFitMode::Stretch) {
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
                    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);
                }

                if (command.nineSliceEnabled && textureWidth > 0 && textureHeight > 0) {
                    const float sourceX = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.x, 0.f) : 0.f,
                        0.f, (float)textureWidth);
                    const float sourceY = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.y, 0.f) : 0.f,
                        0.f, (float)textureHeight);
                    const float sourceWidth = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.x, 0.f) : (float)textureWidth,
                        0.f, (float)textureWidth - sourceX);
                    const float sourceHeight = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.y, 0.f) : (float)textureHeight,
                        0.f, (float)textureHeight - sourceY);

                    if (sourceWidth <= 0.f || sourceHeight <= 0.f) continue;

                    float sourceLeft = std::clamp(finite(command.nineSliceBorders.left, 0.f), 0.f, sourceWidth);
                    float sourceRight = std::clamp(finite(command.nineSliceBorders.right, 0.f), 0.f, sourceWidth);
                    float sourceTop = std::clamp(finite(command.nineSliceBorders.top, 0.f), 0.f, sourceHeight);
                    float sourceBottom = std::clamp(finite(command.nineSliceBorders.bottom, 0.f), 0.f, sourceHeight);
                    if (sourceLeft + sourceRight > sourceWidth && sourceLeft + sourceRight > 0.f) {
                        const float factor = sourceWidth / (sourceLeft + sourceRight);
                        sourceLeft *= factor;
                        sourceRight *= factor;
                    }
                    if (sourceTop + sourceBottom > sourceHeight && sourceTop + sourceBottom > 0.f) {
                        const float factor = sourceHeight / (sourceTop + sourceBottom);
                        sourceTop *= factor;
                        sourceBottom *= factor;
                    }

                    const float destWidth = std::max(0.f, finite(command.rect.size.x, 0.f));
                    const float destHeight = std::max(0.f, finite(command.rect.size.y, 0.f));
                    float destLeft = sourceLeft;
                    float destRight = sourceRight;
                    float destTop = sourceTop;
                    float destBottom = sourceBottom;
                    if (destLeft + destRight > destWidth && destLeft + destRight > 0.f) {
                        const float factor = destWidth / (destLeft + destRight);
                        destLeft *= factor;
                        destRight *= factor;
                    }
                    if (destTop + destBottom > destHeight && destTop + destBottom > 0.f) {
                        const float factor = destHeight / (destTop + destBottom);
                        destTop *= factor;
                        destBottom *= factor;
                    }

                    const float sourceXEdges[4] = {
                        sourceX, sourceX + sourceLeft,
                        sourceX + sourceWidth - sourceRight, sourceX + sourceWidth
                    };
                    const float sourceYEdges[4] = {
                        sourceY, sourceY + sourceTop,
                        sourceY + sourceHeight - sourceBottom, sourceY + sourceHeight
                    };
                    const float destXEdges[4] = {
                        0.f, destLeft, destWidth - destRight, destWidth
                    };
                    const float destYEdges[4] = {
                        0.f, destTop, destHeight - destBottom, destHeight
                    };

                    for (int row = 0; row < 3; ++row) {
                        for (int column = 0; column < 3; ++column) {
                            const float sx0 = sourceXEdges[column];
                            const float sx1 = sourceXEdges[column + 1];
                            const float sy0 = sourceYEdges[row];
                            const float sy1 = sourceYEdges[row + 1];
                            const float dx0 = destXEdges[column];
                            const float dx1 = destXEdges[column + 1];
                            const float dy0 = destYEdges[row];
                            const float dy1 = destYEdges[row + 1];
                            if (sx1 <= sx0 || sy1 <= sy0 || dx1 <= dx0 || dy1 <= dy0)
                                continue;

                            const float u0 = sx0 / textureWidth;
                            const float u1 = sx1 / textureWidth;
                            const float v0 = 1.f - sy0 / textureHeight;
                            const float v1 = 1.f - sy1 / textureHeight;
                            addQuadRegion(command, texture, 1, u0, v0, u1, v1,
                                          dx0, dy0, dx1 - dx0, dy1 - dy0);
                        }
                    }
                } else if (command.tileEnabled && textureWidth > 0 && textureHeight > 0) {
                    const float destWidth = std::max(0.f, finite(command.rect.size.x, 0.f));
                    const float destHeight = std::max(0.f, finite(command.rect.size.y, 0.f));

                    // For a full texture, let the sampler repeat UVs directly.
                    // This avoids generating many tiny quads and relies on the
                    // ResourceManager texture's GL_REPEAT wrap mode.
                    if (!command.hasSourceRect) {
                        if (destWidth > 0.f && destHeight > 0.f) {
                            addQuad(command, texture, 1,
                                    0.f, 1.f,
                                    destWidth / (float)textureWidth,
                                    1.f - destHeight / (float)textureHeight);
                        }
                    } else {
                    const float sourceX = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.x, 0.f) : 0.f,
                        0.f, (float)textureWidth);
                    const float sourceY = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.y, 0.f) : 0.f,
                        0.f, (float)textureHeight);
                    const float sourceWidth = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.x, 0.f) : (float)textureWidth,
                        0.f, (float)textureWidth - sourceX);
                    const float sourceHeight = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.y, 0.f) : (float)textureHeight,
                        0.f, (float)textureHeight - sourceY);
                    const float destWidth = std::max(0.f, finite(command.rect.size.x, 0.f));
                    const float destHeight = std::max(0.f, finite(command.rect.size.y, 0.f));

                    // Tile at the source region's pixel size. The final row/column
                    // samples only the matching fraction of the source region.
                    if (sourceWidth > 0.f && sourceHeight > 0.f &&
                        destWidth > 0.f && destHeight > 0.f) {
                        const double columns = std::ceil((double)destWidth / sourceWidth);
                        const double rows = std::ceil((double)destHeight / sourceHeight);
                        constexpr double maxTileCount = 16384.0;
                        if (columns > 0.0 && rows > 0.0 &&
                            columns * rows <= maxTileCount) {
                            for (double row = 0.0; row < rows; ++row) {
                                const float dy = (float)(row * sourceHeight);
                                const float tileHeight = std::min(sourceHeight, destHeight - dy);
                                const float vTop = 1.f - sourceY / textureHeight;
                                const float vBottom = 1.f -
                                    (sourceY + sourceHeight * (tileHeight / sourceHeight)) / textureHeight;
                                for (double column = 0.0; column < columns; ++column) {
                                    const float dx = (float)(column * sourceWidth);
                                    const float tileWidth = std::min(sourceWidth, destWidth - dx);
                                    const float uLeft = sourceX / textureWidth;
                                    const float uRight =
                                        (sourceX + sourceWidth * (tileWidth / sourceWidth)) / textureWidth;
                                    addQuadRegion(command, texture, 1,
                                                  uLeft, vTop, uRight, vBottom,
                                                  dx, dy, tileWidth, tileHeight);
                                }
                            }
                        }
                    }
                    }
                } else if (command.imageFitMode != UIImageFitMode::Stretch &&
                           textureWidth > 0 && textureHeight > 0) {
                    const float sourceX = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.x, 0.f) : 0.f,
                        0.f, (float)textureWidth);
                    const float sourceY = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.position.y, 0.f) : 0.f,
                        0.f, (float)textureHeight);
                    const float sourceWidth = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.x, 0.f) : (float)textureWidth,
                        0.f, (float)textureWidth - sourceX);
                    const float sourceHeight = std::clamp(
                        command.hasSourceRect ? finite(command.sourceRect.size.y, 0.f) : (float)textureHeight,
                        0.f, (float)textureHeight - sourceY);
                    const float destWidth = std::max(0.f, finite(command.rect.size.x, 0.f));
                    const float destHeight = std::max(0.f, finite(command.rect.size.y, 0.f));

                    if (sourceWidth > 0.f && sourceHeight > 0.f &&
                        destWidth > 0.f && destHeight > 0.f) {
                        float u0 = sourceX / textureWidth;
                        float u1 = (sourceX + sourceWidth) / textureWidth;
                        float v0 = 1.f - sourceY / textureHeight;
                        float v1 = 1.f - (sourceY + sourceHeight) / textureHeight;
                        float regionX = 0.f, regionY = 0.f;
                        float regionWidth = destWidth, regionHeight = destHeight;
                        const float sourceAspect = sourceWidth / sourceHeight;
                        const float destAspect = destWidth / destHeight;

                        if (command.imageFitMode == UIImageFitMode::Contain) {
                            if (sourceAspect > destAspect) {
                                regionHeight = destWidth / sourceAspect;
                                regionY = (destHeight - regionHeight) * 0.5f;
                            } else {
                                regionWidth = destHeight * sourceAspect;
                                regionX = (destWidth - regionWidth) * 0.5f;
                            }
                        } else if (command.imageFitMode == UIImageFitMode::Cover) {
                            if (sourceAspect > destAspect) {
                                const float visibleWidth = sourceHeight * destAspect;
                                const float crop = (sourceWidth - visibleWidth) * 0.5f;
                                u0 = (sourceX + crop) / textureWidth;
                                u1 = (sourceX + sourceWidth - crop) / textureWidth;
                            } else {
                                const float visibleHeight = sourceWidth / destAspect;
                                const float crop = (sourceHeight - visibleHeight) * 0.5f;
                                v0 = 1.f - (sourceY + crop) / textureHeight;
                                v1 = 1.f - (sourceY + sourceHeight - crop) / textureHeight;
                            }
                        }

                        addQuadRegion(command, texture, 1, u0, v0, u1, v1,
                                      regionX, regionY, regionWidth, regionHeight);
                    }
                } else {
                    float u0 = 0.f, v0 = 1.f, u1 = 1.f, v1 = 0.f;
                    if (command.hasSourceRect && textureWidth > 0 && textureHeight > 0) {
                        const float sx = finite(command.sourceRect.position.x, 0.f);
                        const float sy = finite(command.sourceRect.position.y, 0.f);
                        const float sw = std::max(0.f, finite(command.sourceRect.size.x, 0.f));
                        const float sh = std::max(0.f, finite(command.sourceRect.size.y, 0.f));
                        u0 = std::clamp(sx / textureWidth, 0.f, 1.f);
                        u1 = std::clamp((sx + sw) / textureWidth, 0.f, 1.f);
                        v0 = 1.f - std::clamp(sy / textureHeight, 0.f, 1.f);
                        v1 = 1.f - std::clamp((sy + sh) / textureHeight, 0.f, 1.f);
                    }
                    addQuad(command, texture, 1, u0, v0, u1, v1);
                }
            } else if (command.type == UIPaintCommandType::Text) {
                for (const PendingTextQuad& pending : pendingText[commandIndex]) {
                    if (pending.atlasPage >= glyphTextures_.size()) continue;
                    addQuad(pending.command, glyphTextures_[pending.atlasPage], 2,
                            pending.u0, pending.v0, pending.u1, pending.v1);
                }
            }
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
                if (batch.hasClipRect) {
                    const float left = finite(batch.clipRect.position.x, 0.f);
                    const float top = finite(batch.clipRect.position.y, 0.f);
                    const float width = std::max(0.f, finite(batch.clipRect.size.x, 0.f));
                    const float height = std::max(0.f, finite(batch.clipRect.size.y, 0.f));
                    const float clippedLeft = std::clamp(left, 0.f, (float)viewportWidth);
                    const float clippedTop = std::clamp(top, 0.f, (float)viewportHeight);
                    const float clippedRight = std::clamp(left + width, 0.f, (float)viewportWidth);
                    const float clippedBottom = std::clamp(top + height, 0.f, (float)viewportHeight);
                    const int x0 = static_cast<int>(std::floor(clippedLeft));
                    const int y0 = static_cast<int>(std::floor(clippedTop));
                    const int x1 = static_cast<int>(std::ceil(clippedRight));
                    const int y1 = static_cast<int>(std::ceil(clippedBottom));
                    int scissorX = x0;
                    int scissorY = viewportHeight - y1;
                    int scissorW = std::max(0, x1 - x0);
                    int scissorH = std::max(0, y1 - y0);

                    if (previousScissor) {
                        const int externalLeft = previousScissorBox[0];
                        const int externalBottom = previousScissorBox[1];
                        const int externalRight = externalLeft + previousScissorBox[2];
                        const int externalTop = externalBottom + previousScissorBox[3];
                        const int clippedLeft = std::max(scissorX, externalLeft);
                        const int clippedBottom = std::max(scissorY, externalBottom);
                        const int clippedRight = std::min(scissorX + scissorW, externalRight);
                        const int clippedTop = std::min(scissorY + scissorH, externalTop);
                        scissorX = clippedLeft;
                        scissorY = clippedBottom;
                        scissorW = std::max(0, clippedRight - clippedLeft);
                        scissorH = std::max(0, clippedTop - clippedBottom);
                    }

                    if (scissorW <= 0 || scissorH <= 0)
                        continue;
                    glEnable(GL_SCISSOR_TEST);
                    glScissor(scissorX, scissorY, scissorW, scissorH);
                } else if (previousScissor) {
                    glEnable(GL_SCISSOR_TEST);
                    glScissor(previousScissorBox[0], previousScissorBox[1],
                              previousScissorBox[2], previousScissorBox[3]);
                } else {
                    glDisable(GL_SCISSOR_TEST);
                }

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, batch.texture);
                glUniform1i(texturedLocation_, batch.textureMode);
                glDrawArrays(GL_TRIANGLES, batch.first, batch.count);
            }
        }

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, (GLuint)previousTexture0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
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
    void syncGlyphAtlas(UIFontManager& fonts) {
        while (glyphTextures_.size() < fonts.atlasPageCount()) {
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glyphTextures_.push_back(texture);
            glyphAtlasRevisions_.push_back(0);
        }
        GLint previousTexture = 0;
        GLint previousUnpack = 4;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpack);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (std::size_t i = 0; i < fonts.atlasPageCount(); ++i) {
            const UIFontAtlasPage* page = fonts.atlasPage(i);
            if (!page || page->pixels.empty() || glyphAtlasRevisions_[i] == page->revision)
                continue;
            glBindTexture(GL_TEXTURE_2D, glyphTextures_[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (glyphAtlasRevisions_[i] == 0) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, page->width, page->height,
                             0, GL_RED, GL_UNSIGNED_BYTE, page->pixels.data());
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, page->width, page->height,
                                GL_RED, GL_UNSIGNED_BYTE, page->pixels.data());
            }
            glyphAtlasRevisions_[i] = page->revision;
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpack);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    }

    template <typename AddQuad>
    void drawText(const UIPaintCommand& command, UIFontManager& fonts, AddQuad& addQuad) {
        const std::string fontPath = command.resourceId.empty()
            ? fonts.firstFontPath() : command.resourceId;
        if (fontPath.empty() || command.text.empty())
            return;
        if (!fonts.hasFont(fontPath) && !fonts.loadFont(fontPath))
            return;

        const float requestedSize = std::isfinite(command.fontSize)
            ? std::clamp(command.fontSize, 1.f, 256.f) : 16.f;
        const unsigned int pixelSize = static_cast<unsigned int>(std::max(1.f, std::round(requestedSize)));
        UIFontLineMetrics metrics;
        if (!fonts.lineMetrics(fontPath, pixelSize, metrics)) return;

        std::vector<std::vector<unsigned int>> lines(1);
        std::vector<float> lineWidths(1, 0.f);
        const float maxWidth = std::max(0.f, command.rect.size.x);
        for (std::size_t i = 0; i < command.text.size();) {
            const unsigned char lead = static_cast<unsigned char>(command.text[i]);
            unsigned int cp = 0xfffd;
            std::size_t count = 1;
            if (lead < 0x80) cp = lead;
            else if ((lead & 0xe0) == 0xc0 && i + 1 < command.text.size()) {
                cp = ((lead & 0x1f) << 6) |
                     (static_cast<unsigned char>(command.text[i + 1]) & 0x3f);
                count = 2;
            } else if ((lead & 0xf0) == 0xe0 && i + 2 < command.text.size()) {
                cp = ((lead & 0x0f) << 12) |
                     ((static_cast<unsigned char>(command.text[i + 1]) & 0x3f) << 6) |
                     (static_cast<unsigned char>(command.text[i + 2]) & 0x3f);
                count = 3;
            } else if ((lead & 0xf8) == 0xf0 && i + 3 < command.text.size()) {
                cp = ((lead & 0x07) << 18) |
                     ((static_cast<unsigned char>(command.text[i + 1]) & 0x3f) << 12) |
                     ((static_cast<unsigned char>(command.text[i + 2]) & 0x3f) << 6) |
                     (static_cast<unsigned char>(command.text[i + 3]) & 0x3f);
                count = 4;
            }
            i += count;
            if (cp == '\r') continue;
            if (cp == '\n') {
                lines.emplace_back();
                lineWidths.push_back(0.f);
                continue;
            }
            const UIFontGlyph* glyph = fonts.requestGlyph(fontPath, pixelSize, cp);
            if (!glyph) glyph = fonts.requestGlyph(fontPath, pixelSize, 0xfffd);
            if (!glyph) continue;
            const float pairKerning = lines.back().empty() ? 0.f :
                fonts.kerningAdvance(fontPath, pixelSize, lines.back().back(), cp);
            if (command.wordWrap && maxWidth > 0.f && !lines.back().empty() &&
                lineWidths.back() + pairKerning + glyph->advanceX > maxWidth) {
                // Prefer breaking at the last whitespace so ordinary words stay
                // together. Fall back to character wrapping for an oversized word.
                auto& currentLine = lines.back();
                auto reverseSpace = std::find_if(currentLine.rbegin(), currentLine.rend(),
                    [](unsigned int value) { return value == 0x20 || value == 0x09; });
                if (reverseSpace != currentLine.rend()) {
                    const std::size_t split = static_cast<std::size_t>(
                        std::distance(currentLine.begin(), reverseSpace.base()) - 1);
                    std::vector<unsigned int> tail(currentLine.begin() + split + 1, currentLine.end());
                    currentLine.erase(currentLine.begin() + split, currentLine.end());
                    float currentWidth = 0.f;
                    unsigned int previous = 0;
                    for (unsigned int value : currentLine) {
                        if (previous != 0)
                            currentWidth += fonts.kerningAdvance(fontPath, pixelSize, previous, value);
                        const UIFontGlyph* item = fonts.requestGlyph(fontPath, pixelSize, value);
                        if (item) currentWidth += item->advanceX;
                        previous = value;
                    }
                    float tailWidth = 0.f;
                    previous = 0;
                    for (unsigned int value : tail) {
                        if (previous != 0)
                            tailWidth += fonts.kerningAdvance(fontPath, pixelSize, previous, value);
                        const UIFontGlyph* item = fonts.requestGlyph(fontPath, pixelSize, value);
                        if (item) tailWidth += item->advanceX;
                        previous = value;
                    }
                    lineWidths.back() = currentWidth;
                    lines.push_back(std::move(tail));
                    lineWidths.push_back(tailWidth);
                } else {
                    lines.emplace_back();
                    lineWidths.push_back(0.f);
                }
                const float tailKerning = lines.back().empty() ? 0.f :
                    fonts.kerningAdvance(fontPath, pixelSize, lines.back().back(), cp);
                if (!lines.back().empty() &&
                    lineWidths.back() + tailKerning + glyph->advanceX > maxWidth) {
                    lines.emplace_back();
                    lineWidths.push_back(0.f);
                }
            }
            const float finalKerning = lines.back().empty() ? 0.f :
                fonts.kerningAdvance(fontPath, pixelSize, lines.back().back(), cp);
            lines.back().push_back(cp);
            lineWidths.back() += finalKerning + glyph->advanceX;
        }

        const float lineHeight = std::max(1.f, metrics.lineHeight);
        const float totalHeight = lineHeight * static_cast<float>(lines.size());
        float firstLineTop = command.rect.position.y;
        if (command.textVerticalAlignment == UITextVerticalAlignment::Center)
            firstLineTop += std::max(0.f, (command.rect.size.y - totalHeight) * 0.5f);
        else if (command.textVerticalAlignment == UITextVerticalAlignment::Bottom)
            firstLineTop += std::max(0.f, command.rect.size.y - totalHeight);

        for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            float penX = command.rect.position.x;
            if (command.textAlignment == UITextAlignment::Center)
                penX += std::max(0.f, (command.rect.size.x - lineWidths[lineIndex]) * 0.5f);
            else if (command.textAlignment == UITextAlignment::Right)
                penX += std::max(0.f, command.rect.size.x - lineWidths[lineIndex]);
            const float baseline = firstLineTop + static_cast<float>(lineIndex) * lineHeight + metrics.ascender;

            unsigned int previousCodepoint = 0;
            for (unsigned int cp : lines[lineIndex]) {
                if (previousCodepoint != 0)
                    penX += fonts.kerningAdvance(fontPath, pixelSize, previousCodepoint, cp);
                const UIFontGlyph* glyph = fonts.requestGlyph(fontPath, pixelSize, cp);
                if (!glyph) glyph = fonts.requestGlyph(fontPath, pixelSize, 0xfffd);
                if (!glyph) continue;
                if (glyph->width > 0 && glyph->height > 0 &&
                    glyph->atlasPage >= 0 &&
                    static_cast<std::size_t>(glyph->atlasPage) < fonts.atlasPageCount()) {
                    UIPaintCommand quad = command;
                    const float glyphX = penX + static_cast<float>(glyph->bearingX);
                    const float glyphY = baseline - static_cast<float>(glyph->bearingY);
                    const float pivotX = command.rect.position.x +
                        command.rect.size.x * std::clamp(command.pivot.x, 0.f, 1.f);
                    const float pivotY = command.rect.position.y +
                        command.rect.size.y * std::clamp(command.pivot.y, 0.f, 1.f);
                    const float scaleX = std::isfinite(command.scale.x) ? command.scale.x : 1.f;
                    const float scaleY = std::isfinite(command.scale.y) ? command.scale.y : 1.f;
                    const float angle = (std::isfinite(command.rotation) ? command.rotation : 0.f) *
                        0.01745329251994329577f;
                    const float cosine = std::cos(angle);
                    const float sine = std::sin(angle);
                    const float localX = (glyphX - pivotX) * scaleX;
                    const float localY = (glyphY - pivotY) * scaleY;
                    quad.rect.position = {
                        pivotX + localX * cosine - localY * sine,
                        pivotY + localX * sine + localY * cosine
                    };
                    quad.rect.size = {static_cast<float>(glyph->width),
                                      static_cast<float>(glyph->height)};
                    quad.pivot = {0.f, 0.f};
                    const std::size_t page = static_cast<std::size_t>(glyph->atlasPage);
                    addQuad(quad, page, 2,
                            glyph->u0, glyph->v0, glyph->u1, glyph->v1);
                }
                penX += glyph->advanceX;
                previousCodepoint = cp;
            }
        }
    }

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
    std::vector<GLuint> glyphTextures_;
    std::vector<std::uint64_t> glyphAtlasRevisions_;
};

} // namespace ui
