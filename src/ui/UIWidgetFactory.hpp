#pragma once

#include "UIWidgets.hpp"

#include <memory>
#include <string>

namespace ui {

// Centralized creation point for built-in widget types.
class UIWidgetFactory {
public:
    static std::unique_ptr<UIWidget> create(UIID id,
                                           const std::string& type,
                                           const std::string& name = {}) {
        if (id == InvalidUIID) return {};

        if (type == "panel") return std::make_unique<UIPanel>(id, name);
        if (type == "text") return std::make_unique<UIText>(id, name);
        if (type == "image") return std::make_unique<UIImage>(id, name);
        if (type == "button") return std::make_unique<UIButton>(id, name);
        return {};
    }
};

} // namespace ui
