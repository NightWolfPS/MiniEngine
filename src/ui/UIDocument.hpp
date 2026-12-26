#pragma once

#include "UINode.hpp"

#include <memory>
#include <string>
#include <unordered_set>
#include <utility>

namespace ui {

// Owns one UI tree. A document is independent from scenes and rendering backends.
class UIDocument {
public:
    static constexpr uint32_t CurrentFormatVersion = 1;

    explicit UIDocument(std::string name = {})
        : name_(std::move(name)),
          root_(std::make_unique<UINode>(nextId_++, "document_root", name_)) {}

    UIDocument(const UIDocument&) = delete;
    UIDocument& operator=(const UIDocument&) = delete;
    UIDocument(UIDocument&&) noexcept = default;
    UIDocument& operator=(UIDocument&&) noexcept = default;

    const std::string& name() const { return name_; }
    void setName(std::string name) {
        name_ = std::move(name);
        if (root_) root_->setName(name_);
    }

    uint32_t formatVersion() const { return formatVersion_; }
    void setFormatVersion(uint32_t version) { formatVersion_ = version; }

    UINode* root() { return root_.get(); }
    const UINode* root() const { return root_.get(); }

    UIID createId() { return nextId_++; }

    std::unique_ptr<UINode> createNode(const std::string& type,
                                       const std::string& name = {}) {
        return std::make_unique<UINode>(createId(), type, name);
    }

    UINode* find(UIID id) {
        return root_ ? root_->find(id) : nullptr;
    }

    const UINode* find(UIID id) const {
        return root_ ? root_->find(id) : nullptr;
    }

    bool addChild(UIID parentId, std::unique_ptr<UINode> child) {
        if (!root_ || !child || !find(parentId)) return false;
        if (!hasUniqueIds(*child)) return false;
        if (containsAnyId(*child)) return false;
        return find(parentId)->addChild(std::move(child));
    }

    std::unique_ptr<UINode> removeNode(UIID id) {
        if (!root_ || id == root_->id()) return {};
        UINode* node = find(id);
        if (!node || !node->parent()) return {};
        return node->parent()->removeChild(id);
    }

    void clear() {
        if (!root_) {
            nextId_ = 1;
            root_ = std::make_unique<UINode>(nextId_++, "document_root", name_);
            return;
        }
        root_->clearChildren();
        nextId_ = root_->id() + 1;
    }

private:
    static bool collectIds(const UINode& node, std::unordered_set<UIID>& ids) {
        if (node.id() == InvalidUIID || !ids.insert(node.id()).second) return false;
        for (const auto& child : node.children())
            if (!collectIds(*child, ids)) return false;
        return true;
    }

    static bool hasUniqueIds(const UINode& node) {
        std::unordered_set<UIID> ids;
        return collectIds(node, ids);
    }

    bool containsAnyId(const UINode& subtree) const {
        if (!root_) return false;
        std::unordered_set<UIID> ids;
        if (!collectIds(subtree, ids)) return true;
        for (UIID id : ids)
            if (find(id)) return true;
        return false;
    }

    std::string name_;
    uint32_t formatVersion_ = CurrentFormatVersion;
    UIID nextId_ = 1;
    std::unique_ptr<UINode> root_;
};

} // namespace ui
