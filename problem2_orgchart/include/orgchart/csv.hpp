#pragma once

#include "orgchart/org_chart.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>

namespace orgchart {

struct CsvError {
    std::size_t line = 0;
    std::string message;
};

// Parse an employee hierarchy from CSV text.
// Supports both 2-column ("employee,manager") and 3-column ("id,name,manager_id")
// layouts, optional headers, '#' comment lines, RFC-4180-style single-line quoted
// fields, LF/CRLF/CR line endings, and UTF-8 BOM.
[[nodiscard]] std::expected<OrgChart, CsvError> load_csv_string(std::string_view content);

[[nodiscard]] std::expected<OrgChart, CsvError> load_csv_stream(std::istream& input);

[[nodiscard]] std::expected<OrgChart, CsvError> load_csv_file(const std::filesystem::path& path);

} // namespace orgchart
