#pragma once

#include "UICommon.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ui {

// Hierarchy node shared by every document element.
// Rendering, input and editor-specific state deliberately live in separate systems.
class UINode {
public:
    UINode(UIID id, std::string type, std::string name = {})
        : id_(id), type_(std::move(type)), name_(std::move(name)) {}

    virtual ~UINode() = default;

    UINode(const UINode&) = delete;
    UINode& operator=(const UINode&) = delete;
    UINode(UINode&&) = delete;
    UINode& operator=(UINode&&) = delete;

    UIID id() const { return id_; }
    const std::string& type() const { return type_; }
    const std::string& name() const { return name_; }
    void setName(std::string name) { name_ = std::move(name); }

    UINode* parent() { return parent_; }
    const UINode* parent() const { return parent_; }

    std::size_t childCount() const { return children_.size(); }
    UINode* childAt(std::size_t index) {
        return index < children_.size() ? children_[index].get() : nullptr;
    }
    const UINode* childAt(size_t index) const {
        return index < children_.size() ? children_[index].get() : nullptr;
    }

    const std::vector<std::unique_ptr<UINode>>& children() const { return children_; }

    bool addChild(std::unique_ptr<UINode> child) {
        return insertChild(children_.size(), std::move(child));
    }

    bool insertChild(std::size_t index, std::unique_ptr<UINode> child) {
        if (!child || child.get() == this || child->parent_) return false;
        if (child->containsNode(this)) return false;

        index = std::min(index, children_.size());
        child->parent_ = this;
        children_.insert(children_.begin() + static_cast<std::ptrdiff_t>(index),
                         std::move(child));
        return true;
    }

    std::unique_ptr<UINode> removeChild(UIID childId) {
        for (auto it = children_.begin(); it != children_.end(); ++it) {
            if ((*it)->id() != childId) continue;
            std::unique_ptr<UINode> result = std::move(*it);
            children_.erase(it);
            result->parent_ = nullptr;
            return result;
        }
        return {};
    }

    std::unique_ptr<UINode> removeChildAt(std::size_t index) {
        if (index >= children_.size()) return {};
        std::unique_ptr<UINode> result = std::move(children_[index]);
        children_.erase(children_.begin() + static_cast<std::ptrdiff_t>(index));
        result->parent_ = nullptr;
        return result;
    }

    void clearChildren() {
        for (auto& child : children_) child->parent_ = nullptr;
        children_.clear();
    }

    UINode* find(UIID targetId) {
        if (id_ == targetId) return this;
        for (auto& child : children_)
            if (UINode* found = child->find(targetId)) return found;
        return nullptr;
    }

    const UINode* find(UIID targetId) const {
        if (id_ == targetId) return this;
        for (const auto& child : children_)
            if (const UINode* found = child->find(targetId)) return found;
        return nullptr;
    }

    UITransform& transform() { return transform_; }
    const UITransform& transform() const { return transform_; }

    UILayoutData& layout() { return layout_; }
    const UILayoutData& layout() const { return layout_; }

    UIAppearance& appearance() { return appearance_; }
    const UIAppearance& appearance() const { return appearance_; }
    // Calculated canvas-space bounds. Authored transform values remain unchanged.
    const UIRect& computedRect() const { return computedRect_; }
    void setComputedRect(const UIRect& rect) { computedRect_ = rect; }

private:
    bool containsNode(const UINode* target) const {
        if (this == target) return true;
        for (const auto& child : children_)
            if (child->containsNode(target)) return true;
        return false;
    }

    UIID id_ = InvalidUIID;
    std::string type_;
    std::string name_;
    UINode* parent_ = nullptr;
    std::vector<std::unique_ptr<UINode>> children_;
    UITransform transform_{};
    UILayoutData layout_{};
    UIAppearance appearance_{};
    UIRect computedRect_{};
};

} // namespace ui
