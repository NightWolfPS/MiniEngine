#pragma once

#include "UINode.hpp"

#include <algorithm>
#include <cmath>

namespace ui {

// Calculates canvas-space bounds from authored transforms and parent layout rules.
// Coordinates use a top-left origin with positive Y directed downward.
class UILayoutEngine {
public:
    static void calculate(UINode& root, const UIRect& viewport) {
        const UIRect safeViewport{
            {finiteOrZero(viewport.position.x), finiteOrZero(viewport.position.y)},
            {nonNegative(viewport.size.x), nonNegative(viewport.size.y)}
        };
        root.setComputedRect(safeViewport);
        layoutChildren(root);
    }

private:
    static constexpr float AnchorEpsilon = 0.0001f;

    static float finiteOrZero(float value) {
        return std::isfinite(value) ? value : 0.f;
    }

    static float nonNegative(float value) {
        return std::max(0.f, finiteOrZero(value));
    }

    static UIRect contentRect(const UINode& parent) {
        const UIRect& bounds = parent.computedRect();
        const UIMargins& padding = parent.layout().padding;
        const float left = nonNegative(padding.left);
        const float top = nonNegative(padding.top);
        const float right = nonNegative(padding.right);
        const float bottom = nonNegative(padding.bottom);

        const float width = nonNegative(bounds.size.x - left - right);
        const float height = nonNegative(bounds.size.y - top - bottom);
        return {{bounds.position.x + left, bounds.position.y + top}, {width, height}};
    }

    static UIRect absoluteRect(const UINode& child, const UIRect& area) {
        const UITransform& transform = child.transform();
        return {
            {area.position.x + finiteOrZero(transform.position.x),
             area.position.y + finiteOrZero(transform.position.y)},
            {nonNegative(transform.size.x), nonNegative(transform.size.y)}
        };
    }

    static UIRect anchoredRect(const UINode& child, const UIRect& area) {
        const UITransform& t = child.transform();
        const UIMargins& m = t.margins;
        const float minX = finiteOrZero(t.anchorMin.x);
        const float minY = finiteOrZero(t.anchorMin.y);
        const float maxX = finiteOrZero(t.anchorMax.x);
        const float maxY = finiteOrZero(t.anchorMax.y);
        const float offsetX = finiteOrZero(t.position.x);
        const float offsetY = finiteOrZero(t.position.y);
        const float width = nonNegative(t.size.x);
        const float height = nonNegative(t.size.y);

        UIRect result{};
        if (std::abs(maxX - minX) <= AnchorEpsilon) {
            result.position.x = area.position.x + area.size.x * minX
                + offsetX - finiteOrZero(t.pivot.x) * width;
            result.size.x = width;
        } else {
            const float left = nonNegative(m.left);
            const float right = nonNegative(m.right);
            const float start = area.position.x + area.size.x * minX + left + offsetX;
            const float end = area.position.x + area.size.x * maxX - right + offsetX;
            result.position.x = start;
            result.size.x = nonNegative(end - start);
        }

        if (std::abs(maxY - minY) <= AnchorEpsilon) {
            result.position.y = area.position.y + area.size.y * minY
                + offsetY - finiteOrZero(t.pivot.y) * height;
            result.size.y = height;
        } else {
            const float top = nonNegative(m.top);
            const float bottom = nonNegative(m.bottom);
            const float start = area.position.y + area.size.y * minY + top + offsetY;
            const float end = area.position.y + area.size.y * maxY - bottom + offsetY;
            result.position.y = start;
            result.size.y = nonNegative(end - start);
        }
        return result;
    }

    static void layoutChildren(UINode& parent) {
        const UIRect area = contentRect(parent);
        const UILayoutData& layout = parent.layout();
        const float spacingX = finiteOrZero(layout.spacing.x);
        const float spacingY = finiteOrZero(layout.spacing.y);

        float cursorX = area.position.x;
        float cursorY = area.position.y;
        const std::uint32_t columns = std::max<std::uint32_t>(1, layout.columns);

        for (std::size_t i = 0; i < parent.childCount(); ++i) {
            UINode* child = parent.childAt(i);
            if (!child) continue;

            UIRect bounds{};
            switch (layout.mode) {
            case UILayoutMode::Anchors:
                bounds = anchoredRect(*child, area);
                break;

            case UILayoutMode::Horizontal: {
                bounds = {{cursorX, area.position.y},
                          {nonNegative(child->transform().size.x),
                           nonNegative(child->transform().size.y)}};
                cursorX += bounds.size.x + spacingX;
                break;
            }

            case UILayoutMode::Vertical: {
                bounds = {{area.position.x, cursorY},
                          {nonNegative(child->transform().size.x),
                           nonNegative(child->transform().size.y)}};
                cursorY += bounds.size.y + spacingY;
                break;
            }

            case UILayoutMode::Grid: {
                const std::size_t column = i % columns;
                const std::size_t row = i / columns;
                bounds = {{
                    area.position.x + static_cast<float>(column) *
                        (nonNegative(child->transform().size.x) + spacingX),
                    area.position.y + static_cast<float>(row) *
                        (nonNegative(child->transform().size.y) + spacingY)
                }, {
                    nonNegative(child->transform().size.x),
                    nonNegative(child->transform().size.y)
                }};
                break;
            }

            case UILayoutMode::Absolute:
            case UILayoutMode::Auto:
            default:
                // Auto currently preserves authored child positions. Content-driven
                // sizing will be added once its sizing policy is specified.
                bounds = absoluteRect(*child, area);
                break;
            }

            child->setComputedRect(bounds);
            layoutChildren(*child);
        }
    }
};

} // namespace ui
