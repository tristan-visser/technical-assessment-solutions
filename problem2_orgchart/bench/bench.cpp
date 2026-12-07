#include "orgchart/org_chart.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <numeric>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;
using Ns = std::chrono::duration<double, std::nano>;

// Heap-allocated pointer-chasing tree used as a baseline against Euler-tour SoA.
struct PtrNode {
    std::string name;
    PtrNode* parent = nullptr;
    std::vector<PtrNode*> children;
};

template <std::size_t K>
double median_of(std::array<double, K> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[K / 2];
}

} // namespace

int main(int argc, char* argv[]) {
    std::size_t n = 100'000;
    if (argc > 1 && argv != nullptr && argv[1] != nullptr) {
        const std::string_view sv(argv[1]);
        std::size_t parsed = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
        if (ec != std::errc{} || ptr != sv.data() + sv.size() || parsed < 10 || parsed > 10'000'000) {
            std::cerr << "usage: orgchart_bench [count between 10 and 10000000]\n";
            return 2;
        }
        n = parsed;
    }

    // Deterministic synthetic org chart (span of control 2..7).
    // 24-byte names exceed SSO capacity so both layouts store heap-backed strings.
    std::mt19937_64 rng(42);
    std::vector<std::uint32_t> parent_raw(n, orgchart::kNoNode);
    std::vector<std::string> names(n);
    for (std::size_t i = 0; i < n; ++i) {
        names[i] = std::format("Employee_Record_{:08}", i);
    }

    std::size_t next_child = 1;
    std::uniform_int_distribution<std::size_t> span_dist(2, 7);
    for (std::size_t mgr = 0; mgr < n && next_child < n; ++mgr) {
        const std::size_t span = span_dist(rng);
        for (std::size_t c = 0; c < span && next_child < n; ++c) {
            parent_raw[next_child++] = static_cast<std::uint32_t>(mgr);
        }
    }

    // Shuffled node allocation mirrors incremental hiring order without gaming the allocator.
    std::vector<std::size_t> alloc_order(n);
    std::iota(alloc_order.begin(), alloc_order.end(), 0);
    std::shuffle(alloc_order.begin(), alloc_order.end(), rng);

    const auto ptr_build_t0 = Clock::now();
    std::vector<std::unique_ptr<PtrNode>> ptr_nodes(n);
    for (const std::size_t id : alloc_order) {
        auto node = std::make_unique<PtrNode>();
        node->name = names[id];
        ptr_nodes[id] = std::move(node);
    }
    for (std::size_t i = 1; i < n; ++i) {
        PtrNode* mgr = ptr_nodes[parent_raw[i]].get();
        PtrNode* emp = ptr_nodes[i].get();
        emp->parent = mgr;
        mgr->children.push_back(emp);
    }
    const auto ptr_build_t1 = Clock::now();

    const auto flat_build_t0 = Clock::now();
    orgchart::OrgChart::Builder builder;
    builder.reserve(n);
    builder.add(names[0]);
    for (std::size_t i = 1; i < n; ++i) {
        builder.add(names[i], names[parent_raw[i]]);
    }
    auto built = builder.build();
    const auto flat_build_t1 = Clock::now();
    if (!built) {
        std::cerr << "error: benchmark build failed: " << built.error().message << '\n';
        return 1;
    }
    const orgchart::OrgChart chart = std::move(*built);

    // Pre-resolve handles once outside timed loops.
    std::vector<orgchart::NodeIndex> id_to_dfs(n);
    std::uint32_t max_depth = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const orgchart::NodeIndex d = *chart.find_by_id(names[i]);
        id_to_dfs[i] = d;
        max_depth = std::max(max_depth, chart.depth(d));
    }

    const std::size_t query_count = std::min<std::size_t>(2'000, std::max<std::size_t>(1, n / 5));
    std::vector<const PtrNode*> ptr_query_roots;
    std::vector<orgchart::NodeIndex> flat_query_roots;
    ptr_query_roots.reserve(query_count);
    flat_query_roots.reserve(query_count);
    const std::size_t upper_bound = std::min<std::size_t>(n - 1, std::max<std::size_t>(1, n / 200));
    const std::size_t mid_bound = std::max<std::size_t>(1, n / 3);
    std::uniform_int_distribution<std::size_t> upper_dist(0, upper_bound);
    std::uniform_int_distribution<std::size_t> mgr_dist(0, mid_bound);
    for (std::size_t q = 0; q < query_count; ++q) {
        const std::size_t qid = (q % 10 == 0) ? upper_dist(rng) : mgr_dist(rng);
        ptr_query_roots.push_back(ptr_nodes[qid].get());
        flat_query_roots.push_back(id_to_dfs[qid]);
    }

    constexpr std::size_t kAncestryChecks = 100'000;
    std::vector<std::pair<const PtrNode*, const PtrNode*>> ptr_pairs;
    std::vector<std::pair<orgchart::NodeIndex, orgchart::NodeIndex>> flat_pairs;
    ptr_pairs.reserve(kAncestryChecks);
    flat_pairs.reserve(kAncestryChecks);
    std::uniform_int_distribution<std::size_t> any_dist(0, n - 1);
    for (std::size_t i = 0; i < kAncestryChecks; ++i) {
        const std::size_t emp_id = any_dist(rng);
        const std::size_t mgr_id = mgr_dist(rng);
        ptr_pairs.emplace_back(ptr_nodes[emp_id].get(), ptr_nodes[mgr_id].get());
        flat_pairs.emplace_back(id_to_dfs[emp_id], id_to_dfs[mgr_id]);
    }

    constexpr std::size_t kTrials = 5;
    std::array<double, kTrials> ptr_trav_samples{};
    std::array<double, kTrials> flat_trav_samples{};
    std::array<double, kTrials> ptr_anc_samples{};
    std::array<double, kTrials> flat_anc_samples{};

    std::vector<const PtrNode*> dfs_stack;
    dfs_stack.reserve(1024);

    // Volatile sink updated inside every trial prevents dead-code elimination of earlier trials.
    volatile std::uint64_t sink = 0;
    std::uint64_t ptr_checksum = 0;
    std::uint64_t ptr_visited = 0;
    std::uint64_t flat_checksum = 0;
    std::uint64_t flat_visited = 0;

    auto run_ptr_trav = [&](std::size_t trial) {
        const auto t0 = Clock::now();
        std::uint64_t checksum = 0;
        std::uint64_t visited = 0;
        for (const PtrNode* root : ptr_query_roots) {
            for (const PtrNode* child : root->children) {
                dfs_stack.push_back(child);
            }
            while (!dfs_stack.empty()) {
                const PtrNode* cur = dfs_stack.back();
                dfs_stack.pop_back();
                const std::string_view sv = cur->name;
                checksum += sv.size() + static_cast<unsigned char>(sv.back());
                ++visited;
                for (const PtrNode* child : cur->children) {
                    dfs_stack.push_back(child);
                }
            }
        }
        const auto t1 = Clock::now();
        sink = sink ^ checksum;
        ptr_trav_samples[trial] = Ms(t1 - t0).count();
        ptr_checksum = checksum;
        ptr_visited = visited;
    };

    auto run_flat_trav = [&](std::size_t trial) {
        const auto t0 = Clock::now();
        std::uint64_t checksum = 0;
        std::uint64_t visited = 0;
        for (const orgchart::NodeIndex root : flat_query_roots) {
            const auto range = chart.subordinates(root);
            visited += range.count();
            for (const orgchart::NodeIndex u : range.indices()) {
                const std::string_view sv = chart.name(u);
                checksum += sv.size() + static_cast<unsigned char>(sv.back());
            }
        }
        const auto t1 = Clock::now();
        sink = sink ^ checksum;
        flat_trav_samples[trial] = Ms(t1 - t0).count();
        flat_checksum = checksum;
        flat_visited = visited;
    };

    for (std::size_t trial = 0; trial < kTrials; ++trial) {
        if ((trial & 1U) == 0U) {
            run_ptr_trav(trial);
            run_flat_trav(trial);
        } else {
            run_flat_trav(trial);
            run_ptr_trav(trial);
        }
    }

    std::uint64_t ptr_hits = 0;
    std::uint64_t flat_hits = 0;

    auto run_ptr_anc = [&](std::size_t trial) {
        const auto t0 = Clock::now();
        std::uint64_t hits = 0;
        for (const auto [emp, target] : ptr_pairs) {
            for (const PtrNode* cur = emp->parent; cur != nullptr; cur = cur->parent) {
                if (cur == target) {
                    ++hits;
                    break;
                }
            }
        }
        const auto t1 = Clock::now();
        sink = sink ^ hits;
        ptr_anc_samples[trial] = Ns(t1 - t0).count() / static_cast<double>(kAncestryChecks);
        ptr_hits = hits;
    };

    auto run_flat_anc = [&](std::size_t trial) {
        const auto t0 = Clock::now();
        std::uint64_t hits = 0;
        for (const auto [emp, mgr] : flat_pairs) {
            if (chart.reports_to(emp, mgr)) {
                ++hits;
            }
        }
        const auto t1 = Clock::now();
        sink = sink ^ hits;
        flat_anc_samples[trial] = Ns(t1 - t0).count() / static_cast<double>(kAncestryChecks);
        flat_hits = hits;
    };

    for (std::size_t trial = 0; trial < kTrials; ++trial) {
        if ((trial & 1U) == 0U) {
            run_ptr_anc(trial);
            run_flat_anc(trial);
        } else {
            run_flat_anc(trial);
            run_ptr_anc(trial);
        }
    }

    // Pure pointer-tree payload (node objects + children buffers + non-SSO strings),
    // excluding both the harness owning vector and allocator chunk headers.
    const std::size_t sso_cap = std::string{}.capacity();
    std::size_t ptr_bytes = 0;
    for (const auto& node : ptr_nodes) {
        ptr_bytes += sizeof(PtrNode) + node->children.capacity() * sizeof(PtrNode*);
        if (node->name.capacity() > sso_cap) {
            ptr_bytes += node->name.capacity() + 1U;
        }
    }
    const std::size_t flat_bytes = chart.memory_bytes();

    const bool trav_ok = (ptr_visited == flat_visited && ptr_checksum == flat_checksum);
    const bool anc_ok = (ptr_hits == flat_hits);

    const double ptr_build_ms = Ms(ptr_build_t1 - ptr_build_t0).count();
    const double flat_build_ms = Ms(flat_build_t1 - flat_build_t0).count();
    const double ptr_trav_ms = median_of(ptr_trav_samples);
    const double flat_trav_ms = median_of(flat_trav_samples);
    const double ptr_anc_ns = median_of(ptr_anc_samples);
    const double flat_anc_ns = median_of(flat_anc_samples);

    std::cout << std::format(
        "OrgChart Benchmark (N = {} employees, max depth = {}, {} subtree queries, {} ancestry checks, median of {} trials)\n",
        n, max_depth, query_count, kAncestryChecks, kTrials);
    std::cout << std::format(
        "Cross-check: visited = {} (match: {}), reports_to hits = {} (match: {})\n\n",
        flat_visited, trav_ok ? "yes" : "NO",
        flat_hits, anc_ok ? "yes" : "NO");

    std::cout << std::format(
        "{:<26} {:>16} {:>16} {:>14}\n",
        "Metric", "Pointer Tree", "Flat Euler Tour", "Ptr / Flat");
    std::cout << std::string(75, '-') << '\n';
    std::cout << std::format(
        "{:<26} {:>13.2f} ms {:>13.2f} ms {:>12.2f}x\n",
        "Build time*", ptr_build_ms, flat_build_ms,
        flat_build_ms > 0.0 ? ptr_build_ms / flat_build_ms : 0.0);
    std::cout << std::format(
        "{:<26} {:>13.2f} ms {:>13.2f} ms {:>12.2f}x\n",
        "Subtree scan (all queries)", ptr_trav_ms, flat_trav_ms,
        flat_trav_ms > 0.0 ? ptr_trav_ms / flat_trav_ms : 0.0);
    std::cout << std::format(
        "{:<26} {:>13.1f} ns {:>13.1f} ns {:>12.2f}x\n",
        "reports_to() per check", ptr_anc_ns, flat_anc_ns,
        flat_anc_ns > 0.0 ? ptr_anc_ns / flat_anc_ns : 0.0);
    std::cout << std::format(
        "{:<26} {:>12.2f} MiB {:>12.2f} MiB {:>12.2f}x\n",
        "Memory footprint",
        static_cast<double>(ptr_bytes) / (1024.0 * 1024.0),
        static_cast<double>(flat_bytes) / (1024.0 * 1024.0),
        flat_bytes > 0 ? static_cast<double>(ptr_bytes) / static_cast<double>(flat_bytes) : 0.0);
    std::cout << "\n* Flat Euler Tour build includes validation, cycle detection, flattening, and\n"
                 "  sorted name-index construction; Pointer Tree measures bare node insertion.\n";

    return (trav_ok && anc_ok) ? 0 : 1;
}
