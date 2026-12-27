#pragma once

#include "UIContainer.hpp"

#include <string>
#include <utility>

namespace ui {

enum class UITextAlignment : std::uint8_t {
    Left,
    Center,
    Right
};

enum class UITextVerticalAlignment : std::uint8_t {
    Top,
    Center,
    Bottom
};

enum class UIImageFitMode : std::uint8_t {
    Stretch,
    Contain,
    Cover
};

class UIPanel : public UIContainer {
public:
    explicit UIPanel(UIID id, std::string name = {})
        : UIContainer(id, "panel", std::move(name)) {}
};

class UIText : public UIWidget {
public:
    explicit UIText(UIID id, std::string name = {})
        : UIWidget(id, "text", std::move(name)) {}

    const std::string& text() const { return text_; }
    void setText(std::string text) { text_ = std::move(text); }

    const std::string& fontId() const { return fontId_; }
    void setFontId(std::string id) { fontId_ = std::move(id); }

    float fontSize() const { return fontSize_; }
    void setFontSize(float size) { fontSize_ = size > 0.f ? size : 1.f; }

    UITextAlignment alignment() const { return alignment_; }
    void setAlignment(UITextAlignment value) { alignment_ = value; }

    UITextVerticalAlignment verticalAlignment() const { return verticalAlignment_; }
    void setVerticalAlignment(UITextVerticalAlignment value) { verticalAlignment_ = value; }

    bool wordWrap() const { return wordWrap_; }
    void setWordWrap(bool value) { wordWrap_ = value; }

private:
    std::string text_;
    std::string fontId_;
    float fontSize_ = 16.f;
    UITextAlignment alignment_ = UITextAlignment::Left;
    UITextVerticalAlignment verticalAlignment_ = UITextVerticalAlignment::Center;
    bool wordWrap_ = false;
};

class UIImage : public UIWidget {
public:
    explicit UIImage(UIID id, std::string name = {})
        : UIWidget(id, "image", std::move(name)) {}

    const std::string& textureId() const { return textureId_; }
    void setTextureId(std::string id) { textureId_ = std::move(id); }

    const UIRect& sourceRect() const { return sourceRect_; }
    void setSourceRect(const UIRect& rect) { sourceRect_ = rect; }

    bool hasSourceRect() const { return hasSourceRect_; }
    void clearSourceRect() { hasSourceRect_ = false; }
    void setSourceRectEnabled(bool enabled) { hasSourceRect_ = enabled; }

    bool nineSliceEnabled() const { return nineSliceEnabled_; }
    void setNineSliceEnabled(bool enabled) { nineSliceEnabled_ = enabled; }

    UIMargins nineSliceBorders() const { return nineSliceBorders_; }
    void setNineSliceBorders(const UIMargins& borders) { nineSliceBorders_ = borders; }

    bool tileEnabled() const { return tileEnabled_; }
    void setTileEnabled(bool enabled) { tileEnabled_ = enabled; }

    UIImageFitMode fitMode() const { return fitMode_; }
    void setFitMode(UIImageFitMode mode) { fitMode_ = mode; }

private:
    std::string textureId_;
    UIRect sourceRect_{};
    bool hasSourceRect_ = false;
    bool nineSliceEnabled_ = false;
    UIMargins nineSliceBorders_{};
    bool tileEnabled_ = false;
    UIImageFitMode fitMode_ = UIImageFitMode::Stretch;
};

class UIButton : public UIContainer {
public:
    explicit UIButton(UIID id, std::string name = {})
        : UIContainer(id, "button", std::move(name)) {
        setFocusable(true);
    }

    const std::string& label() const { return label_; }
    void setLabel(std::string label) { label_ = std::move(label); }

    bool interactable() const { return interactable_; }
    void setInteractable(bool value) { interactable_ = value; }

private:
    std::string label_;
    bool interactable_ = true;
};

} // namespace ui
