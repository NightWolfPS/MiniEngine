#pragma once

#include "UIDocument.hpp"

#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <utility>

namespace ui {

// Versioned, deterministic text serialization for .ui documents.
// The serializer is independent from filesystem/VFS so callers can choose storage.
class UIDocumentSerializer {
public:
    static bool serialize(const UIDocument& document, std::string& output) {
        if (!document.root()) return false;

        std::ostringstream stream;
        stream << std::setprecision(std::numeric_limits<float>::max_digits10);
        stream << "MINIENGINE_UI " << UIDocument::CurrentFormatVersion << '\n';
        stream << "DOCUMENT " << quote(document.name()) << '\n';
        writeLayout(stream, *document.root());
        for (const auto& child : document.root()->children()) {
            if (!child || !writeNode(stream, *child)) return false;
        }
        stream << "END_DOCUMENT\n";
        if (!stream.good()) return false;
        output = stream.str();
        return true;
    }

    static bool deserialize(const std::string& input, UIDocument& destination,
                            std::string* error = nullptr) {
        std::istringstream stream(input);
        std::string line;
        std::uint32_t version = 0;
        if (!std::getline(stream, line) || !parseHeader(line, version))
            return fail(error, "Invalid UI document header.");
        if (version < 1 || version > UIDocument::CurrentFormatVersion)
            return fail(error, "Unsupported UI document version.");

        if (!std::getline(stream, line)) return fail(error, "Missing document metadata.");
        std::string name;
        if (!parseDocumentLine(line, name))
            return fail(error, "Invalid document metadata.");

        UIDocument parsed(name);
        parsed.setFormatVersion(UIDocument::CurrentFormatVersion);

        if (!std::getline(stream, line) || !readLayout(line, *parsed.root()))
            return fail(error, "Invalid root layout.");

        bool ended = false;
        while (std::getline(stream, line)) {
            if (line == "END_DOCUMENT") {
                ended = true;
                break;
            }
            std::unique_ptr<UINode> child;
            if (!readNode(stream, line, child, error)) return false;
            if (!parsed.addChild(parsed.root()->id(), std::move(child)))
                return fail(error, "Duplicate or invalid node ID in document.");
        }

        if (!ended) return fail(error, "Document terminator is missing.");
        while (std::getline(stream, line))
            if (!line.empty()) return fail(error, "Unexpected data after document terminator.");

        destination = std::move(parsed);
        if (error) error->clear();
        return true;
    }

private:
    static std::string encode(const std::string& value) {
        std::string result;
        result.reserve(value.size());
        for (char c : value) {
            switch (c) {
            case '\\': result += "\\\\"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default: result += c; break;
            }
        }
        return result;
    }

    static bool decode(const std::string& value, std::string& result) {
        result.clear();
        result.reserve(value.size());
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (value[i] != '\\') {
                result += value[i];
                continue;
            }
            if (++i >= value.size()) return false;
            switch (value[i]) {
            case '\\': result += '\\'; break;
            case 'n': result += '\n'; break;
            case 'r': result += '\r'; break;
            case 't': result += '\t'; break;
            default: return false;
            }
        }
        return true;
    }

    static std::string quote(const std::string& value) {
        std::ostringstream stream;
        stream << std::quoted(encode(value));
        return stream.str();
    }

    static bool readQuoted(std::istringstream& stream, std::string& value) {
        std::string encoded;
        if (!(stream >> std::quoted(encoded))) return false;
        return decode(encoded, value);
    }

    static bool fail(std::string* error, const char* message) {
        if (error) *error = message;
        return false;
    }

    static bool parseHeader(const std::string& line, std::uint32_t& version) {
        std::istringstream stream(line);
        std::string token, extra;
        return (stream >> token >> version) && token == "MINIENGINE_UI" && !(stream >> extra);
    }

    static bool parseDocumentLine(const std::string& line, std::string& name) {
        std::istringstream stream(line);
        std::string token, extra;
        return (stream >> token) && token == "DOCUMENT" &&
            readQuoted(stream, name) && !(stream >> extra);
    }

    static int layoutModeValue(UILayoutMode mode) {
        return static_cast<int>(mode);
    }

    static bool validLayoutMode(int value) {
        return value >= static_cast<int>(UILayoutMode::Absolute) &&
               value <= static_cast<int>(UILayoutMode::Auto);
    }

    static void writeLayout(std::ostream& stream, const UINode& node) {
        const UILayoutData& l = node.layout();
        stream << "LAYOUT " << layoutModeValue(l.mode) << ' '
               << l.spacing.x << ' ' << l.spacing.y << ' '
               << l.padding.left << ' ' << l.padding.top << ' '
               << l.padding.right << ' ' << l.padding.bottom << ' '
               << l.columns << '\n';
    }

    static bool readLayout(const std::string& line, UINode& node) {
        std::istringstream stream(line);
        std::string token, extra;
        int mode = 0;
        UILayoutData value;
        if (!(stream >> token >> mode >> value.spacing.x >> value.spacing.y
              >> value.padding.left >> value.padding.top >> value.padding.right
              >> value.padding.bottom >> value.columns) ||
            token != "LAYOUT" || (stream >> extra) || !validLayoutMode(mode))
            return false;
        if (!finite(value.spacing.x) || !finite(value.spacing.y) ||
            !finite(value.padding.left) || !finite(value.padding.top) ||
            !finite(value.padding.right) || !finite(value.padding.bottom))
            return false;
        value.mode = static_cast<UILayoutMode>(mode);
        node.layout() = value;
        return true;
    }

    static bool finite(float value) { return std::isfinite(value); }

    static bool writeNode(std::ostream& stream, const UINode& node) {
        stream << "NODE " << node.id() << ' ' << quote(node.type()) << ' '
               << quote(node.name()) << '\n';

        const UITransform& t = node.transform();
        stream << "TRANSFORM "
               << t.position.x << ' ' << t.position.y << ' '
               << t.size.x << ' ' << t.size.y << ' '
               << t.scale.x << ' ' << t.scale.y << ' '
               << t.pivot.x << ' ' << t.pivot.y << ' '
               << t.anchorMin.x << ' ' << t.anchorMin.y << ' '
               << t.anchorMax.x << ' ' << t.anchorMax.y << ' '
               << t.margins.left << ' ' << t.margins.top << ' '
               << t.margins.right << ' ' << t.margins.bottom << ' '
               << t.rotation << '\n';
        writeLayout(stream, node);

        const UIAppearance& a = node.appearance();
        stream << "APPEARANCE " << a.tint.r << ' ' << a.tint.g << ' '
               << a.tint.b << ' ' << a.tint.a << ' ' << a.opacity << ' '
               << (a.visible ? 1 : 0) << '\n';

        if (const auto* widget = dynamic_cast<const UIWidget*>(&node)) {
            stream << "WIDGET " << (widget->enabled() ? 1 : 0) << ' '
                   << (widget->focusable() ? 1 : 0);
            if (const auto* container = dynamic_cast<const UIContainer*>(&node))
                stream << ' ' << (container->clipChildren() ? 1 : 0);
            stream << '\n';
        }

        if (const auto* text = dynamic_cast<const UIText*>(&node)) {
            stream << "TEXT " << quote(text->text()) << ' '
                   << quote(text->fontId()) << ' ' << text->fontSize() << ' '
                   << static_cast<int>(text->alignment()) << ' '
                   << static_cast<int>(text->verticalAlignment()) << ' '
                   << (text->wordWrap() ? 1 : 0) << '\n';
        } else if (const auto* image = dynamic_cast<const UIImage*>(&node)) {
            const UIRect& rect = image->sourceRect();
            const UIMargins borders = image->nineSliceBorders();
            stream << "IMAGE " << quote(image->textureId()) << ' '
                   << (image->hasSourceRect() ? 1 : 0) << ' '
                   << rect.position.x << ' ' << rect.position.y << ' '
                   << rect.size.x << ' ' << rect.size.y << ' '
                   << (image->nineSliceEnabled() ? 1 : 0) << ' '
                   << borders.left << ' ' << borders.top << ' '
                   << borders.right << ' ' << borders.bottom << ' '
                   << (image->tileEnabled() ? 1 : 0) << ' '
                   << static_cast<int>(image->fitMode()) << '\n';
        } else if (const auto* button = dynamic_cast<const UIButton*>(&node)) {
            stream << "BUTTON " << quote(button->label()) << ' '
                   << (button->interactable() ? 1 : 0) << '\n';
        }

        for (const auto& child : node.children())
            if (!child || !writeNode(stream, *child)) return false;
        stream << "END_NODE\n";
        return stream.good();
    }

    static bool readNode(std::istream& input, const std::string& firstLine,
                         std::unique_ptr<UINode>& result, std::string* error) {
        std::istringstream header(firstLine);
        std::string token, type, name, extra;
        UIID id = InvalidUIID;
        if (!(header >> token >> id) || token != "NODE" ||
            !readQuoted(header, type) || !readQuoted(header, name) ||
            (header >> extra) || id == InvalidUIID)
            return fail(error, "Invalid node header.");

        std::unique_ptr<UINode> node = UIWidgetFactory::create(id, type, name);
        if (!node) node = std::make_unique<UINode>(id, type, name);

        std::string line;
        if (!std::getline(input, line)) return fail(error, "Missing node transform.");
        if (!readTransform(line, *node)) return fail(error, "Invalid node transform.");
        if (!std::getline(input, line) || !readLayout(line, *node))
            return fail(error, "Invalid node layout.");
        if (!std::getline(input, line) || !readAppearance(line, *node))
            return fail(error, "Invalid node appearance.");

        if (!std::getline(input, line)) return fail(error, "Missing widget properties.");
        if (line.rfind("WIDGET ", 0) == 0) {
            if (!readWidget(line, *node)) return fail(error, "Invalid widget properties.");
            if (!std::getline(input, line)) return fail(error, "Missing widget-specific data.");
        }

        if (auto* text = dynamic_cast<UIText*>(node.get())) {
            if (!readText(line, *text)) return fail(error, "Invalid text widget data.");
            if (!std::getline(input, line)) return fail(error, "Missing child node or terminator.");
        } else if (auto* image = dynamic_cast<UIImage*>(node.get())) {
            if (!readImage(line, *image)) return fail(error, "Invalid image widget data.");
            if (!std::getline(input, line)) return fail(error, "Missing child node or terminator.");
        } else if (auto* button = dynamic_cast<UIButton*>(node.get())) {
            if (!readButton(line, *button)) return fail(error, "Invalid button widget data.");
            if (!std::getline(input, line)) return fail(error, "Missing child node or terminator.");
        }

        while (line != "END_NODE") {
            std::unique_ptr<UINode> child;
            if (!readNode(input, line, child, error)) return false;
            if (!node->addChild(std::move(child)))
                return fail(error, "Could not attach child node.");
            if (!std::getline(input, line))
                return fail(error, "Node terminator is missing.");
        }

        result = std::move(node);
        return true;
    }

    static bool readTransform(const std::string& line, UINode& node) {
        std::istringstream stream(line);
        std::string token, extra;
        UITransform t;
        if (!(stream >> token
              >> t.position.x >> t.position.y >> t.size.x >> t.size.y
              >> t.scale.x >> t.scale.y >> t.pivot.x >> t.pivot.y
              >> t.anchorMin.x >> t.anchorMin.y >> t.anchorMax.x >> t.anchorMax.y
              >> t.margins.left >> t.margins.top >> t.margins.right
              >> t.margins.bottom >> t.rotation) ||
            token != "TRANSFORM" || (stream >> extra))
            return false;
        const float values[] = {
            t.position.x, t.position.y, t.size.x, t.size.y, t.scale.x, t.scale.y,
            t.pivot.x, t.pivot.y, t.anchorMin.x, t.anchorMin.y, t.anchorMax.x,
            t.anchorMax.y, t.margins.left, t.margins.top, t.margins.right,
            t.margins.bottom, t.rotation
        };
        for (float value : values) if (!finite(value)) return false;
        node.transform() = t;
        return true;
    }

    static bool readAppearance(const std::string& line, UINode& node) {
        std::istringstream stream(line);
        std::string token, extra;
        UIAppearance a;
        int visible = 0;
        if (!(stream >> token >> a.tint.r >> a.tint.g >> a.tint.b >> a.tint.a
              >> a.opacity >> visible) ||
            token != "APPEARANCE" || (stream >> extra) ||
            (visible != 0 && visible != 1))
            return false;
        if (!finite(a.tint.r) || !finite(a.tint.g) || !finite(a.tint.b) ||
            !finite(a.tint.a) || !finite(a.opacity))
            return false;
        a.visible = visible != 0;
        node.appearance() = a;
        return true;
    }

    static bool readWidget(const std::string& line, UINode& node) {
        auto* widget = dynamic_cast<UIWidget*>(&node);
        if (!widget) return false;
        std::istringstream stream(line);
        std::string token, extra;
        int enabled = 0, focusable = 0, clipChildren = 0;
        if (!(stream >> token >> enabled >> focusable) || token != "WIDGET" ||
            (enabled != 0 && enabled != 1) ||
            (focusable != 0 && focusable != 1))
            return false;

        const bool hasClipChildren = static_cast<bool>(stream >> clipChildren);
        if (hasClipChildren) {
            if ((clipChildren != 0 && clipChildren != 1) ||
                !dynamic_cast<UIContainer*>(&node))
                return false;
        } else if (!stream.eof()) {
            return false;
        }
        if (stream >> extra) return false;

        widget->setEnabled(enabled != 0);
        widget->setFocusable(focusable != 0);
        if (auto* container = dynamic_cast<UIContainer*>(&node))
            container->setClipChildren(hasClipChildren && clipChildren != 0);
        return true;
    }

    static bool readText(const std::string& line, UIText& text) {
        std::istringstream stream(line);
        std::string token, value, font, extra;
        float size = 0.f;
        int alignment = 0, vertical = 0, wrap = 0;
        if (!(stream >> token) || token != "TEXT" ||
            !readQuoted(stream, value) || !readQuoted(stream, font) ||
            !(stream >> size >> alignment >> vertical >> wrap) ||
            (stream >> extra) || !finite(size) || size <= 0.f ||
            alignment < 0 || alignment > 2 || vertical < 0 || vertical > 2 ||
            (wrap != 0 && wrap != 1))
            return false;
        text.setText(std::move(value));
        text.setFontId(std::move(font));
        text.setFontSize(size);
        text.setAlignment(static_cast<UITextAlignment>(alignment));
        text.setVerticalAlignment(static_cast<UITextVerticalAlignment>(vertical));
        text.setWordWrap(wrap != 0);
        return true;
    }

    static bool readImage(const std::string& line, UIImage& image) {
        std::istringstream stream(line);
        std::string token, texture;
        int hasRect = 0, nineSlice = 0;
        int tileEnabled = 0, fitMode = 0;
        bool hasTileField = false, hasFitModeField = false;
        UIRect rect;
        UIMargins borders;
        if (!(stream >> token) || token != "IMAGE" ||
            !readQuoted(stream, texture) ||
            !(stream >> hasRect >> rect.position.x >> rect.position.y
              >> rect.size.x >> rect.size.y >> nineSlice
              >> borders.left >> borders.top >> borders.right >> borders.bottom) ||
            (hasRect != 0 && hasRect != 1) ||
            (nineSlice != 0 && nineSlice != 1))
            return false;

        stream >> std::ws;
        if (stream.peek() != std::char_traits<char>::eof()) {
            if (!(stream >> tileEnabled) || (tileEnabled != 0 && tileEnabled != 1))
                return false;
            hasTileField = true;

            stream >> std::ws;
            if (stream.peek() != std::char_traits<char>::eof()) {
                if (!(stream >> fitMode) ||
                    fitMode < static_cast<int>(UIImageFitMode::Stretch) ||
                    fitMode > static_cast<int>(UIImageFitMode::Cover))
                    return false;
                hasFitModeField = true;
            }
        }

        stream >> std::ws;
        if (stream.peek() != std::char_traits<char>::eof())
            return false;

        const float values[] = {rect.position.x, rect.position.y, rect.size.x,
            rect.size.y, borders.left, borders.top, borders.right, borders.bottom};
        for (float value : values) if (!finite(value)) return false;
        image.setTextureId(std::move(texture));
        image.setSourceRect(rect);
        image.setSourceRectEnabled(hasRect != 0);
        image.setNineSliceEnabled(nineSlice != 0);
        image.setNineSliceBorders(borders);
        image.setTileEnabled(hasTileField && tileEnabled != 0);
        image.setFitMode(hasFitModeField
            ? static_cast<UIImageFitMode>(fitMode)
            : UIImageFitMode::Stretch);
        return true;
    }

    static bool readButton(const std::string& line, UIButton& button) {
        std::istringstream stream(line);
        std::string token, label, extra;
        int interactable = 0;
        if (!(stream >> token) || token != "BUTTON" ||
            !readQuoted(stream, label) || !(stream >> interactable) ||
            (stream >> extra) || (interactable != 0 && interactable != 1))
            return false;
        button.setLabel(std::move(label));
        button.setInteractable(interactable != 0);
        return true;
    }
};

} // namespace ui
