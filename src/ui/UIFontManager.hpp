#pragma once

#include "../Vfs.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {

// CPU-side glyph raster data. The renderer will upload this bitmap to the
// shared glyph atlas in the next integration stage.
struct UIFontGlyph {
    unsigned int codepoint = 0;
    int width = 0;
    int height = 0;
    int bearingX = 0;
    int bearingY = 0;
    float advanceX = 0.f;
    std::vector<unsigned char> pixels;
};

class UIFontManager {
public:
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
        if (fonts_.find(path) != fonts_.end()) return true;

        auto font = std::make_unique<Font>();
        if (!vfs::read(path, font->data) || font->data.empty() ||
            font->data.size() > static_cast<std::size_t>(0x7fffffff)) {
            std::fprintf(stderr, "[ui-font] cannot read font: %s\n", path.c_str());
            return false;
        }

        const FT_Error error = FT_New_Memory_Face(
            library_,
            reinterpret_cast<const FT_Byte*>(font->data.data()),
            static_cast<FT_Long>(font->data.size()),
            0,
            &font->face);
        if (error) {
            std::fprintf(stderr, "[ui-font] cannot open font %s (%d)\n", path.c_str(), error);
            return false;
        }

        font->path = path;
        fonts_.emplace(path, std::move(font));
        std::fprintf(stdout, "[ui-font] loaded: %s\n", path.c_str());
        return true;
    }

    bool rasterizeGlyph(const std::string& fontPath,
                        unsigned int pixelSize,
                        unsigned int codepoint,
                        UIFontGlyph& output) {
        auto found = fonts_.find(fontPath);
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

            glyph.pixels.resize(static_cast<std::size_t>(glyph.width) * glyph.height);
            for (int y = 0; y < glyph.height; ++y) {
                const int sourceY = bitmap.pitch >= 0 ? y : glyph.height - 1 - y;
                const unsigned char* source = bitmap.buffer +
                    static_cast<std::ptrdiff_t>(sourceY) * std::abs(bitmap.pitch);
                for (int x = 0; x < glyph.width; ++x) {
                    unsigned char alpha = 0;
                    if (bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
                        alpha = source[x];
                        if (bitmap.num_grays > 1 && bitmap.num_grays != 256)
                            alpha = static_cast<unsigned char>(
                                (static_cast<unsigned int>(alpha) * 255u) /
                                (bitmap.num_grays - 1u));
                    } else {
                        alpha = (source[x >> 3] & (0x80u >> (x & 7))) ? 255 : 0;
                    }
                    glyph.pixels[static_cast<std::size_t>(y) * glyph.width + x] = alpha;
                }
            }
        }

        output = std::move(glyph);
        return true;
    }

    std::size_t loadedFontCount() const { return fonts_.size(); }

private:
    struct Font {
        std::string path;
        std::string data; // FT_New_Memory_Face requires the backing bytes to stay alive.
        FT_Face face = nullptr;

        ~Font() {
            if (face) FT_Done_Face(face);
        }
    };

    FT_Library library_ = nullptr;
    std::unordered_map<std::string, std::unique_ptr<Font>> fonts_;
};

} // namespace ui
