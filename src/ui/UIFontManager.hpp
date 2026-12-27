#pragma once

#include "../Vfs.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {

// CPU-side glyph data. UV coordinates address a grayscale atlas page whose
// origin is the top-left corner.
struct UIFontGlyph {
    unsigned int codepoint = 0;
    int width = 0;
    int height = 0;
    int bearingX = 0;
    int bearingY = 0;
    float advanceX = 0.f;
    int atlasPage = -1;
    float u0 = 0.f;
    float v0 = 0.f;
    float u1 = 0.f;
    float v1 = 0.f;
    // Populated by rasterizeGlyph(). Cached atlas glyphs keep pixels in the
    // atlas page and leave this vector empty to avoid duplicate storage.
    std::vector<unsigned char> pixels;
};

struct UIFontAtlasPage {
    int width = 0;
    int height = 0;
    std::uint64_t revision = 0;
    std::vector<unsigned char> pixels;
};

struct UIFontLineMetrics {
    float ascender = 0.f;
    float descender = 0.f;
    float lineHeight = 0.f;
};

class UIFontManager {
public:
    static constexpr int DefaultAtlasWidth = 1024;
    static constexpr int DefaultAtlasHeight = 1024;
    static constexpr int DefaultAtlasPadding = 1;

    UIFontManager() = default;
    UIFontManager(const UIFontManager&) = delete;
    UIFontManager& operator=(const UIFontManager&) = delete;

    ~UIFontManager() { shutdown(); }

    bool initialize() {
        if (library_) return true;
        const FT_Error error = FT_Init_FreeType(&library_);
        if (error) {
            library_ = nullptr;
            std::fprintf(stderr, "[ui-font] FreeType initialization failed (%d)\n", error);
            return false;
        }
        std::fprintf(stdout, "[ui-font] FreeType initialized\n");
        return true;
    }

    void shutdown() {
        glyphCache_.clear();
        atlasPages_.clear();
        atlasCursors_.clear();
        fontReferences_.clear();
        fonts_.clear();
        if (library_) {
            FT_Done_FreeType(library_);
            library_ = nullptr;
        }
    }

    bool ready() const { return library_ != nullptr; }

    bool loadFont(const std::string& path) {
        if (!library_ && !initialize()) return false;
        if (path.empty()) return false;
        const std::string key = vfs::norm(path);
        if (key.empty()) return false;
        if (fonts_.find(key) != fonts_.end()) return true;

        auto font = std::make_unique<Font>();
        if (!vfs::read(key, font->data) || font->data.empty() ||
            font->data.size() > static_cast<std::size_t>(0x7fffffff)) {
            std::fprintf(stderr, "[ui-font] cannot read font: %s\n", key.c_str());
            return false;
        }

        const FT_Error error = FT_New_Memory_Face(
            library_,
            reinterpret_cast<const FT_Byte*>(font->data.data()),
            static_cast<FT_Long>(font->data.size()),
            0,
            &font->face);
        if (error) {
            std::fprintf(stderr, "[ui-font] cannot open font %s (%d)\n", key.c_str(), error);
            return false;
        }

        font->path = key;
        fonts_.emplace(key, std::move(font));
        std::fprintf(stdout, "[ui-font] loaded: %s\n", key.c_str());
        return true;
    }

    bool rasterizeGlyph(const std::string& fontPath,
                        unsigned int pixelSize,
                        unsigned int codepoint,
                        UIFontGlyph& output) {
        const std::string key = vfs::norm(fontPath);
        auto found = fonts_.find(key);
        if (found == fonts_.end() || !found->second->face || pixelSize == 0)
            return false;

        FT_Face face = found->second->face;
        if (FT_Set_Pixel_Sizes(face, 0, pixelSize) != 0)
            return false;
        if (codepoint != 0 && FT_Get_Char_Index(face, static_cast<FT_ULong>(codepoint)) == 0)
            return false;
        if (FT_Load_Char(face, static_cast<FT_ULong>(codepoint), FT_LOAD_DEFAULT) != 0)
            return false;
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0)
            return false;

        const FT_Bitmap& bitmap = face->glyph->bitmap;
        UIFontGlyph glyph;
        glyph.codepoint = codepoint;
        glyph.width = static_cast<int>(bitmap.width);
        glyph.height = static_cast<int>(bitmap.rows);
        glyph.bearingX = face->glyph->bitmap_left;
        glyph.bearingY = face->glyph->bitmap_top;
        glyph.advanceX = static_cast<float>(face->glyph->advance.x) / 64.f;

        if (glyph.width > 0 && glyph.height > 0) {
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY &&
                bitmap.pixel_mode != FT_PIXEL_MODE_MONO) {
                std::fprintf(stderr, "[ui-font] unsupported glyph bitmap mode (%u) in %s\n",
                             static_cast<unsigned int>(bitmap.pixel_mode), fontPath.c_str());
                return false;
            }
            if (!bitmap.buffer || bitmap.pitch == 0) return false;

            glyph.pixels.resize(static_cast<std::size_t>(glyph.width) *
                                static_cast<std::size_t>(glyph.height));
            for (int y = 0; y < glyph.height; ++y) {
                const int sourceY = bitmap.pitch >= 0 ? y : glyph.height - 1 - y;
                const unsigned char* source = bitmap.buffer +
                    static_cast<std::ptrdiff_t>(sourceY) * std::abs(bitmap.pitch);
                for (int x = 0; x < glyph.width; ++x) {
                    unsigned char alpha = 0;
                    if (bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
                        alpha = source[x];
                        if (bitmap.num_grays > 1 && bitmap.num_grays != 256) {
                            alpha = static_cast<unsigned char>(
                                (static_cast<unsigned int>(alpha) * 255u) /
                                (bitmap.num_grays - 1u));
                        }
                    } else {
                        alpha = (source[x >> 3] & (0x80u >> (x & 7))) ? 255 : 0;
                    }
                    glyph.pixels[static_cast<std::size_t>(y) *
                                 static_cast<std::size_t>(glyph.width) +
                                 static_cast<std::size_t>(x)] = alpha;
                }
            }
        }

        output = std::move(glyph);
        return true;
    }

    // Rasterizes a glyph once and stores it in a dynamically growing collection
    // of fixed-size CPU atlas pages. The returned pointer remains valid until
    // shutdown(); atlas page indices are stable for the same lifetime.
    const UIFontGlyph* requestGlyph(const std::string& fontPath,
                                   unsigned int pixelSize,
                                   unsigned int codepoint) {
        if (pixelSize == 0) return nullptr;
        const std::string normalizedPath = vfs::norm(fontPath);
        const GlyphKey key{normalizedPath, pixelSize, codepoint};
        const auto cached = glyphCache_.find(key);
        if (cached != glyphCache_.end()) return &cached->second;

        UIFontGlyph glyph;
        if (!rasterizeGlyph(normalizedPath, pixelSize, codepoint, glyph))
            return nullptr;

        // Whitespace and other zero-area glyphs still need metrics, but do not
        // consume atlas space.
        if (glyph.width > 0 && glyph.height > 0) {
            if (!insertIntoAtlas(glyph)) {
                std::fprintf(stderr,
                    "[ui-font] glyph %u at %u px does not fit atlas (%dx%d)\n",
                    codepoint, pixelSize, atlasWidth_, atlasHeight_);
                return nullptr;
            }
        }

        auto inserted = glyphCache_.emplace(key, std::move(glyph));
        return inserted.second ? &inserted.first->second : nullptr;
    }

    const UIFontGlyph* findGlyph(const std::string& fontPath,
                                 unsigned int pixelSize,
                                 unsigned int codepoint) const {
        const GlyphKey key{vfs::norm(fontPath), pixelSize, codepoint};
        const auto found = glyphCache_.find(key);
        return found == glyphCache_.end() ? nullptr : &found->second;
    }

    const UIFontAtlasPage* atlasPage(std::size_t index) const {
        return index < atlasPages_.size() ? &atlasPages_[index] : nullptr;
    }

    bool lineMetrics(const std::string& fontPath, unsigned int pixelSize,
                     UIFontLineMetrics& output) {
        auto found = fonts_.find(vfs::norm(fontPath));
        if (found == fonts_.end() || !found->second->face || pixelSize == 0)
            return false;
        FT_Face face = found->second->face;
        if (FT_Set_Pixel_Sizes(face, 0, pixelSize) != 0) return false;
        const float scale = 1.f / 64.f;
        output.ascender = static_cast<float>(face->size->metrics.ascender) * scale;
        output.descender = static_cast<float>(face->size->metrics.descender) * scale;
        output.lineHeight = static_cast<float>(face->size->metrics.height) * scale;
        if (output.lineHeight <= 0.f)
            output.lineHeight = output.ascender - output.descender;
        return output.lineHeight > 0.f;
    }

    // Returns the horizontal kerning adjustment for a glyph pair in pixels.
    // A zero adjustment is returned for fonts without pair kerning support.
    float kerningAdvance(const std::string& fontPath, unsigned int pixelSize,
                         unsigned int leftCodepoint, unsigned int rightCodepoint) {
        auto found = fonts_.find(vfs::norm(fontPath));
        if (found == fonts_.end() || !found->second->face || pixelSize == 0)
            return 0.f;

        FT_Face face = found->second->face;
        if (!FT_HAS_KERNING(face) || FT_Set_Pixel_Sizes(face, 0, pixelSize) != 0)
            return 0.f;

        const FT_UInt leftIndex = FT_Get_Char_Index(face, static_cast<FT_ULong>(leftCodepoint));
        const FT_UInt rightIndex = FT_Get_Char_Index(face, static_cast<FT_ULong>(rightCodepoint));
        if (leftIndex == 0 || rightIndex == 0) return 0.f;

        FT_Vector adjustment{};
        if (FT_Get_Kerning(face, leftIndex, rightIndex, FT_KERNING_DEFAULT, &adjustment) != 0)
            return 0.f;
        return static_cast<float>(adjustment.x) / 64.f;
    }

    bool hasFont(const std::string& path) const {
        return fonts_.find(vfs::norm(path)) != fonts_.end();
    }

    // A retained font keeps its FreeType face alive while UI documents use it.
    // CPU glyph atlas entries are shared and intentionally survive face release.
    bool retainFont(const std::string& path) {
        const std::string key = vfs::norm(path);
        if (key.empty() || !loadFont(key)) return false;

        auto found = fontReferences_.find(key);
        if (found == fontReferences_.end()) {
            fontReferences_.emplace(key, 1);
            return true;
        }
        if (found->second == std::numeric_limits<std::size_t>::max())
            return false;
        ++found->second;
        return true;
    }

    bool releaseFont(const std::string& path) {
        const std::string key = vfs::norm(path);
        auto found = fontReferences_.find(key);
        if (found == fontReferences_.end() || found->second == 0) return false;

        --found->second;
        if (found->second == 0) {
            fontReferences_.erase(found);
            fonts_.erase(key);
        }
        return true;
    }

    std::size_t fontReferenceCount(const std::string& path) const {
        const auto found = fontReferences_.find(vfs::norm(path));
        return found == fontReferences_.end() ? 0 : found->second;
    }

    std::string firstFontPath() const {
        return fonts_.empty() ? std::string{} : fonts_.begin()->first;
    }

    std::size_t atlasPageCount() const { return atlasPages_.size(); }
    std::size_t cachedGlyphCount() const { return glyphCache_.size(); }
    std::size_t loadedFontCount() const { return fonts_.size(); }

    bool setAtlasSize(int width, int height) {
        if (!glyphCache_.empty() || !atlasPages_.empty()) return false;
        if (width < 16 || height < 16) return false;
        atlasWidth_ = width;
        atlasHeight_ = height;
        return true;
    }

    bool setAtlasPadding(int padding) {
        if (!glyphCache_.empty() || !atlasPages_.empty()) return false;
        if (padding < 0 || padding > 16) return false;
        atlasPadding_ = padding;
        return true;
    }

private:
    struct Font {
        std::string path;
        std::string data; // FT_New_Memory_Face requires the backing bytes to stay alive.
        FT_Face face = nullptr;

        ~Font() {
            if (face) FT_Done_Face(face);
        }
    };

    struct GlyphKey {
        std::string fontPath;
        unsigned int pixelSize = 0;
        unsigned int codepoint = 0;

        bool operator==(const GlyphKey& other) const {
            return fontPath == other.fontPath &&
                   pixelSize == other.pixelSize &&
                   codepoint == other.codepoint;
        }
    };

    struct GlyphKeyHash {
        std::size_t operator()(const GlyphKey& key) const {
            const std::size_t h1 = std::hash<std::string>{}(key.fontPath);
            const std::size_t h2 = std::hash<unsigned int>{}(key.pixelSize);
            const std::size_t h3 = std::hash<unsigned int>{}(key.codepoint);
            return h1 ^ (h2 + static_cast<std::size_t>(0x9e3779b9u) +
                         (h1 << 6) + (h1 >> 2)) ^
                   (h3 + static_cast<std::size_t>(0x9e3779b9u) +
                         (h2 << 6) + (h2 >> 2));
        }
    };

    struct AtlasCursor {
        int x = 0;
        int y = 0;
        int rowHeight = 0;
    };

    bool createAtlasPage() {
        UIFontAtlasPage page;
        page.width = atlasWidth_;
        page.height = atlasHeight_;
        page.pixels.assign(static_cast<std::size_t>(atlasWidth_) *
                           static_cast<std::size_t>(atlasHeight_), 0);
        atlasPages_.push_back(std::move(page));
        atlasCursors_.push_back(AtlasCursor{});
        return true;
    }

    bool tryPack(int width, int height, int& outX, int& outY, std::size_t& outPage) {
        if (atlasPages_.empty()) createAtlasPage();

        for (std::size_t pageIndex = 0; pageIndex < atlasPages_.size(); ++pageIndex) {
            AtlasCursor& cursor = atlasCursors_[pageIndex];
            int x = cursor.x;
            int y = cursor.y;
            int rowHeight = cursor.rowHeight;

            if (x + width > atlasWidth_) {
                x = 0;
                y += rowHeight + atlasPadding_;
                rowHeight = 0;
            }
            if (y + height > atlasHeight_) continue;

            outX = x;
            outY = y;
            outPage = pageIndex;
            cursor.x = x + width + atlasPadding_;
            cursor.y = y;
            cursor.rowHeight = std::max(rowHeight, height);
            return true;
        }

        createAtlasPage();
        AtlasCursor& cursor = atlasCursors_.back();
        if (width > atlasWidth_ || height > atlasHeight_) return false;
        outX = 0;
        outY = 0;
        outPage = atlasPages_.size() - 1;
        cursor.x = width + atlasPadding_;
        cursor.y = 0;
        cursor.rowHeight = height;
        return true;
    }

    bool insertIntoAtlas(UIFontGlyph& glyph) {
        if (glyph.width <= 0 || glyph.height <= 0) return true;
        if (glyph.width > atlasWidth_ || glyph.height > atlasHeight_) return false;
        if (glyph.pixels.size() != static_cast<std::size_t>(glyph.width) *
                                   static_cast<std::size_t>(glyph.height))
            return false;

        int x = 0;
        int y = 0;
        std::size_t pageIndex = 0;
        if (!tryPack(glyph.width, glyph.height, x, y, pageIndex)) return false;

        UIFontAtlasPage& target = atlasPages_[pageIndex];
        for (int row = 0; row < glyph.height; ++row) {
            const unsigned char* source = glyph.pixels.data() +
                static_cast<std::size_t>(row) * static_cast<std::size_t>(glyph.width);
            unsigned char* destination = target.pixels.data() +
                static_cast<std::size_t>(y + row) * static_cast<std::size_t>(target.width) +
                static_cast<std::size_t>(x);
            std::copy(source, source + glyph.width, destination);
        }

        ++target.revision;
        glyph.atlasPage = static_cast<int>(pageIndex);
        glyph.u0 = static_cast<float>(x) / static_cast<float>(target.width);
        glyph.v0 = static_cast<float>(y) / static_cast<float>(target.height);
        glyph.u1 = static_cast<float>(x + glyph.width) / static_cast<float>(target.width);
        glyph.v1 = static_cast<float>(y + glyph.height) / static_cast<float>(target.height);
        glyph.pixels.clear();
        glyph.pixels.shrink_to_fit();
        return true;
    }

    FT_Library library_ = nullptr;
    std::unordered_map<std::string, std::unique_ptr<Font>> fonts_;
    std::unordered_map<std::string, std::size_t> fontReferences_;
    std::unordered_map<GlyphKey, UIFontGlyph, GlyphKeyHash> glyphCache_;
    std::deque<UIFontAtlasPage> atlasPages_;
    std::vector<AtlasCursor> atlasCursors_;
    int atlasWidth_ = DefaultAtlasWidth;
    int atlasHeight_ = DefaultAtlasHeight;
    int atlasPadding_ = DefaultAtlasPadding;
};

} // namespace ui
