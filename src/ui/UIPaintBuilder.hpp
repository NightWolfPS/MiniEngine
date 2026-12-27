#pragma once

#include "UIPaintCommand.hpp"
#include "UIDocument.hpp"

#include <algorithm>
#include <cmath>

namespace ui {

// Converts the retained widget tree into an ordered, backend-neutral paint list.
// Layout must be calculated before build() is called.
class UIPaintBuilder {
public:
    static void build(const UIDocument& document,
                      UIPaintCommandList& output,
                      float layerOpacity = 1.f) {
        output.clear();
        if (!document.root()) return;

        const float opacity = sanitizeOpacity(layerOpacity);
        buildNode(*document.root(), opacity, output);
    }

private:
    static float sanitizeOpacity(float value) {
        return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 1.f;
    }

    static UIColor effectiveColor(UIColor color, float inheritedOpacity) {
        color.r = std::isfinite(color.r) ? color.r : 1.f;
        color.g = std::isfinite(color.g) ? color.g : 1.f;
        color.b = std::isfinite(color.b) ? color.b : 1.f;
        color.a = sanitizeOpacity(color.a) * inheritedOpacity;
        return color;
    }

    static UIPaintCommand baseCommand(const UINode& node,
                                      UIPaintCommandType type,
                                      float opacity) {
        UIPaintCommand command;
        command.type = type;
        command.sourceNode = node.id();
        command.rect = node.computedRect();
        command.color = effectiveColor(node.appearance().tint, opacity);
        command.rotation = std::isfinite(node.transform().rotation)
            ? node.transform().rotation : 0.f;
        command.scale = {
            std::isfinite(node.transform().scale.x) ? node.transform().scale.x : 1.f,
            std::isfinite(node.transform().scale.y) ? node.transform().scale.y : 1.f
        };
        command.pivot = node.transform().pivot;
        return command;
    }

    static void buildNode(const UINode& node,
                          float inheritedOpacity,
                          UIPaintCommandList& output) {
        if (!node.appearance().visible) return;

        const float opacity = inheritedOpacity * sanitizeOpacity(node.appearance().opacity);
        if (opacity <= 0.f) return;

        if (const auto* button = dynamic_cast<const UIButton*>(&node)) {
            UIPaintCommand background = baseCommand(node, UIPaintCommandType::FillRect, opacity);
            output.add(std::move(background));

            if (!button->label().empty()) {
                UIPaintCommand label = baseCommand(node, UIPaintCommandType::Text, opacity);
                label.text = button->label();
                label.hasClipRect = true;
                label.clipRect = node.computedRect();
                output.add(std::move(label));
            }
        } else if (const auto* panel = dynamic_cast<const UIPanel*>(&node)) {
            output.add(baseCommand(*panel, UIPaintCommandType::FillRect, opacity));
        } else if (const auto* text = dynamic_cast<const UIText*>(&node)) {
            UIPaintCommand command = baseCommand(node, UIPaintCommandType::Text, opacity);
            command.text = text->text();
            command.resourceId = text->fontId();
            command.fontSize = text->fontSize();
            command.textAlignment = text->alignment();
            command.textVerticalAlignment = text->verticalAlignment();
            command.wordWrap = text->wordWrap();
            command.hasClipRect = true;
            command.clipRect = node.computedRect();
            output.add(std::move(command));
        } else if (const auto* image = dynamic_cast<const UIImage*>(&node)) {
            UIPaintCommand command = baseCommand(node, UIPaintCommandType::Image, opacity);
            command.resourceId = image->textureId();
            command.sourceRect = image->sourceRect();
            command.hasSourceRect = image->hasSourceRect();
            command.nineSliceEnabled = image->nineSliceEnabled();
            command.nineSliceBorders = image->nineSliceBorders();
            output.add(std::move(command));
        }

        // Parent paint is emitted before descendants, preserving tree paint order.
        for (const auto& child : node.children())
            buildNode(*child, opacity, output);
    }
};

} // namespace ui
