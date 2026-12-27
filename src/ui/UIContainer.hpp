#pragma once

#include "UIWidget.hpp"

#include <memory>
#include <utility>

namespace ui {

// Widget that is intended to arrange and contain child widgets.
class UIContainer : public UIWidget {
public:
    UIContainer(UIID id, std::string type, std::string name = {})
        : UIWidget(id, std::move(type), std::move(name)) {}

    bool addWidget(std::unique_ptr<UIWidget> widget) {
        return addChild(std::move(widget));
    }

    bool insertWidget(std::size_t index, std::unique_ptr<UIWidget> widget) {
        return insertChild(index, std::move(widget));
    }

    bool clipChildren() const { return clipChildren_; }
    void setClipChildren(bool value) { clipChildren_ = value; }

private:
    bool clipChildren_ = false;
};

} // namespace ui
