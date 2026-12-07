#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace orgchart {

// Lowercase ASCII characters and collapse surrounding/internal whitespace
// into single spaces for case-insensitive matching.
void append_folded_name(std::string& out, std::string_view text);
[[nodiscard]] std::string fold_name(std::string_view text);

// Decode UTF-8 bytes into Unicode scalar values into `out` (reusing capacity).
// Overlong encodings, UTF-16 surrogates, out-of-range values, and truncated
// sequences map to private sentinel values (>= 0x110000) so malformed bytes
// never collide with valid Latin-1 characters.
void decode_utf8_into(std::string_view text, std::vector<std::uint32_t>& out);

// Reusable scratch buffers for zero-allocation repeated fuzzy distance checks.
struct EditDistanceScratch {
    std::vector<std::uint32_t> candidate_cps;
    std::vector<std::uint32_t> prev2;
    std::vector<std::uint32_t> prev1;
    std::vector<std::uint32_t> curr;
};

// Banded Optimal String Alignment (restricted Damerau-Levenshtein) distance
// over pre-decoded codepoint sequences, with early exit when the distance
// exceeds `max_distance`. Runs in O(min(|a|, |b|) * max(1, max_distance)) time.
[[nodiscard]] std::uint32_t damerau_levenshtein_banded(
    const std::vector<std::uint32_t>& a,
    const std::vector<std::uint32_t>& b,
    std::uint32_t max_distance,
    EditDistanceScratch& scratch);

// Convenience overload accepting UTF-8 string views directly.
[[nodiscard]] std::uint32_t damerau_levenshtein_bounded(
    std::string_view a, std::string_view b, std::uint32_t max_distance);

// Length-adaptive edit distance threshold based on query codepoint count.
[[nodiscard]] std::uint32_t adaptive_edit_threshold(std::size_t query_codepoints) noexcept;

} // namespace orgchart
