#pragma once

#include "../ResourceManager.hpp"
#include "UIFontManager.hpp"
#include "UIDocument.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ui {

// Coordinates document-level references to the engine texture cache and UI fonts.
// It does not load GPU textures or own the underlying resource managers.
class UIResourceManager {
public:
    UIResourceManager(ResourceManager& textures, UIFontManager& fonts)
        : textures_(textures), fonts_(fonts) {}

    UIResourceManager(const UIResourceManager&) = delete;
    UIResourceManager& operator=(const UIResourceManager&) = delete;

    // Acquires each distinct resource used by a document once.
    // Calling this again for an already registered document refreshes its set.
    bool acquireDocument(const UIDocument& document) {
        return refreshDocument(document);
    }

    // Reconciles references after a document's widget tree or resource IDs change.
    // Newly required resources are acquired before obsolete references are released.
    bool refreshDocument(const UIDocument& document) {
        if (!document.root()) return false;

        ResourceSet desired;
        collectResources(*document.root(), desired);

        const auto current = documents_.find(&document);
        const ResourceSet empty;
        const ResourceSet& previous =
            current == documents_.end() ? empty : current->second;

        std::vector<std::string> acquiredTextures;
        std::vector<std::string> acquiredFonts;

        for (const auto& path : desired.textures) {
            if (previous.textures.find(path) != previous.textures.end()) continue;
            if (!textures_.retainTexture(path)) {
                rollback(acquiredTextures, acquiredFonts);
                return false;
            }
            acquiredTextures.push_back(path);
        }

        for (const auto& path : desired.fonts) {
            if (previous.fonts.find(path) != previous.fonts.end()) continue;
            if (!fonts_.retainFont(path)) {
                rollback(acquiredTextures, acquiredFonts);
                return false;
            }
            acquiredFonts.push_back(path);
        }

        if (current != documents_.end()) {
            releaseRemoved(previous, desired);
            current->second = std::move(desired);
        } else {
            documents_.emplace(&document, std::move(desired));
        }
        return true;
    }

    // Releases all references registered for this exact document instance.
    bool releaseDocument(const UIDocument& document) {
        const auto found = documents_.find(&document);
        if (found == documents_.end()) return false;

        for (const auto& path : found->second.textures)
            textures_.releaseTexture(path);
        for (const auto& path : found->second.fonts)
            fonts_.releaseFont(path);

        documents_.erase(found);
        return true;
    }

    void releaseAll() {
        for (const auto& entry : documents_) {
            for (const auto& path : entry.second.textures)
                textures_.releaseTexture(path);
            for (const auto& path : entry.second.fonts)
                fonts_.releaseFont(path);
        }
        documents_.clear();
    }

    std::size_t documentCount() const { return documents_.size(); }

private:
    struct ResourceSet {
        std::unordered_set<std::string> textures;
        std::unordered_set<std::string> fonts;
    };

    static void collectResources(const UINode& node, ResourceSet& output) {
        if (const auto* image = dynamic_cast<const UIImage*>(&node)) {
            const std::string path = vfs::norm(image->textureId());
            if (!path.empty()) output.textures.insert(path);
        }

        if (const auto* text = dynamic_cast<const UIText*>(&node)) {
            const std::string path = vfs::norm(text->fontId());
            if (!path.empty()) output.fonts.insert(path);
        }

        for (const auto& child : node.children())
            collectResources(*child, output);
    }

    void rollback(const std::vector<std::string>& acquiredTextures,
                  const std::vector<std::string>& acquiredFonts) {
        for (const auto& path : acquiredFonts) fonts_.releaseFont(path);
        for (const auto& path : acquiredTextures) textures_.releaseTexture(path);
    }

    void releaseRemoved(const ResourceSet& previous, const ResourceSet& desired) {
        for (const auto& path : previous.textures)
            if (desired.textures.find(path) == desired.textures.end())
                textures_.releaseTexture(path);

        for (const auto& path : previous.fonts)
            if (desired.fonts.find(path) == desired.fonts.end())
                fonts_.releaseFont(path);
    }

    ResourceManager& textures_;
    UIFontManager& fonts_;
    std::unordered_map<const UIDocument*, ResourceSet> documents_;
};

} // namespace ui
