#pragma once

#include "UICommon.hpp"
#include "UIWidgets.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ui {

enum class UIPaintCommandType {
    FillRect,
    Image,
    Text
};

// Backend-neutral description of one paint operation.
// Resource identifiers are logical asset IDs/paths, never GPU handles.
struct UIPaintCommand {
    UIPaintCommandType type = UIPaintCommandType::FillRect;
    UIID sourceNode = InvalidUIID;
    UIRect rect{};
    bool hasClipRect = false;
    UIRect clipRect{};
    UIColor color{};
    float rotation = 0.f;
    UIVec2 scale{1.f, 1.f};
    UIVec2 pivot{0.5f, 0.5f};

    std::string resourceId;
    std::string text;

    UIRect sourceRect{};
    bool hasSourceRect = false;
    bool nineSliceEnabled = false;
    UIMargins nineSliceBorders{};
    bool tileEnabled = false;
    UIImageFitMode imageFitMode = UIImageFitMode::Stretch;

    float fontSize = 16.f;
    UITextAlignment textAlignment = UITextAlignment::Left;
    UITextVerticalAlignment textVerticalAlignment = UITextVerticalAlignment::Center;
    bool wordWrap = false;
};

class UIPaintCommandList {
public:
    void clear() { commands_.clear(); }
    void reserve(std::size_t count) { commands_.reserve(count); }
    void add(UIPaintCommand command) { commands_.push_back(std::move(command)); }

    const std::vector<UIPaintCommand>& commands() const { return commands_; }
    std::size_t size() const { return commands_.size(); }
    bool empty() const { return commands_.empty(); }

private:
    std::vector<UIPaintCommand> commands_;
};

} // namespace ui
