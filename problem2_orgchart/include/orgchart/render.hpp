#pragma once

#include "orgchart/org_chart.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace orgchart {

enum class OutputFormat {
    List,
    Tree,
    Json,
};

struct TerminalEnv {
    bool stdout_is_tty = false;
    bool no_color = false;
    bool dumb_term = false;
    bool utf8_locale = true;

    [[nodiscard]] static TerminalEnv detect_from_system();
};

struct RenderOptions {
    OutputFormat format = OutputFormat::List;
    std::optional<std::uint32_t> max_depth = std::nullopt;
    bool use_ascii = false;
    bool use_color = false;
};

[[nodiscard]] bool should_use_color(bool disable_color, const TerminalEnv& env) noexcept;

// Format all subordinates of a single employee (List, Tree, or JSON).
[[nodiscard]] std::string render_subordinates(
    const OrgChart& chart, NodeIndex manager, const RenderOptions& options);

// Format the entire organization (supports multi-root forests).
[[nodiscard]] std::string render_all(const OrgChart& chart, const RenderOptions& options);

// Format the upward reporting chain from `employee` to its top-level root.
[[nodiscard]] std::string render_chain(
    const OrgChart& chart, NodeIndex employee, const RenderOptions& options);

// Format a `reports_to(employee, manager)` query result (text or JSON).
[[nodiscard]] std::string render_reports_to(
    const OrgChart& chart, NodeIndex employee, NodeIndex manager, const RenderOptions& options);

// Escape a string into an RFC 8259 JSON string literal (invalid UTF-8 bytes become \ufffd).
[[nodiscard]] std::string json_quote(std::string_view text);

} // namespace orgchart
