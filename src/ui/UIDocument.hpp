#pragma once

#include "UIWidgetFactory.hpp"

#include <algorithm>
#include <memory>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>

namespace ui {

// Owns one UI tree. A document is independent from scenes and rendering backends.
class UIDocument {
public:
    static constexpr std::uint32_t CurrentFormatVersion = 2;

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

    std::uint32_t formatVersion() const { return formatVersion_; }
    void setFormatVersion(std::uint32_t version) { formatVersion_ = version; }

    UINode* root() { return root_.get(); }
    const UINode* root() const { return root_.get(); }

    UIID createId() { return nextId_ == InvalidUIID ? InvalidUIID : nextId_++; }

    std::unique_ptr<UINode> createNode(const std::string& type,
                                       const std::string& name = {}) {
        const UIID id = createId();
        if (id == InvalidUIID) return {};
        return std::make_unique<UINode>(id, type, name);
    }

    std::unique_ptr<UIWidget> createWidget(const std::string& type,
                                          const std::string& name = {}) {
        const UIID id = createId();
        if (id == InvalidUIID) return {};
        return UIWidgetFactory::create(id, type, name);
    }

    UINode* find(UIID id) {
        return root_ ? root_->find(id) : nullptr;
    }

    const UINode* find(UIID id) const {
        return root_ ? root_->find(id) : nullptr;
    }

    bool addChild(UIID parentId, std::unique_ptr<UINode> child) {
        if (!root_ || !child) return false;
        UINode* parent = find(parentId);
        if (!parent || !hasUniqueIds(*child) || containsAnyId(*child)) return false;

        const UIID maxId = maximumId(*child);
        if (!parent->addChild(std::move(child))) return false;
        if (maxId >= nextId_) {
            nextId_ = maxId == std::numeric_limits<UIID>::max()
                ? InvalidUIID : maxId + 1;
        }
        return true;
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

    static UIID maximumId(const UINode& node) {
        UIID result = node.id();
        for (const auto& child : node.children())
            result = std::max(result, maximumId(*child));
        return result;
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
    std::uint32_t formatVersion_ = CurrentFormatVersion;
    UIID nextId_ = 1;
    std::unique_ptr<UINode> root_;
};

} // namespace ui
