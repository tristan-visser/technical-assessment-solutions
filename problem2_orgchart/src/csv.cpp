#include "orgchart/csv.hpp"

#include "orgchart/fuzzy.hpp"

#include <cstddef>
#include <expected>
#include <format>
#include <fstream>
#include <istream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace orgchart {
namespace {

std::string_view trim_spaces(std::string_view sv) noexcept {
    constexpr std::string_view kSpace = " \t\r\f\v";
    const std::size_t first = sv.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = sv.find_last_not_of(kSpace);
    return sv.substr(first, last - first + 1);
}

std::expected<std::vector<std::string>, std::string> parse_csv_row(std::string_view line) {
    std::vector<std::string> fields;
    std::size_t i = 0;
    const std::size_t n = line.size();

    while (true) {
        while (i < n && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }

        std::string field;
        if (i < n && line[i] == '"') {
            ++i;
            bool closed = false;
            while (i < n) {
                if (line[i] == '"') {
                    if (i + 1 < n && line[i + 1] == '"') {
                        field.push_back('"');
                        i += 2;
                    } else {
                        ++i;
                        closed = true;
                        break;
                    }
                } else {
                    field.push_back(line[i]);
                    ++i;
                }
            }
            if (!closed) {
                return std::unexpected("unterminated quoted field");
            }
            while (i < n && (line[i] == ' ' || line[i] == '\t')) {
                ++i;
            }
            if (i < n && line[i] != ',') {
                return std::unexpected("unexpected characters after closing quote");
            }
        } else {
            const std::size_t start = i;
            while (i < n && line[i] != ',') {
                if (line[i] == '"') {
                    return std::unexpected("unexpected quote inside unquoted field");
                }
                ++i;
            }
            field = std::string(trim_spaces(line.substr(start, i - start)));
        }

        fields.push_back(std::move(field));
        if (i < n && line[i] == ',') {
            ++i;
            continue;
        }
        break;
    }

    return fields;
}

bool is_two_col_header(const std::vector<std::string>& cols) {
    if (cols.size() != 2) {
        return false;
    }
    const std::string c0 = fold_name(cols[0]);
    const std::string c1 = fold_name(cols[1]);
    const bool first_ok = (c0 == "employee" || c0 == "name" || c0 == "employee_name" ||
                           c0 == "full_name");
    const bool second_ok = (c1 == "manager" || c1 == "line_manager" || c1 == "line manager" ||
                            c1 == "manager_name" || c1 == "reports_to" || c1 == "supervisor");
    return first_ok && second_ok;
}

bool is_three_col_header(const std::vector<std::string>& cols) {
    if (cols.size() != 3) {
        return false;
    }
    const std::string c0 = fold_name(cols[0]);
    const std::string c1 = fold_name(cols[1]);
    const std::string c2 = fold_name(cols[2]);
    const bool first_ok = (c0 == "id" || c0 == "employee_id" || c0 == "emp_id");
    const bool second_ok = (c1 == "name" || c1 == "employee" || c1 == "employee_name" ||
                            c1 == "full_name");
    const bool third_ok = (c2 == "manager_id" || c2 == "line_manager_id" || c2 == "manager" ||
                           c2 == "reports_to" || c2 == "supervisor_id");
    return first_ok && second_ok && third_ok;
}

} // namespace

std::expected<OrgChart, CsvError> load_csv_string(std::string_view content) {
    // Strip UTF-8 BOM if present.
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEFU &&
        static_cast<unsigned char>(content[1]) == 0xBBU &&
        static_cast<unsigned char>(content[2]) == 0xBFU) {
        content.remove_prefix(3);
    }

    OrgChart::Builder builder;
    std::size_t expected_cols = 0;
    bool seen_first_row = false;
    std::size_t line_num = 0;
    std::size_t pos = 0;

    while (pos < content.size()) {
        // Support LF, CRLF, and bare CR line endings.
        const std::size_t eol = content.find_first_of("\r\n", pos);
        std::string_view raw_line;
        if (eol == std::string_view::npos) {
            raw_line = content.substr(pos);
            pos = content.size();
        } else {
            raw_line = content.substr(pos, eol - pos);
            if (content[eol] == '\r' && eol + 1 < content.size() && content[eol + 1] == '\n') {
                pos = eol + 2;
            } else {
                pos = eol + 1;
            }
        }
        ++line_num;

        const std::string_view trimmed = trim_spaces(raw_line);
        if (trimmed.empty() || trimmed.starts_with('#')) {
            continue;
        }

        auto parsed = parse_csv_row(raw_line);
        if (!parsed) {
            return std::unexpected(CsvError{
                .line = line_num,
                .message = std::format("line {}: {}", line_num, parsed.error()),
            });
        }

        const auto& cols = *parsed;
        if (!seen_first_row) {
            seen_first_row = true;
            if (is_two_col_header(cols)) {
                expected_cols = 2;
                continue;
            }
            if (is_three_col_header(cols)) {
                expected_cols = 3;
                continue;
            }
            if (cols.size() != 2 && cols.size() != 3) {
                return std::unexpected(CsvError{
                    .line = line_num,
                    .message = std::format(
                        "line {}: expected 2 columns (employee,manager) or 3 columns "
                        "(id,name,manager_id), found {}",
                        line_num, cols.size()),
                });
            }
            expected_cols = cols.size();
        } else if (cols.size() != expected_cols) {
            return std::unexpected(CsvError{
                .line = line_num,
                .message = std::format(
                    "line {}: expected {} columns, found {}", line_num, expected_cols, cols.size()),
            });
        }

        if (expected_cols == 2) {
            builder.add(cols[0], cols[1], line_num);
        } else {
            builder.add_with_id(cols[0], cols[1], cols[2], line_num);
        }
    }

    auto chart = builder.build();
    if (!chart) {
        const std::size_t err_line = chart.error().source_line;
        return std::unexpected(CsvError{
            .line = err_line,
            .message = err_line > 0
                           ? std::format("line {}: {}", err_line, chart.error().message)
                           : chart.error().message,
        });
    }
    return std::move(*chart);
}

std::expected<OrgChart, CsvError> load_csv_stream(std::istream& input) {
    std::string content;
    char chunk[16384];
    while (input.read(chunk, static_cast<std::streamsize>(sizeof(chunk))) || input.gcount() > 0) {
        content.append(chunk, static_cast<std::size_t>(input.gcount()));
        if (input.eof()) {
            break;
        }
    }
    if (input.bad() || (!input.eof() && input.fail())) {
        return std::unexpected(CsvError{
            .line = 0,
            .message = "I/O error while reading CSV stream",
        });
    }
    return load_csv_string(content);
}

std::expected<OrgChart, CsvError> load_csv_file(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        return std::unexpected(CsvError{
            .line = 0,
            .message = std::format("cannot read directory '{}' as a CSV file", path.string()),
        });
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected(CsvError{
            .line = 0,
            .message = std::format("unable to open file '{}'", path.string()),
        });
    }
    return load_csv_stream(file);
}

} // namespace orgchart
