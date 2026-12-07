#include "orgchart/render.hpp"

#include "orgchart/fuzzy.hpp"

#include <cstdint>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace orgchart {
namespace {

constexpr std::string_view kReset = "\x1b[0m";
constexpr std::string_view kBold = "\x1b[1m";
constexpr std::string_view kDim = "\x1b[2m";
constexpr std::string_view kCyan = "\x1b[36m";
constexpr std::string_view kYellow = "\x1b[33m";

bool env_non_empty(const char* name) noexcept {
    const char* raw = std::getenv(name);
    return raw != nullptr && raw[0] != '\0';
}

bool locale_supports_utf8() {
    for (const char* var : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        const char* raw = std::getenv(var);
        if (raw != nullptr && raw[0] != '\0') {
            const std::string lower = fold_name(raw);
            return lower.find("utf-8") != std::string::npos ||
                   lower.find("utf8") != std::string::npos;
        }
    }
    return true;
}

void append_styled(
    std::string& out, std::string_view text, std::string_view code, bool enable) {
    if (!enable) {
        out.append(text);
        return;
    }
    out.append(code);
    out.append(text);
    out.append(kReset);
}

void append_id_badge(
    std::string& out, std::string_view id_text, bool use_color, std::string& scratch) {
    scratch.clear();
    scratch.push_back('[');
    scratch.append(id_text);
    scratch.push_back(']');
    out.push_back(' ');
    append_styled(out, scratch, kDim, use_color);
}

void append_summary_badge(
    std::string& out, std::uint32_t total, std::uint32_t direct, bool use_color) {
    if (total == 0) {
        append_styled(out, "(0 subordinates)", kDim, use_color);
        return;
    }
    const std::uint32_t indirect = total - direct;
    const std::string_view noun = (total == 1) ? "subordinate" : "subordinates";
    const std::string badge =
        std::format("({} {}: {} direct, {} indirect)", total, noun, direct, indirect);
    append_styled(out, badge, kCyan, use_color);
}

// Returns the valid UTF-8 sequence length starting at text[i] (2..4), or 0 if invalid.
std::size_t valid_utf8_multibyte_len(std::string_view text, std::size_t i) noexcept {
    const std::size_t n = text.size();
    const auto b0 = static_cast<unsigned char>(text[i]);
    if ((b0 & 0xE0U) == 0xC0U && i + 1 < n) {
        const auto b1 = static_cast<unsigned char>(text[i + 1]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
            static_cast<std::uint32_t>(b1 & 0x3FU);
        return ((b1 & 0xC0U) == 0x80U && cp >= 0x80U) ? 2U : 0U;
    }
    if ((b0 & 0xF0U) == 0xE0U && i + 2 < n) {
        const auto b1 = static_cast<unsigned char>(text[i + 1]);
        const auto b2 = static_cast<unsigned char>(text[i + 2]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
            ((static_cast<std::uint32_t>(b1 & 0x3FU)) << 6U) |
            static_cast<std::uint32_t>(b2 & 0x3FU);
        return ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U &&
                cp >= 0x800U && !(cp >= 0xD800U && cp <= 0xDFFFU))
                   ? 3U
                   : 0U;
    }
    if ((b0 & 0xF8U) == 0xF0U && i + 3 < n) {
        const auto b1 = static_cast<unsigned char>(text[i + 1]);
        const auto b2 = static_cast<unsigned char>(text[i + 2]);
        const auto b3 = static_cast<unsigned char>(text[i + 3]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
            ((static_cast<std::uint32_t>(b1 & 0x3FU)) << 12U) |
            ((static_cast<std::uint32_t>(b2 & 0x3FU)) << 6U) |
            static_cast<std::uint32_t>(b3 & 0x3FU);
        return ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U &&
                cp >= 0x10000U && cp <= 0x10FFFFU)
                   ? 4U
                   : 0U;
    }
    return 0U;
}

void append_tree_subtree(
    std::string& out, const OrgChart& chart, NodeIndex root, const RenderOptions& options) {
    constexpr std::string_view kUtf8Mid = "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ";
    constexpr std::string_view kUtf8Last = "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 ";
    constexpr std::string_view kUtf8Cont = "\xe2\x94\x82   ";

    const std::string_view mid_branch = options.use_ascii ? "|-- " : kUtf8Mid;
    const std::string_view last_branch = options.use_ascii ? "`-- " : kUtf8Last;
    const std::string_view cont_guide = options.use_ascii ? "|   " : kUtf8Cont;
    const std::string_view empty_guide = "    ";
    const bool show_ids = chart.has_distinct_ids();
    std::string id_scratch;

    append_styled(out, chart.name(root), kBold, options.use_color);
    if (show_ids) {
        append_id_badge(out, chart.id(root), options.use_color, id_scratch);
    }
    out.push_back(' ');
    append_summary_badge(
        out, chart.subordinate_count(root), chart.direct_report_count(root), options.use_color);
    out.push_back('\n');

    if (options.max_depth && *options.max_depth == 0) {
        return;
    }

    // Iterative traversal over direct-child chains using subtree_end jumps.
    // An explicit stack of ancestor continuation flags avoids recursion at any depth.
    struct Frame {
        NodeIndex node;
        std::uint32_t rel_depth;
        bool is_last;
        bool entering;
    };

    const NodeIndex root_end = chart.subtree_end(root);
    std::vector<Frame> stack;
    std::vector<bool> ancestor_has_next;
    std::vector<NodeIndex> kids_scratch;
    std::string prefix_scratch;

    auto push_children = [&](NodeIndex parent, std::uint32_t child_rel_depth) {
        kids_scratch.clear();
        const NodeIndex p_end = chart.subtree_end(parent);
        for (NodeIndex c = parent + 1U; c < p_end; c = chart.subtree_end(c)) {
            kids_scratch.push_back(c);
        }
        for (std::size_t idx = kids_scratch.size(); idx > 0; --idx) {
            const NodeIndex c = kids_scratch[idx - 1];
            const bool last = (idx == kids_scratch.size());
            stack.push_back(Frame{
                .node = c,
                .rel_depth = child_rel_depth,
                .is_last = last,
                .entering = true,
            });
        }
    };

    if (root + 1U < root_end) {
        push_children(root, 1U);
    }

    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();

        if (!frame.entering) {
            ancestor_has_next.pop_back();
            continue;
        }

        prefix_scratch.clear();
        for (const bool has_more : ancestor_has_next) {
            prefix_scratch.append(has_more ? cont_guide : empty_guide);
        }
        prefix_scratch.append(frame.is_last ? last_branch : mid_branch);
        append_styled(out, prefix_scratch, kDim, options.use_color);

        const bool is_manager = chart.direct_report_count(frame.node) > 0;
        append_styled(out, chart.name(frame.node), kBold, options.use_color && is_manager);
        if (show_ids) {
            append_id_badge(out, chart.id(frame.node), options.use_color, id_scratch);
        }

        const bool depth_capped = options.max_depth && frame.rel_depth >= *options.max_depth;
        const std::uint32_t hidden = chart.subordinate_count(frame.node);
        if (depth_capped && hidden > 0) {
            const std::string_view noun = (hidden == 1) ? "more report" : "more reports";
            out.push_back(' ');
            append_styled(
                out, std::format("(+{} {})", hidden, noun), kYellow, options.use_color);
        }
        out.push_back('\n');

        if (!depth_capped && hidden > 0) {
            ancestor_has_next.push_back(!frame.is_last);
            stack.push_back(Frame{
                .node = frame.node,
                .rel_depth = frame.rel_depth,
                .is_last = frame.is_last,
                .entering = false,
            });
            push_children(frame.node, frame.rel_depth + 1U);
        }
    }
}

void append_json_subordinate_object(
    std::string& out, const OrgChart& chart, NodeIndex manager, const RenderOptions& options,
    std::string_view indent) {
    const std::string inner = std::string(indent) + "  ";
    const std::string item_indent = inner + "  ";
    const std::uint32_t base_depth = chart.depth(manager);
    const bool show_ids = chart.has_distinct_ids();

    out.append(indent);
    out.append("{\n");
    out.append(inner);
    out.append("\"employee\": ");
    out.append(json_quote(chart.name(manager)));
    out.append(",\n");

    if (show_ids) {
        out.append(inner);
        out.append("\"id\": ");
        out.append(json_quote(chart.id(manager)));
        out.append(",\n");
        const NodeIndex mgr_parent = chart.parent(manager);
        out.append(inner);
        out.append("\"manager_id\": ");
        out.append(mgr_parent == kNoNode ? std::string("null")
                                         : json_quote(chart.id(mgr_parent)));
        out.append(",\n");
    }

    // Collect visible subordinates in O(visible_nodes) using Euler-tour subtree_end jumps
    // whenever a depth limit is active, skipping pruned subtrees completely.
    std::vector<NodeIndex> visible;
    if (!options.max_depth || *options.max_depth > 0) {
        const auto range = chart.subordinates(manager);
        if (!options.max_depth) {
            visible.reserve(range.count());
        }
        for (NodeIndex u = range.begin_idx; u < range.end_idx;) {
            const std::uint32_t rel = chart.depth(u) - base_depth;
            visible.push_back(u);
            if (options.max_depth && rel >= *options.max_depth) {
                u = chart.subtree_end(u);
            } else {
                ++u;
            }
        }
    }

    const std::uint32_t total_subs = chart.subordinate_count(manager);
    out.append(inner);
    out.append(std::format("\"direct_reports\": {},\n", chart.direct_report_count(manager)));
    out.append(inner);
    out.append(std::format("\"total_subordinates\": {},\n", total_subs));
    if (options.max_depth) {
        out.append(inner);
        out.append(std::format("\"max_depth\": {},\n", *options.max_depth));
        out.append(inner);
        out.append(std::format("\"shown_subordinates\": {},\n", visible.size()));
        out.append(inner);
        out.append(std::format(
            "\"truncated\": {},\n", (visible.size() < total_subs) ? "true" : "false"));
    }
    out.append(inner);
    out.append("\"subordinates\": [");

    if (!visible.empty()) {
        out.push_back('\n');
        for (std::size_t i = 0; i < visible.size(); ++i) {
            const NodeIndex u = visible[i];
            const NodeIndex p = chart.parent(u);
            const std::uint32_t rel = chart.depth(u) - base_depth;
            out.append(item_indent);
            out.append("{\"name\": ");
            out.append(json_quote(chart.name(u)));
            if (show_ids) {
                out.append(", \"id\": ");
                out.append(json_quote(chart.id(u)));
            }
            out.append(", \"manager\": ");
            out.append(json_quote(chart.name(p)));
            if (show_ids) {
                out.append(", \"manager_id\": ");
                out.append(json_quote(chart.id(p)));
            }
            out.append(std::format(", \"depth\": {}}}", rel));
            if (i + 1 < visible.size()) {
                out.push_back(',');
            }
            out.push_back('\n');
        }
        out.append(inner);
    }
    out.append("]\n");
    out.append(indent);
    out.push_back('}');
}

} // namespace

TerminalEnv TerminalEnv::detect_from_system() {
    TerminalEnv env;
    env.stdout_is_tty = (::isatty(STDOUT_FILENO) != 0);
    env.no_color = env_non_empty("NO_COLOR");
    const char* term = std::getenv("TERM");
    env.dumb_term = (term != nullptr && std::string_view{term} == "dumb");
    env.utf8_locale = locale_supports_utf8();
    return env;
}

bool should_use_color(bool disable_color, const TerminalEnv& env) noexcept {
    return !disable_color && !env.no_color && !env.dumb_term && env.stdout_is_tty;
}

std::string json_quote(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (std::size_t i = 0; i < text.size();) {
        const char raw = text[i];
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
        case '"':
            out.append("\\\"");
            ++i;
            break;
        case '\\':
            out.append("\\\\");
            ++i;
            break;
        case '\b':
            out.append("\\b");
            ++i;
            break;
        case '\f':
            out.append("\\f");
            ++i;
            break;
        case '\n':
            out.append("\\n");
            ++i;
            break;
        case '\r':
            out.append("\\r");
            ++i;
            break;
        case '\t':
            out.append("\\t");
            ++i;
            break;
        default:
            if (ch < 0x20U) {
                out.append(std::format("\\u{:04x}", static_cast<unsigned int>(ch)));
                ++i;
            } else if (ch < 0x80U) {
                out.push_back(raw);
                ++i;
            } else if (const std::size_t mb_len = valid_utf8_multibyte_len(text, i); mb_len > 0) {
                out.append(text.substr(i, mb_len));
                i += mb_len;
            } else {
                out.append("\\ufffd");
                ++i;
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string render_subordinates(
    const OrgChart& chart, NodeIndex manager, const RenderOptions& options) {
    std::string out;

    switch (options.format) {
    case OutputFormat::List: {
        if (options.max_depth && *options.max_depth == 0) {
            break;
        }
        const std::uint32_t base_depth = chart.depth(manager);
        const auto range = chart.subordinates(manager);
        for (NodeIndex u = range.begin_idx; u < range.end_idx;) {
            const std::uint32_t rel = chart.depth(u) - base_depth;
            out.append(chart.name(u));
            out.push_back('\n');
            if (options.max_depth && rel >= *options.max_depth) {
                u = chart.subtree_end(u);
            } else {
                ++u;
            }
        }
        break;
    }
    case OutputFormat::Tree: {
        append_tree_subtree(out, chart, manager, options);
        break;
    }
    case OutputFormat::Json: {
        append_json_subordinate_object(out, chart, manager, options, "");
        out.push_back('\n');
        break;
    }
    }

    return out;
}

std::string render_all(const OrgChart& chart, const RenderOptions& options) {
    std::string out;
    const auto top_roots = chart.roots();

    switch (options.format) {
    case OutputFormat::List: {
        const auto total = static_cast<NodeIndex>(chart.size());
        for (NodeIndex u = 0; u < total;) {
            out.append(chart.name(u));
            out.push_back('\n');
            if (options.max_depth && chart.depth(u) >= *options.max_depth) {
                u = chart.subtree_end(u);
            } else {
                ++u;
            }
        }
        break;
    }
    case OutputFormat::Tree: {
        for (std::size_t i = 0; i < top_roots.size(); ++i) {
            if (i > 0) {
                out.push_back('\n');
            }
            append_tree_subtree(out, chart, top_roots[i], options);
        }
        break;
    }
    case OutputFormat::Json: {
        if (top_roots.empty()) {
            out = "[]\n";
            break;
        }
        out.append("[\n");
        for (std::size_t i = 0; i < top_roots.size(); ++i) {
            append_json_subordinate_object(out, chart, top_roots[i], options, "  ");
            if (i + 1 < top_roots.size()) {
                out.push_back(',');
            }
            out.push_back('\n');
        }
        out.append("]\n");
        break;
    }
    }

    return out;
}

std::string render_chain(
    const OrgChart& chart, NodeIndex employee, const RenderOptions& options) {
    const auto chain = chart.reporting_chain(employee);
    const bool show_ids = chart.has_distinct_ids();
    std::string out;

    if (options.format == OutputFormat::Json) {
        out.append("{\n  \"employee\": ");
        out.append(json_quote(chart.name(employee)));
        if (show_ids) {
            out.append(",\n  \"id\": ");
            out.append(json_quote(chart.id(employee)));
        }
        out.append(",\n  \"chain\": [");
        for (std::size_t i = 0; i < chain.size(); ++i) {
            if (i > 0) {
                out.append(", ");
            }
            out.append(json_quote(chart.name(chain[i])));
        }
        out.push_back(']');
        if (show_ids) {
            out.append(",\n  \"chain_ids\": [");
            for (std::size_t i = 0; i < chain.size(); ++i) {
                if (i > 0) {
                    out.append(", ");
                }
                out.append(json_quote(chart.id(chain[i])));
            }
            out.push_back(']');
        }
        out.append("\n}\n");
        return out;
    }

    constexpr std::string_view kUtf8Arrow = " \xe2\x86\x92 ";
    const std::string_view arrow = options.use_ascii ? " -> " : kUtf8Arrow;
    std::string id_scratch;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (i > 0) {
            append_styled(out, arrow, kDim, options.use_color);
        }
        append_styled(out, chart.name(chain[i]), kBold, options.use_color && i == 0);
        if (show_ids) {
            append_id_badge(out, chart.id(chain[i]), options.use_color, id_scratch);
        }
    }
    out.push_back('\n');
    return out;
}

std::string render_reports_to(
    const OrgChart& chart, NodeIndex employee, NodeIndex manager, const RenderOptions& options) {
    const bool is_sub = chart.reports_to(employee, manager);
    const std::uint32_t levels = is_sub ? (chart.depth(employee) - chart.depth(manager)) : 0U;

    if (options.format == OutputFormat::Json) {
        const bool show_ids = chart.has_distinct_ids();
        std::string json = std::format("{{\"employee\": {}", json_quote(chart.name(employee)));
        if (show_ids) {
            json += std::format(", \"employee_id\": {}", json_quote(chart.id(employee)));
        }
        json += std::format(", \"manager\": {}", json_quote(chart.name(manager)));
        if (show_ids) {
            json += std::format(", \"manager_id\": {}", json_quote(chart.id(manager)));
        }
        json += std::format(
            ", \"reports_to\": {}, \"levels\": {}}}\n", is_sub ? "true" : "false", levels);
        return json;
    }

    if (is_sub) {
        const std::string_view unit = (levels == 1U) ? "level" : "levels";
        return std::format(
            "Yes: {} reports to {} ({} {} down)\n",
            chart.name(employee), chart.name(manager), levels, unit);
    }
    return std::format(
        "No: {} does not report to {}\n", chart.name(employee), chart.name(manager));
}

} // namespace orgchart
