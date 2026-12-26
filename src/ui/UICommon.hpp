#pragma once

#include <cstdint>
#include <string>

namespace ui {

using UIID = std::uint64_t;
constexpr UIID InvalidUIID = 0;

struct UIVec2 {
    float x = 0.f;
    float y = 0.f;
};

struct UIRect {
    UIVec2 position{};
    UIVec2 size{};
};

struct UIColor {
    float r = 1.f;
    float g = 1.f;
    float b = 1.f;
    float a = 1.f;
};

struct UIMargins {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;
};

struct UITransform {
    UIVec2 position{};
    UIVec2 size{100.f, 40.f};
    UIVec2 scale{1.f, 1.f};
    UIVec2 pivot{0.5f, 0.5f};
    UIVec2 anchorMin{};
    UIVec2 anchorMax{};
    UIMargins margins{};
    float rotation = 0.f;
};

enum class UILayoutMode : std::uint8_t {
    Absolute,
    Anchors,
    Horizontal,
    Vertical,
    Grid,
    Auto
};

enum class UIDisplaySpace : std::uint8_t {
    ScreenOverlay,
    ScreenCamera,
    World
};

struct UILayoutData {
    UILayoutMode mode = UILayoutMode::Absolute;
    UIVec2 spacing{};
    UIMargins padding{};
    std::uint32_t columns = 1;
};

struct UIAppearance {
    UIColor tint{};
    float opacity = 1.f;
    bool visible = true;
};

} // namespace ui
