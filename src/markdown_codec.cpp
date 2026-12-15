#include "markdown_codec.h"
#include <string_view>
#ifdef M3_USE_CMARK
#include <cmark.h>
#include <memory>
#include <new>
#endif
namespace m3 {
namespace {
enum class Field { Paragraph, Heading, Item, LinkLabel, ImageAlt };
std::string_view take_line(std::string_view &text) {
    const auto end = text.find_first_of("\r\n");
    const auto line = text.substr(0, end);
    if (end == std::string_view::npos) text = {};
    else {
        const auto newline = text[end];
        text.remove_prefix(end + 1);
        if (newline == '\r' && !text.empty() && text.front() == '\n') text.remove_prefix(1);
    }
    return line;
}
#ifdef M3_USE_CMARK
void append_encoded(std::string &out, std::string_view text, cmark_text_context context,
                    size_t indent = 0, int grammar = CMARK_OPT_VIEWER | CMARK_OPT_LINKIFY) {
    const std::unique_ptr<char, void (*)(void *)> encoded(
        cmark_text_to_markdown(text.data(), text.size(), context, grammar),
        cmark_get_default_mem_allocator()->free);
    // The model guarantees valid UTF-8 without embedded NULs.
    if (!encoded) throw std::bad_alloc();
    if (!indent) {
        out += encoded.get();
        return;
    }
    std::string_view remaining(encoded.get());
    while (!remaining.empty()) {
        out += take_line(remaining);
        if (!remaining.empty()) {
            out += '\n';
            out.append(indent, ' ');
        }
    }
}
void append_escaped_text(std::string &out, std::string_view text, Field field) {
    if (text.find_first_of("\r\n") != std::string_view::npos) {
        // Inline fields use authored breaks, not paragraph hard breaks. Protect
        // the fragments independently so delimiters cannot span a generated tag.
        // cmark never linkifies the contents of a link or image label.
        const bool label = field == Field::LinkLabel || field == Field::ImageAlt;
        const int grammar = CMARK_OPT_VIEWER | (label ? 0 : CMARK_OPT_LINKIFY);
        while (!text.empty()) {
            const auto size = text.size();
            const auto line = take_line(text);
            if (!line.empty()) append_encoded(out, line, CMARK_TEXT_INLINE, 0, grammar);
            if (line.size() < size) out += "<br>";
        }
        return;
    }
    switch (field) {
    case Field::Paragraph: return append_encoded(out, text, CMARK_TEXT_PARAGRAPH);
    case Field::Heading: return append_encoded(out, text, CMARK_TEXT_ATX_HEADING);
    case Field::Item: return append_encoded(out, text, CMARK_TEXT_LIST_ITEM);
    case Field::LinkLabel: return append_encoded(out, text, CMARK_TEXT_LINK_LABEL);
    case Field::ImageAlt: return append_encoded(out, text, CMARK_TEXT_IMAGE_ALT);
    }
}
#else
void append_escaped_text(std::string &out, std::string_view text, Field) {
    for (size_t i = 0; i < text.size(); ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        switch (byte) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '\\': case '`': case '*': case '_': case '{': case '}':
        case '[': case ']': case '(': case ')': case '#': case '+':
        case '-': case '.': case '!': case '|': case '~':
            out += '\\';
            out += static_cast<char>(byte);
            break;
        case '\r':
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out += "<br>";
            break;
        case '\n': out += "<br>"; break;
        default:
            if (byte < 0x20 || byte == 0x7f) {
                out += "&#";
                out += std::to_string(byte);
                out += ';';
            } else out += static_cast<char>(byte);
        }
    }
}
#endif
void append_readable_text(std::string &out, std::string_view text, bool bracketed) {
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out += "<br>";
        } else if (ch == '\n') {
            out += "<br>";
        } else if (bracketed && (ch == '\\' || ch == '[' || ch == ']')) {
            out += '\\';
            out += ch;
        } else {
            out += ch;
        }
    }
}
void append_text(std::string &out, std::string_view text, const MarkdownOptions &options,
                 Field field) {
    if (options.escape_text) append_escaped_text(out, text, field);
    else append_readable_text(out, text, field == Field::LinkLabel || field == Field::ImageAlt);
}
void append_topic(std::string &out, const std::string &topic, const MarkdownOptions &options,
                  Field field) {
    if (topic.empty()) out += "(untitled)";
    else append_text(out, topic, options, field);
}
void append_anchor(std::string &out, const std::string &id) {
    static constexpr char hex[] = "0123456789abcdef";
    out += "m3-node-";
    for (unsigned char byte : id) {
        out += hex[byte >> 4];
        out += hex[byte & 0xf];
    }
}
void append_destination(std::string &out, const std::string &url) {
    static constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned char byte : url) {
        if (byte <= 0x20 || byte >= 0x7f || byte == '<' || byte == '>' || byte == '"' || byte == '\\') {
            out += '%';
            out += hex[byte >> 4];
            out += hex[byte & 0xf];
        } else if (byte == '&') out += "&amp;";
        else out += static_cast<char>(byte);
    }
}
void append_note(std::string &out, size_t indent, std::string_view note,
                 const MarkdownOptions &options) {
    bool paragraph = false;
    while (!note.empty()) {
        auto line = take_line(note);
        if (line.find_first_not_of(" \t") == std::string_view::npos) {
            if (paragraph) out += "\n\n";
            paragraph = false;
            continue;
        }
        if (paragraph) out += options.escape_text ? "\\\n" : "\n";
        out.append(indent, ' ');
        if (options.escape_text) {
#ifdef M3_USE_CMARK
            // Encode the entire paragraph together: delimiters can pair across
            // hard breaks. Only generated continuation lines get list indentation.
            const auto *start = line.data();
            const auto *end = start + line.size();
            while (!note.empty()) {
                const auto next = take_line(note);
                if (next.find_first_not_of(" \t") == std::string_view::npos) break;
                end = next.data() + next.size();
            }
            append_encoded(out, {start, static_cast<size_t>(end - start)}, CMARK_TEXT_PARAGRAPH, indent);
            out += "\n\n";
            continue;
#else
            // Authored indentation is text, not a Markdown code block or nested list.
            while (!line.empty() && line.front() == ' ') {
                out += "&#32;";
                line.remove_prefix(1);
            }
            append_escaped_text(out, line, Field::Paragraph);
#endif
        } else {
            out.append(line.data(), line.size());
        }
        paragraph = true;
    }
    if (paragraph) out += "\n\n";
}
// Icons, tags and reference labels can contain delimiters that pair across
// adjacent values. Give cmark one complete field, not a sequence of tokens.
class Composite {
    std::string &out;
    const MarkdownOptions &options;
    Field field;
#ifdef M3_USE_CMARK
    std::string buffer;
#endif
public:
    Composite(std::string &out, const MarkdownOptions &options, Field field)
        : out(out), options(options), field(field) {}
    void literal(std::string_view value) {
#ifdef M3_USE_CMARK
        if (options.escape_text) { buffer += value; return; }
#endif
        out += value;
    }
    void text(std::string_view value) {
#ifdef M3_USE_CMARK
        if (options.escape_text) { buffer += value; return; }
#endif
        append_text(out, value, options, field);
    }
    void finish() {
#ifdef M3_USE_CMARK
        if (options.escape_text) {
            append_escaped_text(out, buffer, field);
            buffer.clear();
        }
#endif
    }
};
void append_values(std::string &out, size_t indent, const std::vector<std::string> &values,
                   bool tags, const MarkdownOptions &options) {
    Composite line(out, options, Field::Paragraph);
    bool first = true;
    for (const auto &value : values) {
        if (value.empty()) continue;
        if (first) out.append(indent, ' ');
        else line.literal(" ");
        if (tags) line.text("#");
        line.text(value);
        first = false;
    }
    if (!first) {
        line.finish();
        out += "\n\n";
    }
}
struct Reference { const Node *node; const Link *link; };
void append_title(std::string &out, const std::string &title) {
    for (unsigned char byte : title) {
        switch (byte) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\\': out += "\\\\"; break;
        default:
            if (byte < 0x20 || byte == 0x7f) {
                out += "&#";
                out += std::to_string(byte);
                out += ';';
            } else out += static_cast<char>(byte);
        }
    }
}
void append_references(std::string &out, const std::vector<Reference> &references,
                       const MarkdownOptions &options) {
    Composite label(out, options, options.include_anchors ? Field::LinkLabel : Field::Paragraph);
    bool first = true;
    for (const auto &reference : references) {
        const auto &link = *reference.link;
        const auto &topic = reference.node->attrs.topic;
        if (options.include_anchors) {
            if (!first) out += ' ';
            out += '[';
        } else if (!first) label.literal(" ");
        first = false;
        if (link.icon.find_first_not_of(" \t\r\n\f\v") != std::string::npos) {
            label.text(link.icon);
            label.literal(" ");
        }
        label.literal("↗ ");
        if (topic.empty()) label.literal("(untitled)");
        else label.text(topic);
        if (options.include_anchors) {
            label.finish();
            out += "](#";
            append_anchor(out, reference.node->id);
            if (!link.topic.empty()) {
                out += " \"";
                append_title(out, link.topic);
                out += '"';
            }
            out += ')';
        } else if (!link.topic.empty()) {
            label.literal(" (");
            label.text(link.topic);
            label.literal(")");
        }
    }
    if (!options.include_anchors) label.finish();
}
void append_content(std::string &out, size_t indent, const Attributes &attrs,
                    const std::vector<Reference> *references, const MarkdownOptions &options) {
    append_values(out, indent, attrs.icons, false, options);
    append_values(out, indent, attrs.tags, true, options);
    if (!attrs.hyperlink.empty()) {
        out.append(indent, ' ');
        out += '[';
        append_text(out, attrs.hyperlink, options, Field::LinkLabel);
        out += "](<";
        append_destination(out, attrs.hyperlink);
        out += ">)\n\n";
    }
    if (references) {
        out.append(indent, ' ');
        append_references(out, *references, options);
        out += "\n\n";
    }
    append_note(out, indent, attrs.note, options);
    if (attrs.image && !attrs.image->url.empty()) {
        out.append(indent, ' ');
        out += "![";
        append_topic(out, attrs.topic, options, Field::ImageAlt);
        out += "](<";
        append_destination(out, attrs.image->url);
        out += ">)\n\n";
    }
}
}
std::string encode_markdown(const Model &model, const MarkdownOptions &options) {
    std::unordered_map<const Node *, std::vector<Reference>> references;
    for (const auto *link : sorted_links(model)) {
        const auto *source = &get_node(model, link->source);
        const auto *target = &get_node(model, link->target);
        const auto arrow = link->style.find("arrowDirection");
        const bool both = !link->directed || (arrow != link->style.end() && *arrow == "both");
        const bool backward = !both && arrow != link->style.end() && *arrow == "backward";
        if (!backward) references[source].push_back({target, link});
        if (backward || (both && source != target)) references[target].push_back({source, link});
    }
    struct Frame { const Node *node; size_t depth; };
    std::vector<Frame> pending;
    pending.reserve(model.orphans.size() + 1);
    for (auto it = model.orphans.rbegin(); it != model.orphans.rend(); ++it)
        pending.push_back({&get_node(model, *it), 0});
    pending.push_back({&get_node(model, model.root), 0});
    std::string out;
    while (!pending.empty()) {
        const auto frame = pending.back();
        pending.pop_back();
        const auto &node = *frame.node;
        size_t indent = 0;
        if (frame.depth < 6) {
            out.append(frame.depth + 1, '#');
            out += ' ';
        } else {
            out.append((frame.depth - 6) * 4, ' ');
            out += "- ";
            indent = (frame.depth - 5) * 4;
        }
        if (options.include_anchors) {
            out += "<a id=\"";
            append_anchor(out, node.id);
            out += "\"></a>";
        }
        append_topic(out, node.attrs.topic, options, frame.depth < 6 ? Field::Heading : Field::Item);
        out += "\n\n";
        const auto related = references.find(&node);
        append_content(out, indent, node.attrs,
                       related == references.end() ? nullptr : &related->second, options);
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
            pending.push_back({&get_node(model, *it), frame.depth + 1});
    }
    out.pop_back();
    return out;
}
}
