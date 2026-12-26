#pragma once

#include "UILayer.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ui {

// Owns the active UI layer stack and document instances.
// It deliberately has no dependency on Scene, Sim, OpenGL or a window system.
class UIRuntime {
public:
    UIRuntime() = default;
    UIRuntime(const UIRuntime&) = delete;
    UIRuntime& operator=(const UIRuntime&) = delete;

    UILayer* createLayer(const std::string& name, int zOrder = 0) {
        if (nextLayerId_ == InvalidUIID) return nullptr;
        auto layer = std::make_unique<UILayer>(nextLayerId_++, name, zOrder);
        UILayer* result = layer.get();
        layers_.push_back(std::move(layer));
        sortLayers();
        return result;
    }

    bool removeLayer(UIID id) {
        for (auto it = layers_.begin(); it != layers_.end(); ++it) {
            if ((*it)->id() != id) continue;
            layers_.erase(it);
            return true;
        }
        return false;
    }

    UILayer* findLayer(UIID id) {
        for (auto& layer : layers_)
            if (layer->id() == id) return layer.get();
        return nullptr;
    }

    const UILayer* findLayer(UIID id) const {
        for (const auto& layer : layers_)
            if (layer->id() == id) return layer.get();
        return nullptr;
    }

    bool setLayerZOrder(UIID id, int zOrder) {
        UILayer* layer = findLayer(id);
        if (!layer) return false;
        layer->setZOrder(zOrder);
        sortLayers();
        return true;
    }

    void clear() { layers_.clear(); }

    std::size_t layerCount() const { return layers_.size(); }

    // Layers are stored in ascending Z-order: the last visible layer is topmost.
    const std::vector<std::unique_ptr<UILayer>>& layers() const { return layers_; }

private:
    void sortLayers() {
        std::stable_sort(layers_.begin(), layers_.end(),
            [](const std::unique_ptr<UILayer>& a,
               const std::unique_ptr<UILayer>& b) {
                return a->zOrder() < b->zOrder();
            });
    }

    UIID nextLayerId_ = 1;
    std::vector<std::unique_ptr<UILayer>> layers_;
};

} // namespace ui
