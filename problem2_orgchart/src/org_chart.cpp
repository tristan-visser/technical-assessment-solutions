#include "orgchart/org_chart.hpp"

#include "orgchart/fuzzy.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace orgchart {
namespace {

std::string_view trim_ascii(std::string_view sv) noexcept {
    constexpr std::string_view kSpace = " \t\r\n\f\v";
    const std::size_t first = sv.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = sv.find_last_not_of(kSpace);
    return sv.substr(first, last - first + 1);
}

std::string format_record_label(const EmployeeRecord& rec) {
    if (rec.id == rec.name) {
        return rec.name;
    }
    return std::format("{} ({})", rec.name, rec.id);
}

std::string format_cycle(const std::vector<std::string>& cycle) {
    std::string out;
    for (std::size_t i = 0; i < cycle.size(); ++i) {
        if (i > 0) {
            out += " -> ";
        }
        out += cycle[i];
    }
    return out;
}

bool is_pure_ascii(std::string_view sv) noexcept {
    for (const char ch : sv) {
        if (static_cast<unsigned char>(ch) >= 0x80U) {
            return false;
        }
    }
    return true;
}

} // namespace

OrgChart::Builder& OrgChart::Builder::add(
    std::string_view name, std::string_view manager_name, std::size_t source_line) {
    return add_with_id(name, name, manager_name, source_line);
}

OrgChart::Builder& OrgChart::Builder::add_with_id(
    std::string_view id,
    std::string_view name,
    std::string_view manager_id,
    std::size_t source_line) {
    records_.push_back(EmployeeRecord{
        .id = std::string(trim_ascii(id)),
        .name = std::string(trim_ascii(name)),
        .manager_id = std::string(trim_ascii(manager_id)),
        .source_line = source_line,
    });
    return *this;
}

OrgChart::Builder& OrgChart::Builder::reserve(std::size_t count) {
    records_.reserve(count);
    return *this;
}

std::expected<OrgChart, BuildError> OrgChart::Builder::build() const {
    const std::size_t n = records_.size();
    if (n == 0) {
        return OrgChart{};
    }
    if (n >= static_cast<std::size_t>(kNoNode)) {
        return std::unexpected(BuildError{
            .kind = BuildErrorKind::CapacityExceeded,
            .message = "employee count exceeds 32-bit node index capacity",
        });
    }

    // Pass 1: validate records and assign temporary dense raw indices.
    std::unordered_map<std::string_view, NodeIndex> id_to_raw;
    id_to_raw.reserve(n);

    constexpr std::size_t kMaxArenaBytes = std::numeric_limits<std::uint32_t>::max();
    std::size_t total_name_bytes = 0;
    std::size_t total_id_bytes = 0;
    bool has_distinct_ids = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = records_[i];
        if (rec.id.empty()) {
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::EmptyEmployeeId,
                .message = std::format("record #{} has an empty employee ID", i + 1),
                .source_line = rec.source_line,
            });
        }
        if (rec.name.empty()) {
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::EmptyEmployeeName,
                .message = std::format("employee '{}' has an empty display name", rec.id),
                .source_line = rec.source_line,
            });
        }
        if (rec.manager_id == rec.id) {
            const std::string label = format_record_label(rec);
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::SelfManagement,
                .message = std::format("employee '{}' cannot be their own line manager", label),
                .source_line = rec.source_line,
                .cycle_path = {label, label},
            });
        }
        const auto [it, inserted] = id_to_raw.emplace(rec.id, static_cast<NodeIndex>(i));
        if (!inserted) {
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::DuplicateEmployeeId,
                .message = std::format("duplicate employee entry '{}'", rec.id),
                .source_line = rec.source_line,
            });
        }
        if (rec.name.size() > kMaxArenaBytes - total_name_bytes ||
            rec.id.size() > kMaxArenaBytes - total_id_bytes) {
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::CapacityExceeded,
                .message = "total string arena size exceeds 4 GiB limit",
                .source_line = rec.source_line,
            });
        }
        total_name_bytes += rec.name.size();
        total_id_bytes += rec.id.size();
        if (rec.id != rec.name) {
            has_distinct_ids = true;
        }
    }

    // Pass 2: resolve parent links and compute direct-report degrees for CSR.
    std::vector<NodeIndex> raw_parent(n, kNoNode);
    std::vector<NodeIndex> degree(n, 0);
    std::vector<NodeIndex> roots;

    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = records_[i];
        if (rec.manager_id.empty()) {
            roots.push_back(static_cast<NodeIndex>(i));
            continue;
        }
        const auto it = id_to_raw.find(rec.manager_id);
        if (it == id_to_raw.end()) {
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::UnknownManager,
                .message = std::format(
                    "employee '{}' references unknown line manager '{}'",
                    format_record_label(rec), rec.manager_id),
                .source_line = rec.source_line,
            });
        }
        raw_parent[i] = it->second;
        ++degree[it->second];
    }

    // Pass 3: iterative O(N) cycle detection over the upward functional graph.
    // Every node has at most one parent, so walking upward with 3-state coloring
    // (0 = unvisited, 1 = active path, 2 = verified acyclic) catches all cycles,
    // including disconnected components with no root.
    std::vector<std::uint8_t> color(n, 0);
    std::vector<NodeIndex> walk_stack;

    for (std::size_t start = 0; start < n; ++start) {
        if (color[start] != 0) {
            continue;
        }
        walk_stack.clear();
        NodeIndex cur = static_cast<NodeIndex>(start);
        while (cur != kNoNode && color[cur] == 0) {
            color[cur] = 1;
            walk_stack.push_back(cur);
            cur = raw_parent[cur];
        }
        if (cur != kNoNode && color[cur] == 1) {
            const auto cycle_begin = std::find(walk_stack.begin(), walk_stack.end(), cur);
            std::vector<std::string> cycle_names;
            cycle_names.reserve(static_cast<std::size_t>(walk_stack.end() - cycle_begin) + 1);
            for (auto it = cycle_begin; it != walk_stack.end(); ++it) {
                cycle_names.push_back(format_record_label(records_[*it]));
            }
            cycle_names.push_back(format_record_label(records_[cur]));
            return std::unexpected(BuildError{
                .kind = BuildErrorKind::CycleDetected,
                .message = std::format("reporting cycle detected: {}", format_cycle(cycle_names)),
                .source_line = records_[cur].source_line,
                .cycle_path = std::move(cycle_names),
            });
        }
        for (const NodeIndex visited : walk_stack) {
            color[visited] = 2;
        }
    }

    // Pass 4: assemble temporary CSR adjacency arrays preserving input order.
    std::vector<NodeIndex> offsets(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        offsets[i + 1] = offsets[i] + degree[i];
    }
    std::vector<NodeIndex> children(offsets[n]);
    std::vector<NodeIndex> cursor = offsets;
    for (std::size_t i = 0; i < n; ++i) {
        if (raw_parent[i] != kNoNode) {
            children[cursor[raw_parent[i]]++] = static_cast<NodeIndex>(i);
        }
    }

    // Pass 5: iterative DFS Euler tour flattening into DFS pre-order SoA arrays.
    OrgChart chart;
    chart.has_distinct_ids_ = has_distinct_ids;
    chart.parent_dfs_.assign(n, kNoNode);
    chart.subtree_end_.assign(n, 0);
    chart.depth_.assign(n, 0);
    chart.direct_reports_.assign(n, 0);
    chart.name_arena_.reserve(total_name_bytes);
    chart.name_slices_.resize(n);
    if (has_distinct_ids) {
        chart.id_arena_.reserve(total_id_bytes);
        chart.id_slices_.resize(n);
    }

    struct Frame {
        NodeIndex raw;
        NodeIndex ref; // parent DFS index on entry; own DFS index on exit
        bool exiting;
    };
    std::vector<Frame> stack;
    stack.reserve(n);

    // Push roots in reverse so popping visits them in original input order.
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        stack.push_back(Frame{.raw = *it, .ref = kNoNode, .exiting = false});
    }

    NodeIndex timer = 0;
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();

        if (frame.exiting) {
            chart.subtree_end_[frame.ref] = timer;
            continue;
        }

        const NodeIndex d = timer++;
        const NodeIndex raw = frame.raw;
        const NodeIndex p_dfs = frame.ref;

        chart.parent_dfs_[d] = p_dfs;
        chart.depth_[d] = (p_dfs == kNoNode) ? 0U : (chart.depth_[p_dfs] + 1U);
        chart.direct_reports_[d] = offsets[raw + 1] - offsets[raw];

        const auto& rec = records_[raw];
        chart.name_slices_[d] = StringSlice{
            .offset = static_cast<std::uint32_t>(chart.name_arena_.size()),
            .length = static_cast<std::uint32_t>(rec.name.size()),
        };
        chart.name_arena_.append(rec.name);

        if (has_distinct_ids) {
            chart.id_slices_[d] = StringSlice{
                .offset = static_cast<std::uint32_t>(chart.id_arena_.size()),
                .length = static_cast<std::uint32_t>(rec.id.size()),
            };
            chart.id_arena_.append(rec.id);
        }

        stack.push_back(Frame{.raw = raw, .ref = d, .exiting = true});

        // Push children in reverse so sibling order matches input order.
        const NodeIndex child_begin = offsets[raw];
        const NodeIndex child_end = offsets[raw + 1];
        for (NodeIndex edge = child_end; edge > child_begin; --edge) {
            stack.push_back(Frame{.raw = children[edge - 1], .ref = d, .exiting = false});
        }
    }

    // Pass 6: build sorted case-folded name index (and exact ID index when needed).
    chart.folded_name_arena_.reserve(total_name_bytes);
    chart.name_index_.reserve(n);
    if (has_distinct_ids) {
        chart.id_index_.reserve(n);
    }

    for (NodeIndex d = 0; d < static_cast<NodeIndex>(n); ++d) {
        const auto start_offset = static_cast<std::uint32_t>(chart.folded_name_arena_.size());
        append_folded_name(chart.folded_name_arena_, chart.name(d));
        const StringSlice folded_slice{
            .offset = start_offset,
            .length = static_cast<std::uint32_t>(chart.folded_name_arena_.size()) - start_offset,
        };
        chart.name_index_.push_back(SortedKey{.key = folded_slice, .node = d});
        if (has_distinct_ids) {
            chart.id_index_.push_back(SortedKey{.key = chart.id_slices_[d], .node = d});
        }
    }

    std::sort(
        chart.name_index_.begin(), chart.name_index_.end(),
        [&chart](const SortedKey& lhs, const SortedKey& rhs) {
            const std::string_view lk = chart.slice_view(chart.folded_name_arena_, lhs.key);
            const std::string_view rk = chart.slice_view(chart.folded_name_arena_, rhs.key);
            return std::tie(lk, lhs.node) < std::tie(rk, rhs.node);
        });

    if (has_distinct_ids) {
        std::sort(
            chart.id_index_.begin(), chart.id_index_.end(),
            [&chart](const SortedKey& lhs, const SortedKey& rhs) {
                const std::string_view lk = chart.slice_view(chart.id_arena_, lhs.key);
                const std::string_view rk = chart.slice_view(chart.id_arena_, rhs.key);
                return std::tie(lk, lhs.node) < std::tie(rk, rhs.node);
            });
    }

    return chart;
}

OrgChart OrgChart::default_sample() {
    Builder builder;
    builder.reserve(5);
    builder.add("Joe")
        .add("Harry", "Joe")
        .add("Chang", "Harry")
        .add("Mary", "Harry")
        .add("Alfonse", "Mary");
    auto result = builder.build();
    return std::move(*result);
}

std::string_view OrgChart::name(NodeIndex node) const noexcept {
    assert(node < size());
    return slice_view(name_arena_, name_slices_[node]);
}

std::string_view OrgChart::id(NodeIndex node) const noexcept {
    assert(node < size());
    if (!has_distinct_ids_) {
        return name(node);
    }
    return slice_view(id_arena_, id_slices_[node]);
}

std::vector<NodeIndex> OrgChart::direct_reports(NodeIndex node) const {
    assert(node < size());
    std::vector<NodeIndex> out;
    out.reserve(direct_reports_[node]);
    const NodeIndex end = subtree_end_[node];
    // Jumping by subtree_end_[child] skips each child's entire subtree in O(1).
    for (NodeIndex child = node + 1U; child < end; child = subtree_end_[child]) {
        out.push_back(child);
    }
    return out;
}

std::vector<NodeIndex> OrgChart::roots() const {
    std::vector<NodeIndex> out;
    const auto n = static_cast<NodeIndex>(size());
    for (NodeIndex root = 0; root < n; root = subtree_end_[root]) {
        out.push_back(root);
    }
    return out;
}

std::vector<NodeIndex> OrgChart::reporting_chain(NodeIndex node) const {
    assert(node < size());
    std::vector<NodeIndex> chain;
    chain.reserve(depth_[node] + 1U);
    for (NodeIndex cur = node; cur != kNoNode; cur = parent_dfs_[cur]) {
        chain.push_back(cur);
    }
    return chain;
}

std::optional<NodeIndex> OrgChart::lowest_common_manager(NodeIndex a, NodeIndex b) const noexcept {
    assert(a < size() && b < size());
    while (depth_[a] > depth_[b]) {
        a = parent_dfs_[a];
    }
    while (depth_[b] > depth_[a]) {
        b = parent_dfs_[b];
    }
    while (a != b) {
        a = parent_dfs_[a];
        b = parent_dfs_[b];
        if (a == kNoNode || b == kNoNode) {
            return std::nullopt;
        }
    }
    return a;
}

std::vector<NodeIndex> OrgChart::find_by_name(std::string_view query) const {
    const std::string folded = fold_name(query);
    if (folded.empty() || name_index_.empty()) {
        return {};
    }

    auto lower = std::lower_bound(
        name_index_.begin(), name_index_.end(), std::string_view{folded},
        [this](const SortedKey& entry, std::string_view target) {
            return slice_view(folded_name_arena_, entry.key) < target;
        });

    std::vector<NodeIndex> matches;
    while (lower != name_index_.end() && slice_view(folded_name_arena_, lower->key) == folded) {
        matches.push_back(lower->node);
        ++lower;
    }
    return matches;
}

std::optional<NodeIndex> OrgChart::find_by_id(std::string_view query) const {
    const std::string_view trimmed = trim_ascii(query);
    if (trimmed.empty() || empty()) {
        return std::nullopt;
    }

    if (!has_distinct_ids_) {
        for (const NodeIndex node : find_by_name(trimmed)) {
            if (name(node) == trimmed) {
                return node;
            }
        }
        return std::nullopt;
    }

    const auto it = std::lower_bound(
        id_index_.begin(), id_index_.end(), trimmed,
        [this](const SortedKey& entry, std::string_view target) {
            return slice_view(id_arena_, entry.key) < target;
        });
    if (it != id_index_.end() && slice_view(id_arena_, it->key) == trimmed) {
        return it->node;
    }
    return std::nullopt;
}

std::vector<FuzzySuggestion> OrgChart::suggest_names(
    std::string_view query, std::size_t max_suggestions) const {
    const std::string folded_query = fold_name(query);
    if (folded_query.empty() || max_suggestions == 0 || name_index_.empty()) {
        return {};
    }

    struct RankedCandidate {
        FuzzySuggestion suggestion;
        std::size_t common_prefix = 0;
        std::size_t cp_len = 0;
    };

    std::vector<std::uint32_t> query_cps;
    decode_utf8_into(folded_query, query_cps);
    const std::uint32_t threshold = adaptive_edit_threshold(query_cps.size());
    const bool query_ascii = is_pure_ascii(folded_query);
    const std::size_t q_len = query_cps.size();

    EditDistanceScratch scratch;
    std::vector<RankedCandidate> candidates;
    std::string_view prev_folded;

    for (const SortedKey& entry : name_index_) {
        const std::string_view cand_folded = slice_view(folded_name_arena_, entry.key);
        if (cand_folded == prev_folded) {
            continue;
        }
        prev_folded = cand_folded;

        const bool maybe_prefix = cand_folded.starts_with(folded_query);
        if (!maybe_prefix) {
            // Fast O(1) UTF-8 byte-length rejection before decoding:
            // every decoded codepoint consumes 1..4 bytes.
            const std::size_t min_cand_cps = (cand_folded.size() + 3U) / 4U;
            const std::size_t max_cand_cps = cand_folded.size();
            if (max_cand_cps + threshold < q_len || min_cand_cps > q_len + threshold) {
                continue;
            }
            if (query_ascii && is_pure_ascii(cand_folded)) {
                const std::size_t diff = cand_folded.size() > folded_query.size()
                                             ? (cand_folded.size() - folded_query.size())
                                             : (folded_query.size() - cand_folded.size());
                if (diff > threshold) {
                    continue;
                }
            }
        }

        decode_utf8_into(cand_folded, scratch.candidate_cps);
        const bool is_prefix =
            maybe_prefix && scratch.candidate_cps.size() >= q_len &&
            std::equal(query_cps.begin(), query_cps.end(), scratch.candidate_cps.begin());
        const std::uint32_t dist =
            damerau_levenshtein_banded(query_cps, scratch.candidate_cps, threshold, scratch);

        if (is_prefix || dist <= threshold) {
            std::size_t lcp = 0;
            const std::size_t max_lcp = std::min(q_len, scratch.candidate_cps.size());
            while (lcp < max_lcp && query_cps[lcp] == scratch.candidate_cps[lcp]) {
                ++lcp;
            }
            candidates.push_back(RankedCandidate{
                .suggestion = FuzzySuggestion{
                    .name = name(entry.node),
                    .distance = dist,
                    .prefix_match = is_prefix,
                },
                .common_prefix = lcp,
                .cp_len = scratch.candidate_cps.size(),
            });
        }
    }

    const std::size_t count = std::min(candidates.size(), max_suggestions);
    std::partial_sort(
        candidates.begin(),
        candidates.begin() + static_cast<std::ptrdiff_t>(count),
        candidates.end(),
        [](const RankedCandidate& lhs, const RankedCandidate& rhs) {
            const bool lhs_not_prefix = !lhs.suggestion.prefix_match;
            const bool rhs_not_prefix = !rhs.suggestion.prefix_match;
            if (lhs_not_prefix != rhs_not_prefix) {
                return lhs_not_prefix < rhs_not_prefix;
            }
            if (lhs.suggestion.distance != rhs.suggestion.distance) {
                return lhs.suggestion.distance < rhs.suggestion.distance;
            }
            if (lhs.common_prefix != rhs.common_prefix) {
                return lhs.common_prefix > rhs.common_prefix;
            }
            return std::tie(lhs.cp_len, lhs.suggestion.name) <
                   std::tie(rhs.cp_len, rhs.suggestion.name);
        });

    std::vector<FuzzySuggestion> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(candidates[i].suggestion);
    }
    return out;
}

std::size_t OrgChart::memory_bytes() const noexcept {
    auto string_heap = [](const std::string& s) noexcept -> std::size_t {
        const std::size_t sso_cap = std::string{}.capacity();
        return s.capacity() > sso_cap ? (s.capacity() + 1U) : 0U;
    };

    return parent_dfs_.capacity() * sizeof(NodeIndex) +
           subtree_end_.capacity() * sizeof(NodeIndex) +
           depth_.capacity() * sizeof(std::uint32_t) +
           direct_reports_.capacity() * sizeof(std::uint32_t) +
           string_heap(name_arena_) +
           name_slices_.capacity() * sizeof(StringSlice) +
           string_heap(id_arena_) +
           id_slices_.capacity() * sizeof(StringSlice) +
           string_heap(folded_name_arena_) +
           name_index_.capacity() * sizeof(SortedKey) +
           id_index_.capacity() * sizeof(SortedKey);
}

} // namespace orgchart
