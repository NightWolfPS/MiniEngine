#pragma once

#include "UIDocument.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ui {

// Describes how this layer participates in future pointer/keyboard routing.
// The policy is metadata for the runtime; actual input dispatch is added later.
enum class UIInputPolicy {
    None,
    PassThrough,
    BlockBelow,
    Modal
};

class UILayer {
public:
    struct DocumentEntry {
        UIID instanceId = InvalidUIID;
        std::unique_ptr<UIDocument> document;
    };

    UILayer(UIID id, std::string name, int zOrder = 0)
        : id_(id), name_(std::move(name)), zOrder_(zOrder) {}

    UILayer(const UILayer&) = delete;
    UILayer& operator=(const UILayer&) = delete;

    UIID id() const { return id_; }
    const std::string& name() const { return name_; }
    int zOrder() const { return zOrder_; }
    bool visible() const { return visible_; }
    float opacity() const { return opacity_; }
    UIInputPolicy inputPolicy() const { return inputPolicy_; }
    bool updateWhenPaused() const { return updateWhenPaused_; }
    UIDisplaySpace displaySpace() const { return displaySpace_; }
    int viewportId() const { return viewportId_; }

    void setName(std::string name) { name_ = std::move(name); }
    void setZOrder(int value) { zOrder_ = value; }
    void setVisible(bool value) { visible_ = value; }
    void setOpacity(float value) {
        opacity_ = std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 1.f;
    }
    void setInputPolicy(UIInputPolicy value) { inputPolicy_ = value; }
    void setUpdateWhenPaused(bool value) { updateWhenPaused_ = value; }
    void setDisplaySpace(UIDisplaySpace value) { displaySpace_ = value; }
    void setViewportId(int value) { viewportId_ = value; }

    // The layer owns each document instance. A document can be inserted only once
    // into a given layer; callers retain ownership if insertion fails.
    UIID addDocument(std::unique_ptr<UIDocument> document) {
        if (!document || !document->root() || nextDocumentId_ == InvalidUIID)
            return InvalidUIID;

        const UIID instanceId = nextDocumentId_++;
        documents_.push_back({instanceId, std::move(document)});
        return instanceId;
    }

    UIDocument* findDocument(UIID instanceId) {
        for (auto& entry : documents_)
            if (entry.instanceId == instanceId) return entry.document.get();
        return nullptr;
    }

    const UIDocument* findDocument(UIID instanceId) const {
        for (const auto& entry : documents_)
            if (entry.instanceId == instanceId) return entry.document.get();
        return nullptr;
    }

    std::unique_ptr<UIDocument> removeDocument(UIID instanceId) {
        for (auto it = documents_.begin(); it != documents_.end(); ++it) {
            if (it->instanceId != instanceId) continue;
            auto result = std::move(it->document);
            documents_.erase(it);
            return result;
        }
        return {};
    }

    const std::vector<DocumentEntry>& documents() const { return documents_; }

private:
    UIID id_ = InvalidUIID;
    std::string name_;
    int zOrder_ = 0;
    bool visible_ = true;
    float opacity_ = 1.f;
    UIInputPolicy inputPolicy_ = UIInputPolicy::PassThrough;
    bool updateWhenPaused_ = false;
    UIDisplaySpace displaySpace_ = UIDisplaySpace::ScreenOverlay;
    int viewportId_ = -1; // -1 means the primary viewport.
    UIID nextDocumentId_ = 1;
    std::vector<DocumentEntry> documents_;
};

} // namespace ui
