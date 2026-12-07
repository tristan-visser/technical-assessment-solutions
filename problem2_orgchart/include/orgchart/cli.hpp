#pragma once

#include "orgchart/render.hpp"

#include <cstdint>
#include <expected>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace orgchart {

enum class CommandMode {
    Subordinates,
    All,
    Chain,
    ReportsTo,
    Help,
};

struct CliOptions {
    CommandMode mode = CommandMode::Subordinates;
    std::string employee;
    std::string second_employee;
    std::optional<std::string> csv_path;
    OutputFormat format = OutputFormat::List;
    bool no_color = false;
    std::optional<std::uint32_t> max_depth;
    std::optional<bool> force_ascii;
};

struct CliError {
    int exit_code = 1;
    std::string message;
};

[[nodiscard]] std::expected<CliOptions, CliError> parse_cli_args(
    std::span<const std::string_view> args);

[[nodiscard]] std::string usage_text();

// Execute the CLI with explicit I/O streams and terminal capabilities for testability.
[[nodiscard]] int run_cli(
    std::span<const std::string_view> args,
    std::istream& in,
    std::ostream& out,
    std::ostream& err,
    const TerminalEnv& env);

} // namespace orgchart
