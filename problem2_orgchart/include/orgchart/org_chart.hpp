#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace orgchart {

using NodeIndex = std::uint32_t;
inline constexpr NodeIndex kNoNode = std::numeric_limits<NodeIndex>::max();

enum class BuildErrorKind {
    EmptyEmployeeId,
    EmptyEmployeeName,
    DuplicateEmployeeId,
    SelfManagement,
    UnknownManager,
    CycleDetected,
    CapacityExceeded,
};

struct BuildError {
    BuildErrorKind kind;
    std::string message;
    std::size_t source_line = 0;
    std::vector<std::string> cycle_path{};
};

struct EmployeeRecord {
    std::string id;
    std::string name;
    std::string manager_id;
    std::size_t source_line = 0;
};

struct FuzzySuggestion {
    std::string_view name;
    // Bounded Damerau-Levenshtein distance; capped at (threshold + 1) for prefix
    // matches that are farther than the adaptive edit threshold.
    std::uint32_t distance = 0;
    bool prefix_match = false;
};

// Immutable, cache-friendly employee hierarchy stored in DFS pre-order (Euler tour).
//
// In this layout, every node occupies index i in [0, size()), and the entire
// subtree rooted at node i occupies the contiguous half-open range
// [i, subtree_end(i)). Direct and indirect subordinates of i are therefore
// simply the contiguous range [i + 1, subtree_end(i)), requiring zero heap
// pointer chasing and zero recursion at query time.
//
// Precondition for all node-indexed accessors below: `node < size()`.
class OrgChart {
public:
    class Builder {
    public:
        Builder& add(
            std::string_view name,
            std::string_view manager_name = {},
            std::size_t source_line = 0);
        Builder& add_with_id(
            std::string_view id,
            std::string_view name,
            std::string_view manager_id = {},
            std::size_t source_line = 0);
        Builder& reserve(std::size_t count);

        [[nodiscard]] std::expected<OrgChart, BuildError> build() const;

    private:
        std::vector<EmployeeRecord> records_;
    };

    struct SubtreeRange {
        NodeIndex begin_idx = 0;
        NodeIndex end_idx = 0;

        [[nodiscard]] constexpr NodeIndex count() const noexcept {
            return end_idx >= begin_idx ? (end_idx - begin_idx) : 0U;
        }
        [[nodiscard]] constexpr bool empty() const noexcept {
            return begin_idx >= end_idx;
        }
        [[nodiscard]] constexpr auto indices() const noexcept {
            return std::views::iota(begin_idx, end_idx >= begin_idx ? end_idx : begin_idx);
        }
    };

    OrgChart() = default;

    [[nodiscard]] static OrgChart default_sample();

    [[nodiscard]] std::size_t size() const noexcept { return subtree_end_.size(); }
    [[nodiscard]] bool empty() const noexcept { return subtree_end_.empty(); }
    [[nodiscard]] bool has_distinct_ids() const noexcept { return has_distinct_ids_; }

    [[nodiscard]] std::string_view name(NodeIndex node) const noexcept;
    [[nodiscard]] std::string_view id(NodeIndex node) const noexcept;
    [[nodiscard]] NodeIndex parent(NodeIndex node) const noexcept {
        assert(node < size());
        return parent_dfs_[node];
    }
    [[nodiscard]] NodeIndex subtree_end(NodeIndex node) const noexcept {
        assert(node < size());
        return subtree_end_[node];
    }
    [[nodiscard]] std::uint32_t depth(NodeIndex node) const noexcept {
        assert(node < size());
        return depth_[node];
    }
    [[nodiscard]] std::uint32_t direct_report_count(NodeIndex node) const noexcept {
        assert(node < size());
        return direct_reports_[node];
    }

    // O(1) total subordinate count (direct + indirect).
    [[nodiscard]] std::uint32_t subordinate_count(NodeIndex node) const noexcept {
        assert(node < size());
        return subtree_end_[node] - node - 1U;
    }

    // O(1) slice describing all subordinates in DFS pre-order.
    [[nodiscard]] SubtreeRange subordinates(NodeIndex node) const noexcept {
        assert(node < size());
        return SubtreeRange{node + 1U, subtree_end_[node]};
    }

    // O(1) check: true iff `employee` is strictly below `manager` in the hierarchy.
    [[nodiscard]] bool reports_to(NodeIndex employee, NodeIndex manager) const noexcept {
        assert(employee < size() && manager < size());
        return manager < employee && employee < subtree_end_[manager];
    }

    // O(deg(node)) direct reports without scanning indirect subtrees.
    [[nodiscard]] std::vector<NodeIndex> direct_reports(NodeIndex node) const;

    // O(num_roots) top-level employees (those with no line manager).
    [[nodiscard]] std::vector<NodeIndex> roots() const;

    // O(depth(node)) upward reporting chain starting at `node` and ending at its root.
    [[nodiscard]] std::vector<NodeIndex> reporting_chain(NodeIndex node) const;

    // O(max(depth(a), depth(b))) lowest common manager, or nullopt if in different trees.
    [[nodiscard]] std::optional<NodeIndex> lowest_common_manager(NodeIndex a, NodeIndex b) const noexcept;

    // O(log N + k) case-insensitive lookup by display name (k = duplicate count).
    [[nodiscard]] std::vector<NodeIndex> find_by_name(std::string_view query) const;

    // O(log N) exact (case-sensitive) lookup by employee ID (O(log N + k) when IDs equal names).
    [[nodiscard]] std::optional<NodeIndex> find_by_id(std::string_view query) const;

    // Typo-tolerant suggestions using banded Damerau-Levenshtein (OSA) and prefix scoring.
    [[nodiscard]] std::vector<FuzzySuggestion> suggest_names(
        std::string_view query, std::size_t max_suggestions = 3) const;

    // Approximate heap footprint in bytes across all flat arenas and indices.
    [[nodiscard]] std::size_t memory_bytes() const noexcept;

private:
    struct StringSlice {
        std::uint32_t offset = 0;
        std::uint32_t length = 0;
    };

    struct SortedKey {
        StringSlice key;
        NodeIndex node = 0;
    };

    [[nodiscard]] std::string_view slice_view(const std::string& arena, StringSlice s) const noexcept {
        return std::string_view{arena.data() + s.offset, s.length};
    }

    // Hot topology arrays indexed by DFS pre-order index.
    std::vector<NodeIndex> parent_dfs_;
    std::vector<NodeIndex> subtree_end_;
    std::vector<std::uint32_t> depth_;
    std::vector<std::uint32_t> direct_reports_;

    // Packed string arenas (single contiguous allocation per field).
    // When every employee's ID equals their display name (2-column input),
    // id_arena_, id_slices_, and id_index_ stay empty to avoid duplicate storage.
    bool has_distinct_ids_ = false;
    std::string name_arena_;
    std::vector<StringSlice> name_slices_;
    std::string id_arena_;
    std::vector<StringSlice> id_slices_;

    // Sorted case-folded name index and optional exact ID index for O(log N) lookup.
    std::string folded_name_arena_;
    std::vector<SortedKey> name_index_;
    std::vector<SortedKey> id_index_;
};

} // namespace orgchart
