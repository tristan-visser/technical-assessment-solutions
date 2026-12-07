#include "orgchart/cli.hpp"

#include "orgchart/csv.hpp"
#include "orgchart/org_chart.hpp"
#include "orgchart/render.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <istream>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace orgchart {
namespace {

std::expected<std::uint32_t, CliError> parse_uint32(
    std::string_view sv, std::string_view flag_name) {
    if (sv.empty() || sv.front() == '-') {
        return std::unexpected(CliError{
            .exit_code = 2,
            .message = std::format("invalid non-negative integer for {}: '{}'", flag_name, sv),
        });
    }
    std::uint32_t value{};
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return std::unexpected(CliError{
            .exit_code = 2,
            .message = std::format("invalid integer for {}: '{}'", flag_name, sv),
        });
    }
    return value;
}

std::expected<OutputFormat, CliError> parse_format(std::string_view val) {
    if (val == "list") {
        return OutputFormat::List;
    }
    if (val == "tree") {
        return OutputFormat::Tree;
    }
    if (val == "json") {
        return OutputFormat::Json;
    }
    return std::unexpected(CliError{
        .exit_code = 2,
        .message = std::format("unknown format '{}'; expected list, tree, or json", val),
    });
}

// Match either `--flag <next_arg>` or `--flag=<value>` and advance `idx` when consuming next_arg.
std::optional<std::expected<std::string_view, CliError>> match_value_flag(
    std::span<const std::string_view> args, std::size_t& idx, std::string_view long_name,
    std::string_view short_name = {}) {
    const std::string_view arg = args[idx];
    if (arg == long_name || (!short_name.empty() && arg == short_name)) {
        if (idx + 1 >= args.size()) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = std::format("missing value for {}", arg),
            });
        }
        return args[++idx];
    }
    if (arg.starts_with(long_name) && arg.size() > long_name.size() &&
        arg[long_name.size()] == '=') {
        return arg.substr(long_name.size() + 1);
    }
    if (!short_name.empty() && arg.starts_with(short_name) && arg.size() > short_name.size()) {
        return arg.substr(short_name.size());
    }
    return std::nullopt;
}

std::expected<NodeIndex, CliError> resolve_employee(
    const OrgChart& chart, std::string_view query) {
    if (chart.empty()) {
        return std::unexpected(CliError{
            .exit_code = 1,
            .message = "org chart is empty",
        });
    }

    // Check exact ID first so explicit IDs resolve unambiguously even on name collisions.
    if (const auto by_id = chart.find_by_id(query); by_id.has_value()) {
        return *by_id;
    }

    const auto name_matches = chart.find_by_name(query);
    if (name_matches.size() == 1) {
        return name_matches.front();
    }

    if (name_matches.size() > 1) {
        constexpr std::size_t kMaxShown = 5;
        const std::size_t shown = std::min(name_matches.size(), kMaxShown);
        std::string details;
        for (std::size_t i = 0; i < shown; ++i) {
            if (i > 0) {
                details += ", ";
            }
            const NodeIndex idx = name_matches[i];
            const NodeIndex mgr = chart.parent(idx);
            const std::string_view mgr_name = (mgr == kNoNode) ? "none" : chart.name(mgr);
            details += std::format(
                "{} [id={}, manager={}]", chart.name(idx), chart.id(idx), mgr_name);
        }
        if (name_matches.size() > shown) {
            details += std::format(", ... and {} more", name_matches.size() - shown);
        }
        return std::unexpected(CliError{
            .exit_code = 1,
            .message = std::format(
                "employee name '{}' is ambiguous ({} matches): {}. Query by ID to disambiguate.",
                query, name_matches.size(), details),
        });
    }

    const auto suggestions = chart.suggest_names(query, 3);
    if (suggestions.empty()) {
        return std::unexpected(CliError{
            .exit_code = 1,
            .message = std::format("employee '{}' not found", query),
        });
    }

    std::string hint;
    for (std::size_t i = 0; i < suggestions.size(); ++i) {
        if (i > 0) {
            hint += (i + 1 == suggestions.size()) ? " or " : ", ";
        }
        hint += std::format("'{}'", suggestions[i].name);
    }
    return std::unexpected(CliError{
        .exit_code = 1,
        .message = std::format("employee '{}' not found. Did you mean {}?", query, hint),
    });
}

} // namespace

std::string usage_text() {
    return
        "Usage:\n"
        "  orgchart <employee> [options]\n"
        "  orgchart --all [options]\n"
        "  orgchart --chain <employee> [options]\n"
        "  orgchart --reports-to <employee> <manager> [options]\n"
        "\n"
        "Options:\n"
        "  -f, --file <path>          Load hierarchy from CSV ('-' for stdin).\n"
        "                             Defaults to the built-in 5-employee sample.\n"
        "  --format <list|tree|json>  Output format (default: list).\n"
        "  -t, --tree                 Shorthand for --format=tree.\n"
        "  -j, --json                 Shorthand for --format=json.\n"
        "  --depth <n>                Limit subordinate depth (1 = direct reports only).\n"
        "  --ascii                    Use 7-bit ASCII connectors instead of Unicode.\n"
        "  --no-color                 Disable ANSI color output.\n"
        "  -h, --help                 Show this help message.\n"
        "\n"
        "Examples:\n"
        "  orgchart Harry\n"
        "  orgchart Harry --tree\n"
        "  orgchart --chain Alfonse\n"
        "  orgchart -f data/company.csv --all --tree\n";
}

std::expected<CliOptions, CliError> parse_cli_args(std::span<const std::string_view> args) {
    CliOptions opts;
    bool mode_explicit = false;
    bool end_of_flags = false;
    std::optional<std::string_view> explicit_chain_arg;
    std::vector<std::string_view> positionals;

    auto set_mode = [&](CommandMode next) -> std::expected<void, CliError> {
        if (mode_explicit && opts.mode != next) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = "conflicting command flags specified",
            });
        }
        opts.mode = next;
        mode_explicit = true;
        return {};
    };

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];

        if (end_of_flags) {
            positionals.push_back(arg);
            continue;
        }
        if (arg == "--") {
            end_of_flags = true;
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            opts.mode = CommandMode::Help;
            return opts;
        }
        if (arg == "-t" || arg == "--tree") {
            opts.format = OutputFormat::Tree;
            continue;
        }
        if (arg == "-j" || arg == "--json") {
            opts.format = OutputFormat::Json;
            continue;
        }
        if (arg == "--ascii") {
            opts.force_ascii = true;
            continue;
        }
        if (arg == "--no-color") {
            opts.no_color = true;
            continue;
        }
        if (arg == "--all") {
            if (auto r = set_mode(CommandMode::All); !r) {
                return std::unexpected(r.error());
            }
            continue;
        }
        if (arg == "--chain") {
            if (auto r = set_mode(CommandMode::Chain); !r) {
                return std::unexpected(r.error());
            }
            continue;
        }
        if (arg.starts_with("--chain=")) {
            if (auto r = set_mode(CommandMode::Chain); !r) {
                return std::unexpected(r.error());
            }
            if (explicit_chain_arg.has_value()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = "duplicate --chain argument specified",
                });
            }
            const std::string_view val = arg.substr(8);
            if (val.empty()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = "missing value for --chain",
                });
            }
            explicit_chain_arg = val;
            continue;
        }
        if (arg == "--reports-to") {
            if (auto r = set_mode(CommandMode::ReportsTo); !r) {
                return std::unexpected(r.error());
            }
            continue;
        }
        if (auto file_val = match_value_flag(args, i, "--file", "-f")) {
            if (!*file_val) {
                return std::unexpected(file_val->error());
            }
            if ((*file_val)->empty()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = "missing value for --file",
                });
            }
            opts.csv_path = std::string(**file_val);
            continue;
        }
        if (auto fmt_val = match_value_flag(args, i, "--format")) {
            if (!*fmt_val) {
                return std::unexpected(fmt_val->error());
            }
            auto fmt = parse_format(**fmt_val);
            if (!fmt) {
                return std::unexpected(fmt.error());
            }
            opts.format = *fmt;
            continue;
        }
        if (auto depth_val = match_value_flag(args, i, "--depth")) {
            if (!*depth_val) {
                return std::unexpected(depth_val->error());
            }
            auto d = parse_uint32(**depth_val, "--depth");
            if (!d) {
                return std::unexpected(d.error());
            }
            opts.max_depth = *d;
            continue;
        }
        if (arg.starts_with('-') && arg != "-") {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = std::format("unknown option '{}' (try --help)", arg),
            });
        }
        positionals.push_back(arg);
    }

    const bool supports_tree_and_depth =
        (opts.mode == CommandMode::Subordinates || opts.mode == CommandMode::All);
    if (!supports_tree_and_depth && opts.max_depth.has_value()) {
        return std::unexpected(CliError{
            .exit_code = 2,
            .message = "option --depth is only supported when listing subordinates or --all",
        });
    }
    if (!supports_tree_and_depth && opts.format == OutputFormat::Tree) {
        return std::unexpected(CliError{
            .exit_code = 2,
            .message = "tree format is only supported when listing subordinates or --all",
        });
    }

    switch (opts.mode) {
    case CommandMode::Subordinates: {
        if (positionals.empty()) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = "missing employee name (try 'orgchart Harry' or 'orgchart --help')",
            });
        }
        if (positionals.size() > 1) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = std::format(
                    "unexpected extra argument '{}' (quote names containing spaces)",
                    positionals[1]),
            });
        }
        if (positionals.front().empty()) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = "employee name cannot be empty",
            });
        }
        opts.employee = std::string(positionals.front());
        break;
    }
    case CommandMode::All: {
        if (!positionals.empty()) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = std::format("unexpected positional argument '{}'", positionals.front()),
            });
        }
        break;
    }
    case CommandMode::Chain: {
        if (explicit_chain_arg.has_value()) {
            if (!positionals.empty()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = std::format(
                        "unexpected extra argument '{}' (quote names containing spaces)",
                        positionals.front()),
                });
            }
            opts.employee = std::string(*explicit_chain_arg);
        } else {
            if (positionals.empty()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = "missing employee name for --chain",
                });
            }
            if (positionals.size() > 1) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = std::format(
                        "unexpected extra argument '{}' (quote names containing spaces)",
                        positionals[1]),
                });
            }
            if (positionals.front().empty()) {
                return std::unexpected(CliError{
                    .exit_code = 2,
                    .message = "employee name cannot be empty",
                });
            }
            opts.employee = std::string(positionals.front());
        }
        break;
    }
    case CommandMode::ReportsTo: {
        if (positionals.size() < 2) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = "--reports-to requires two employee arguments",
            });
        }
        if (positionals.size() > 2) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = std::format(
                    "unexpected extra argument '{}' (quote names containing spaces)",
                    positionals[2]),
            });
        }
        if (positionals[0].empty() || positionals[1].empty()) {
            return std::unexpected(CliError{
                .exit_code = 2,
                .message = "employee name cannot be empty",
            });
        }
        opts.employee = std::string(positionals[0]);
        opts.second_employee = std::string(positionals[1]);
        break;
    }
    case CommandMode::Help:
        break;
    }

    return opts;
}

int run_cli(
    std::span<const std::string_view> args,
    std::istream& in,
    std::ostream& out,
    std::ostream& err,
    const TerminalEnv& env) {
    auto parsed = parse_cli_args(args);
    if (!parsed) {
        err << "error: " << parsed.error().message << '\n';
        return parsed.error().exit_code;
    }

    const CliOptions& opts = *parsed;
    if (opts.mode == CommandMode::Help) {
        out << usage_text();
        return 0;
    }

    OrgChart chart;
    if (!opts.csv_path) {
        chart = OrgChart::default_sample();
    } else {
        auto loaded = (*opts.csv_path == "-") ? load_csv_stream(in)
                                              : load_csv_file(*opts.csv_path);
        if (!loaded) {
            err << "error: " << loaded.error().message << '\n';
            return 1;
        }
        chart = std::move(*loaded);
    }

    const RenderOptions render_opts{
        .format = opts.format,
        .max_depth = opts.max_depth,
        .use_ascii = opts.force_ascii.value_or(!env.utf8_locale),
        .use_color = should_use_color(opts.no_color, env),
    };

    switch (opts.mode) {
    case CommandMode::Subordinates: {
        auto node = resolve_employee(chart, opts.employee);
        if (!node) {
            err << "error: " << node.error().message << '\n';
            return node.error().exit_code;
        }
        out << render_subordinates(chart, *node, render_opts);
        return 0;
    }
    case CommandMode::All: {
        out << render_all(chart, render_opts);
        return 0;
    }
    case CommandMode::Chain: {
        auto node = resolve_employee(chart, opts.employee);
        if (!node) {
            err << "error: " << node.error().message << '\n';
            return node.error().exit_code;
        }
        out << render_chain(chart, *node, render_opts);
        return 0;
    }
    case CommandMode::ReportsTo: {
        auto emp = resolve_employee(chart, opts.employee);
        if (!emp) {
            err << "error: " << emp.error().message << '\n';
            return emp.error().exit_code;
        }
        auto mgr = resolve_employee(chart, opts.second_employee);
        if (!mgr) {
            err << "error: " << mgr.error().message << '\n';
            return mgr.error().exit_code;
        }
        out << render_reports_to(chart, *emp, *mgr, render_opts);
        return 0;
    }
    case CommandMode::Help:
        return 0;
    }
    return 0;
}

} // namespace orgchart
