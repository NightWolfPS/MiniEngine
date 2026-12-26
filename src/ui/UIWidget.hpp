#pragma once

#include "UINode.hpp"

#include <string>
#include <utility>

namespace ui {

// Base class for visual UI elements. Rendering and input handling are supplied
// by separate runtime systems; widgets only expose document-level properties.
class UIWidget : public UINode {
public:
    UIWidget(UIID id, std::string type, std::string name = {})
        : UINode(id, std::move(type), std::move(name)) {}

    bool enabled() const { return enabled_; }
    void setEnabled(bool enabled) { enabled_ = enabled; }

    bool focusable() const { return focusable_; }
    void setFocusable(bool focusable) { focusable_ = focusable; }

private:
    bool enabled_ = true;
    bool focusable_ = false;
};

} // namespace ui
