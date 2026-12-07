#include "orgchart/fuzzy.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace orgchart {
namespace {

constexpr std::uint32_t kMalformedByteBase = 0x110000U;

bool is_ascii_space(unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' || ch == '\v';
}

bool is_continuation(unsigned char b) noexcept {
    return (b & 0xC0U) == 0x80U;
}

} // namespace

void decode_utf8_into(std::string_view text, std::vector<std::uint32_t>& out) {
    out.clear();
    out.reserve(text.size());

    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        if (b0 < 0x80U) {
            out.push_back(b0);
            ++i;
            continue;
        }
        // Reject overlong 2-byte lead bytes (0xC0, 0xC1).
        if (b0 >= 0xC2U && b0 <= 0xDFU && i + 1 < n) {
            const auto b1 = static_cast<unsigned char>(text[i + 1]);
            if (is_continuation(b1)) {
                out.push_back(((b0 & 0x1FU) << 6U) | (b1 & 0x3FU));
                i += 2;
                continue;
            }
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2 < n) {
            const auto b1 = static_cast<unsigned char>(text[i + 1]);
            const auto b2 = static_cast<unsigned char>(text[i + 2]);
            if (is_continuation(b1) && is_continuation(b2)) {
                const std::uint32_t cp =
                    ((b0 & 0x0FU) << 12U) | ((b1 & 0x3FU) << 6U) | (b2 & 0x3FU);
                // Reject overlong encodings (< 0x800) and UTF-16 surrogates.
                if (cp >= 0x800U && !(cp >= 0xD800U && cp <= 0xDFFFU)) {
                    out.push_back(cp);
                    i += 3;
                    continue;
                }
            }
        } else if (b0 >= 0xF0U && b0 <= 0xF4U && i + 3 < n) {
            const auto b1 = static_cast<unsigned char>(text[i + 1]);
            const auto b2 = static_cast<unsigned char>(text[i + 2]);
            const auto b3 = static_cast<unsigned char>(text[i + 3]);
            if (is_continuation(b1) && is_continuation(b2) && is_continuation(b3)) {
                const std::uint32_t cp =
                    ((b0 & 0x07U) << 18U) | ((b1 & 0x3FU) << 12U) | ((b2 & 0x3FU) << 6U) |
                    (b3 & 0x3FU);
                if (cp >= 0x10000U && cp <= 0x10FFFFU) {
                    out.push_back(cp);
                    i += 4;
                    continue;
                }
            }
        }
        out.push_back(kMalformedByteBase + b0);
        ++i;
    }
}

void append_folded_name(std::string& out, std::string_view text) {
    const std::size_t start_len = out.size();
    bool pending_space = false;
    for (const char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        if (is_ascii_space(ch)) {
            if (out.size() > start_len) {
                pending_space = true;
            }
            continue;
        }
        if (pending_space) {
            out.push_back(' ');
            pending_space = false;
        }
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch + ('a' - 'A')));
        } else {
            out.push_back(raw);
        }
    }
}

std::string fold_name(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    append_folded_name(out, text);
    return out;
}

std::uint32_t damerau_levenshtein_banded(
    const std::vector<std::uint32_t>& sa,
    const std::vector<std::uint32_t>& sb,
    std::uint32_t max_distance,
    EditDistanceScratch& scratch) {
    const auto cap = max_distance == std::numeric_limits<std::uint32_t>::max()
                         ? max_distance
                         : max_distance + 1U;

    const std::size_t n = sa.size();
    const std::size_t m = sb.size();

    if (n == 0) {
        return m <= max_distance ? static_cast<std::uint32_t>(m) : cap;
    }
    if (m == 0) {
        return n <= max_distance ? static_cast<std::uint32_t>(n) : cap;
    }

    const std::size_t len_diff = (n > m) ? (n - m) : (m - n);
    if (len_diff > max_distance) {
        return cap;
    }
    if (max_distance == 0) {
        return (sa == sb) ? 0U : cap;
    }

    const std::size_t band = std::min(static_cast<std::size_t>(max_distance), std::max(n, m));
    auto& prev2 = scratch.prev2;
    auto& prev1 = scratch.prev1;
    auto& curr = scratch.curr;

    prev2.assign(m + 1, cap);
    prev1.assign(m + 1, cap);
    curr.assign(m + 1, cap);

    const std::size_t init_limit = std::min(m, band);
    for (std::size_t j = 0; j <= init_limit; ++j) {
        prev1[j] = static_cast<std::uint32_t>(j);
    }

    for (std::size_t i = 1; i <= n; ++i) {
        const std::size_t j_lo = (i > band) ? (i - band) : 1;
        const std::size_t j_hi = std::min(m, i + band);

        // Reset cells just outside the active diagonal band so stale values
        // from two rows earlier cannot leak into del/ins/trans lookups.
        if (j_lo > 1) {
            curr[j_lo - 1] = cap;
        }
        curr[0] = (i <= band) ? static_cast<std::uint32_t>(i) : cap;
        if (j_hi < m) {
            curr[j_hi + 1] = cap;
        }

        std::uint32_t row_min = curr[0];

        for (std::size_t j = j_lo; j <= j_hi; ++j) {
            const std::uint32_t cost = (sa[i - 1] == sb[j - 1]) ? 0U : 1U;
            const std::uint32_t del = prev1[j] < cap ? prev1[j] + 1U : cap;
            const std::uint32_t ins = curr[j - 1] < cap ? curr[j - 1] + 1U : cap;
            const std::uint32_t sub = prev1[j - 1] < cap ? prev1[j - 1] + cost : cap;

            std::uint32_t best = std::min({del, ins, sub});

            if (i > 1 && j > 1 && sa[i - 1] == sb[j - 2] && sa[i - 2] == sb[j - 1]) {
                const std::uint32_t trans = prev2[j - 2] < cap ? prev2[j - 2] + 1U : cap;
                best = std::min(best, trans);
            }

            curr[j] = std::min(best, cap);
            row_min = std::min(row_min, curr[j]);
        }

        if (row_min > max_distance) {
            return cap;
        }

        std::swap(prev2, prev1);
        std::swap(prev1, curr);
    }

    return prev1[m];
}

std::uint32_t damerau_levenshtein_bounded(
    std::string_view a, std::string_view b, std::uint32_t max_distance) {
    std::vector<std::uint32_t> sa;
    EditDistanceScratch scratch;
    decode_utf8_into(a, sa);
    decode_utf8_into(b, scratch.candidate_cps);
    return damerau_levenshtein_banded(sa, scratch.candidate_cps, max_distance, scratch);
}

std::uint32_t adaptive_edit_threshold(std::size_t query_codepoints) noexcept {
    if (query_codepoints <= 2) {
        return 0;
    }
    if (query_codepoints <= 5) {
        return 1;
    }
    if (query_codepoints <= 9) {
        return 2;
    }
    return 3;
}

} // namespace orgchart
