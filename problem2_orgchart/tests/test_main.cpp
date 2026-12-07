#include "orgchart/cli.hpp"
#include "orgchart/csv.hpp"
#include "orgchart/fuzzy.hpp"
#include "orgchart/org_chart.hpp"
#include "orgchart/render.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <limits>
#include <numeric>
#include <queue>
#include <random>
#include <set>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

int g_failures = 0;
int g_assertions = 0;
constexpr int kMaxPrintedFailures = 20;

bool check(bool condition, std::string_view expr,
           std::source_location loc = std::source_location::current()) {
    ++g_assertions;
    if (!condition) {
        ++g_failures;
        if (g_failures <= kMaxPrintedFailures) {
            const std::string line = std::format(
                "FAIL {}:{} ({}): {}\n", loc.file_name(), loc.line(), loc.function_name(), expr);
            std::fwrite(line.data(), 1, line.size(), stderr);
        }
        return false;
    }
    return true;
}

#define CHECK(...) (void)check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__)
#define REQUIRE(...)                                                \
    do {                                                            \
        if (!check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__)) { \
            return;                                                 \
        }                                                           \
    } while (false)

std::filesystem::path sample_data_dir(
    std::source_location loc = std::source_location::current()) {
    if (std::filesystem::is_directory("data")) {
        return std::filesystem::path("data");
    }
    return std::filesystem::path(loc.file_name()).parent_path().parent_path() / "data";
}

std::vector<std::string> subordinate_names(const orgchart::OrgChart& chart, std::string_view mgr) {
    const auto matches = chart.find_by_name(mgr);
    CHECK(matches.size() == 1);
    std::vector<std::string> out;
    if (matches.size() != 1) {
        return out;
    }
    for (const orgchart::NodeIndex u : chart.subordinates(matches[0]).indices()) {
        out.emplace_back(chart.name(u));
    }
    return out;
}

// Reference unbanded O(n * m) Optimal String Alignment DP over decoded UTF-8 codepoints.
std::uint32_t reference_osa_utf8(std::string_view a, std::string_view b) {
    std::vector<std::uint32_t> ca;
    std::vector<std::uint32_t> cb;
    orgchart::decode_utf8_into(a, ca);
    orgchart::decode_utf8_into(b, cb);

    const std::size_t n = ca.size();
    const std::size_t m = cb.size();
    std::vector<std::vector<std::uint32_t>> dp(n + 1, std::vector<std::uint32_t>(m + 1, 0));
    for (std::size_t i = 0; i <= n; ++i) {
        dp[i][0] = static_cast<std::uint32_t>(i);
    }
    for (std::size_t j = 0; j <= m; ++j) {
        dp[0][j] = static_cast<std::uint32_t>(j);
    }
    for (std::size_t i = 1; i <= n; ++i) {
        for (std::size_t j = 1; j <= m; ++j) {
            const std::uint32_t cost = (ca[i - 1] == cb[j - 1]) ? 0U : 1U;
            std::uint32_t best = std::min({
                dp[i - 1][j] + 1U,
                dp[i][j - 1] + 1U,
                dp[i - 1][j - 1] + cost,
            });
            if (i > 1 && j > 1 && ca[i - 1] == cb[j - 2] && ca[i - 2] == cb[j - 1]) {
                best = std::min(best, dp[i - 2][j - 2] + 1U);
            }
            dp[i][j] = best;
        }
    }
    return dp[n][m];
}

void test_default_sample() {
    const auto chart = orgchart::OrgChart::default_sample();
    CHECK(chart.size() == 5);
    CHECK(!chart.has_distinct_ids());
    CHECK(chart.roots().size() == 1);

    const std::vector<std::string> expected_harry{"Chang", "Mary", "Alfonse"};
    CHECK(subordinate_names(chart, "Harry") == expected_harry);

    const std::vector<std::string> expected_joe{"Harry", "Chang", "Mary", "Alfonse"};
    CHECK(subordinate_names(chart, "Joe") == expected_joe);

    const std::vector<std::string> expected_mary{"Alfonse"};
    CHECK(subordinate_names(chart, "Mary") == expected_mary);

    CHECK(subordinate_names(chart, "Chang").empty());
    CHECK(subordinate_names(chart, "Alfonse").empty());
    CHECK(subordinate_names(chart, "  hArRy  ") == expected_harry);

    const auto joe_v = chart.find_by_name("Joe");
    const auto harry_v = chart.find_by_name("Harry");
    const auto chang_v = chart.find_by_name("Chang");
    const auto mary_v = chart.find_by_name("Mary");
    const auto alfonse_v = chart.find_by_name("Alfonse");
    REQUIRE(joe_v.size() == 1 && harry_v.size() == 1 && chang_v.size() == 1 &&
            mary_v.size() == 1 && alfonse_v.size() == 1);

    const auto joe = joe_v.front();
    const auto harry = harry_v.front();
    const auto chang = chang_v.front();
    const auto mary = mary_v.front();
    const auto alfonse = alfonse_v.front();

    CHECK(chart.direct_reports(harry) == std::vector<orgchart::NodeIndex>{chang, mary});
    CHECK(chart.direct_report_count(harry) == 2);
    CHECK(chart.subordinate_count(harry) == 3);

    CHECK(chart.reports_to(alfonse, harry));
    CHECK(chart.reports_to(alfonse, joe));
    CHECK(chart.reports_to(alfonse, mary));
    CHECK(!chart.reports_to(alfonse, chang));
    CHECK(!chart.reports_to(harry, alfonse));
    CHECK(!chart.reports_to(harry, harry));

    CHECK(chart.reporting_chain(alfonse) ==
          std::vector<orgchart::NodeIndex>{alfonse, mary, harry, joe});
    CHECK(chart.lowest_common_manager(chang, alfonse) == harry);
    CHECK(chart.lowest_common_manager(mary, alfonse) == mary);
    CHECK(chart.lowest_common_manager(joe, joe) == joe);
}

void test_empty_and_single_node_charts() {
    {
        auto built = orgchart::OrgChart::Builder{}.build();
        REQUIRE(built.has_value());
        const auto& empty_chart = *built;
        CHECK(empty_chart.empty());
        CHECK(empty_chart.size() == 0);
        CHECK(!empty_chart.has_distinct_ids());
        CHECK(empty_chart.roots().empty());
        CHECK(empty_chart.find_by_name("Joe").empty());
        CHECK(!empty_chart.find_by_id("Joe").has_value());
        CHECK(empty_chart.suggest_names("Joe").empty());
        CHECK(empty_chart.memory_bytes() == 0);

        constexpr orgchart::OrgChart::SubtreeRange bad_range{5, 3};
        CHECK(bad_range.empty());
        CHECK(bad_range.count() == 0);

        CHECK(orgchart::render_all(empty_chart, {.format = orgchart::OutputFormat::List}).empty());
        CHECK(orgchart::render_all(empty_chart, {.format = orgchart::OutputFormat::Tree}).empty());
        CHECK(orgchart::render_all(empty_chart, {.format = orgchart::OutputFormat::Json}) == "[]\n");
    }
    {
        auto header_only = orgchart::load_csv_string("employee,manager\n");
        REQUIRE(header_only.has_value());
        CHECK(header_only->empty());
    }
    {
        orgchart::OrgChart::Builder b;
        b.add("Solo");
        auto built = b.build();
        REQUIRE(built.has_value());
        const auto& chart = *built;
        CHECK(chart.size() == 1);
        CHECK(chart.roots() == std::vector<orgchart::NodeIndex>{0});
        CHECK(chart.subordinates(0).empty());
        CHECK(chart.subordinate_count(0) == 0);
        CHECK(chart.direct_reports(0).empty());
        CHECK(chart.reporting_chain(0) == std::vector<orgchart::NodeIndex>{0});
        CHECK(chart.lowest_common_manager(0, 0) == 0);
        CHECK(!chart.reports_to(0, 0));
    }
}

void test_validation_and_cycle_detection() {
    {
        orgchart::OrgChart::Builder b;
        b.add("", "", 7);
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::EmptyEmployeeId);
        CHECK(res.error().source_line == 7);
    }
    {
        orgchart::OrgChart::Builder b;
        b.add_with_id("e1", "", "", 9);
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::EmptyEmployeeName);
        CHECK(res.error().source_line == 9);
    }
    {
        orgchart::OrgChart::Builder b;
        b.add("Joe", "", 1).add("Joe", "Joe", 2);
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::SelfManagement);
        CHECK(res.error().source_line == 2);
    }
    {
        orgchart::OrgChart::Builder b;
        b.add("Joe").add("Harry", "Joe").add("Harry", "Joe", 4);
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::DuplicateEmployeeId);
        CHECK(res.error().source_line == 4);
    }
    {
        orgchart::OrgChart::Builder b;
        b.add_with_id("e2", "Harry", "e99", 5);
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::UnknownManager);
        CHECK(res.error().source_line == 5);
        CHECK(res.error().message.find("Harry (e2)") != std::string::npos);
    }
    {
        // Disconnected 3-node cycle with a tail feeding into it and zero roots.
        orgchart::OrgChart::Builder b;
        b.add("Tail", "A").add("A", "B").add("B", "C").add("C", "A");
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::CycleDetected);
        REQUIRE(res.error().cycle_path.size() == 4);
        CHECK(res.error().cycle_path.front() == res.error().cycle_path.back());
    }
    {
        // Valid root alongside an unrelated disconnected 2-node cycle.
        orgchart::OrgChart::Builder b;
        b.add("CEO").add("X", "Y").add("Y", "X");
        auto res = b.build();
        REQUIRE(!res.has_value());
        CHECK(res.error().kind == orgchart::BuildErrorKind::CycleDetected);
        CHECK(res.error().cycle_path.size() == 3);
    }
}

void test_forest_and_duplicate_names() {
    orgchart::OrgChart::Builder b;
    b.add_with_id("e1", "North Lead")
        .add_with_id("e2", "Chris Chen", "e1")
        .add_with_id("e3", "Sam Park", "e2")
        .add_with_id("e4", "South Lead")
        .add_with_id("e5", "Chris Chen", "e4")
        .add_with_id("e6", "Pat Gomez", "e5");

    auto res = b.build();
    REQUIRE(res.has_value());
    const auto& chart = *res;

    CHECK(chart.has_distinct_ids());
    CHECK(chart.roots().size() == 2);
    CHECK(chart.find_by_name("chris chen").size() == 2);

    const auto e2 = chart.find_by_id("e2");
    const auto e5 = chart.find_by_id("e5");
    REQUIRE(e2.has_value() && e5.has_value());
    CHECK(!chart.find_by_id("E2").has_value()); // ID lookup is exact case-sensitive.
    CHECK(!chart.lowest_common_manager(*e2, *e5).has_value());

    const auto sub_e2 = chart.subordinates(*e2);
    CHECK(sub_e2.count() == 1);
    CHECK(chart.name(sub_e2.begin_idx) == "Sam Park");
}

void test_fuzzy_matching_and_utf8() {
    CHECK(orgchart::damerau_levenshtein_bounded("harry", "harry", 0) == 0);
    CHECK(orgchart::damerau_levenshtein_bounded("harry", "hary", 0) == 1);
    CHECK(orgchart::damerau_levenshtein_bounded(
              "alfosne", "alfonse", std::numeric_limits<std::uint32_t>::max()) == 1);

    // Adjacent transposition counts as 1 edit; multi-byte UTF-8 codepoint counts as 1 edit.
    CHECK(orgchart::damerau_levenshtein_bounded("alfosne", "alfonse", 2) == 1);
    CHECK(orgchart::damerau_levenshtein_bounded("hary", "harry", 2) == 1);
    CHECK(orgchart::damerau_levenshtein_bounded("jos\xc3\xa8", "jos\xc3\xa9", 1) == 1);
    CHECK(orgchart::damerau_levenshtein_bounded("a\xf0\x9f\x98\x80", "a\xf0\x9f\x98\x81", 1) == 1);
    CHECK(orgchart::damerau_levenshtein_bounded("abcdef", "xyz", 1) > 1);

    // Malformed UTF-8 bytes do not collide with valid codepoints or slice mid-character prefixes.
    CHECK(orgchart::damerau_levenshtein_bounded("\xe9", "\xc3\xa9", 1) == 1);
    {
        orgchart::OrgChart::Builder b;
        b.add("\xc3\xa9");
        auto built = b.build();
        REQUIRE(built.has_value());
        CHECK(built->suggest_names("\xc3").empty());
    }

    // Differential oracle: verify banded OSA against unbanded O(n*m) OSA on 500 random pairs.
    std::mt19937 rng(101);
    const std::vector<std::string_view> alphabet = {"a", "b", "c", "d", "\xc3\xa9", "\xf0\x9f\x98\x80"};
    for (int trial = 0; trial < 500; ++trial) {
        const std::size_t len_a = rng() % 10U;
        const std::size_t len_b = rng() % 10U;
        std::string sa;
        std::string sb;
        for (std::size_t i = 0; i < len_a; ++i) {
            sa.append(alphabet[rng() % alphabet.size()]);
        }
        for (std::size_t i = 0; i < len_b; ++i) {
            sb.append(alphabet[rng() % alphabet.size()]);
        }
        const std::uint32_t ref = reference_osa_utf8(sa, sb);
        for (const std::uint32_t cap :
             {0U, 1U, 2U, 3U, 4U, std::numeric_limits<std::uint32_t>::max()}) {
            const std::uint32_t got = orgchart::damerau_levenshtein_bounded(sa, sb, cap);
            if (ref <= cap) {
                CHECK(got == ref);
            } else {
                CHECK(got > cap);
            }
        }
    }

    const auto chart = orgchart::OrgChart::default_sample();
    const auto typo_harry = chart.suggest_names("Hary");
    CHECK(!typo_harry.empty() && typo_harry.front().name == "Harry");

    const auto swap_alfonse = chart.suggest_names("Alfosne");
    CHECK(!swap_alfonse.empty() && swap_alfonse.front().name == "Alfonse");

    const auto prefix_alf = chart.suggest_names("Alf");
    CHECK(!prefix_alf.empty() && prefix_alf.front().name == "Alfonse");

    CHECK(chart.suggest_names("ZZZZZZZZ").empty());
}

void test_deep_chain_stack_safety() {
    constexpr std::size_t kDepth = 100'000;
    orgchart::OrgChart::Builder b;
    b.reserve(kDepth);
    b.add("N0");
    for (std::size_t i = 1; i < kDepth; ++i) {
        b.add(std::format("N{}", i), std::format("N{}", i - 1));
    }

    auto res = b.build();
    REQUIRE(res.has_value());
    const auto& chart = *res;

    const auto leaf = static_cast<orgchart::NodeIndex>(kDepth - 1);
    CHECK(chart.size() == kDepth);
    CHECK(chart.subordinate_count(0) == kDepth - 1);
    CHECK(chart.depth(leaf) == kDepth - 1);
    CHECK(chart.reports_to(leaf, 0));
    CHECK(!chart.reports_to(0, leaf));
    CHECK(chart.reporting_chain(leaf).size() == kDepth);

    const std::string chain_str =
        orgchart::render_chain(chart, leaf, {.format = orgchart::OutputFormat::List, .use_ascii = true});
    CHECK(chain_str.starts_with("N99999 -> N99998"));
    CHECK(chain_str.ends_with(" -> N0\n"));

    const std::string list_d3 = orgchart::render_subordinates(
        chart, 0, {.format = orgchart::OutputFormat::List, .max_depth = 3});
    CHECK(list_d3 == "N1\nN2\nN3\n");

    const std::string tree_d2500 = orgchart::render_subordinates(
        chart, 0, {.format = orgchart::OutputFormat::Tree, .max_depth = 2500, .use_ascii = true});
    CHECK(tree_d2500.find("N2500 (+97499 more reports)\n") != std::string::npos);
}

void test_random_forests_against_reference_bfs() {
    // Property-based equivalence test across 25 random multi-root forests inserted
    // in shuffled order (exercising forward manager references).
    std::mt19937 rng(202);

    for (int trial = 0; trial < 25; ++trial) {
        const std::size_t n = 20 + static_cast<std::size_t>(trial) * 15;
        std::vector<int> parent(n, -1);
        std::vector<std::vector<std::size_t>> adj(n);

        for (std::size_t i = 0; i < n; ++i) {
            if (i == 0 || (rng() % 10U == 0U)) {
                parent[i] = -1;
            } else {
                parent[i] = static_cast<int>(rng() % i);
            }
        }

        std::vector<std::size_t> insert_order(n);
        std::iota(insert_order.begin(), insert_order.end(), 0);
        std::shuffle(insert_order.begin(), insert_order.end(), rng);

        std::vector<std::size_t> expected_roots;
        orgchart::OrgChart::Builder builder;
        builder.reserve(n);
        for (const std::size_t id : insert_order) {
            if (parent[id] == -1) {
                expected_roots.push_back(id);
                builder.add(std::format("E{}", id));
            } else {
                adj[static_cast<std::size_t>(parent[id])].push_back(id);
                builder.add(std::format("E{}", id), std::format("E{}", parent[id]));
            }
        }

        auto built = builder.build();
        REQUIRE(built.has_value());
        const auto& chart = *built;

        std::vector<orgchart::NodeIndex> raw_to_node(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto node_opt = chart.find_by_id(std::format("E{}", i));
            REQUIRE(node_opt.has_value());
            raw_to_node[i] = *node_opt;
        }

        std::vector<orgchart::NodeIndex> expected_root_nodes;
        expected_root_nodes.reserve(expected_roots.size());
        for (const std::size_t r : expected_roots) {
            expected_root_nodes.push_back(raw_to_node[r]);
        }
        CHECK(chart.roots() == expected_root_nodes);

        for (std::size_t i = 0; i < n; ++i) {
            const orgchart::NodeIndex u = raw_to_node[i];

            std::set<std::string> bfs_subs;
            std::queue<std::size_t> q;
            for (const std::size_t c : adj[i]) {
                q.push(c);
            }
            while (!q.empty()) {
                const std::size_t cur = q.front();
                q.pop();
                bfs_subs.insert(std::format("E{}", cur));
                for (const std::size_t c : adj[cur]) {
                    q.push(c);
                }
            }

            std::set<std::string> euler_subs;
            for (const orgchart::NodeIndex sub : chart.subordinates(u).indices()) {
                euler_subs.emplace(chart.name(sub));
                CHECK(chart.reports_to(sub, u));
                CHECK(!chart.reports_to(u, sub));
            }
            CHECK(euler_subs == bfs_subs);
            CHECK(chart.subordinate_count(u) == bfs_subs.size());

            std::vector<orgchart::NodeIndex> expected_kids;
            expected_kids.reserve(adj[i].size());
            for (const std::size_t c : adj[i]) {
                expected_kids.push_back(raw_to_node[c]);
            }
            CHECK(chart.direct_reports(u) == expected_kids);

            std::vector<orgchart::NodeIndex> ref_chain;
            for (int cur = static_cast<int>(i); cur != -1; cur = parent[static_cast<std::size_t>(cur)]) {
                ref_chain.push_back(raw_to_node[static_cast<std::size_t>(cur)]);
            }
            CHECK(chart.reporting_chain(u) == ref_chain);
            CHECK(chart.depth(u) == ref_chain.size() - 1U);
        }

        for (int pair_i = 0; pair_i < 25; ++pair_i) {
            const std::size_t a = rng() % n;
            const std::size_t b = rng() % n;

            std::set<int> ancestors_a;
            for (int cur = static_cast<int>(a); cur != -1; cur = parent[static_cast<std::size_t>(cur)]) {
                ancestors_a.insert(cur);
            }
            int ref_lca = -1;
            for (int cur = static_cast<int>(b); cur != -1; cur = parent[static_cast<std::size_t>(cur)]) {
                if (ancestors_a.contains(cur)) {
                    ref_lca = cur;
                    break;
                }
            }

            const auto got_lca = chart.lowest_common_manager(raw_to_node[a], raw_to_node[b]);
            if (ref_lca == -1) {
                CHECK(!got_lca.has_value());
            } else {
                CHECK(got_lca.has_value() && *got_lca == raw_to_node[static_cast<std::size_t>(ref_lca)]);
            }

            const bool ref_reports = (a != b) && ancestors_a.contains(static_cast<int>(b));
            CHECK(chart.reports_to(raw_to_node[a], raw_to_node[b]) == ref_reports);
        }
    }
}

void test_csv_loader() {
    const std::string csv =
        "\xEF\xBB\xBF"
        "# Comment line\r\n"
        "employee,line_manager\r\n"
        "\"Boss, \"\"Big\"\"\",\r\n"
        "\v\r\n"
        "\"Smith, Jane\",\"Boss, \"\"Big\"\"\"\r\n"
        "Bob,\"Smith, Jane\"\r\n";

    auto loaded = orgchart::load_csv_string(csv);
    REQUIRE(loaded.has_value());
    const auto& chart = *loaded;
    CHECK(chart.size() == 3);
    CHECK(subordinate_names(chart, "Boss, \"Big\"") ==
          std::vector<std::string>{"Smith, Jane", "Bob"});

    // Bare CR line endings and header synonyms.
    auto bare_cr = orgchart::load_csv_string("full_name,supervisor\rJoe,\rHarry,Joe\r");
    REQUIRE(bare_cr.has_value());
    CHECK(bare_cr->size() == 2);
    CHECK(subordinate_names(*bare_cr, "Joe") == std::vector<std::string>{"Harry"});

    auto syn_3col = orgchart::load_csv_string(
        "id,full_name,supervisor_id\ne1,Jane,\ne2,Tom,e1\n");
    REQUIRE(syn_3col.has_value());
    CHECK(syn_3col->has_distinct_ids());
    CHECK(syn_3col->size() == 2);

    // Semantic errors report exact CSV line numbers.
    auto semantic_line = orgchart::load_csv_string(
        "employee,manager\n"
        "Joe,\n"
        "# comment\n"
        "Harry,MissingBoss\n");
    REQUIRE(!semantic_line.has_value());
    CHECK(semantic_line.error().line == 4);
    CHECK(semantic_line.error().message.find("line 4:") != std::string::npos);

    // Malformed CSV syntax errors.
    auto bad_quote = orgchart::load_csv_string("Joe,\n\"Harry,Joe\n");
    REQUIRE(!bad_quote.has_value());
    CHECK(bad_quote.error().line == 2);

    auto inner_quote = orgchart::load_csv_string("Joe,\nHar\"ry,Joe\n");
    REQUIRE(!inner_quote.has_value());
    CHECK(inner_quote.error().line == 2);

    auto trailing_after_quote = orgchart::load_csv_string("Joe,\n\"Harry\"x,Joe\n");
    REQUIRE(!trailing_after_quote.has_value());
    CHECK(trailing_after_quote.error().line == 2);

    auto bad_cols = orgchart::load_csv_string("Joe,\nHarry,Joe,Extra\n");
    REQUIRE(!bad_cols.has_value());
    CHECK(bad_cols.error().line == 2);

    auto one_col = orgchart::load_csv_string("OnlyOneColumn\n");
    REQUIRE(!one_col.has_value());
    CHECK(one_col.error().line == 1);

    auto four_col = orgchart::load_csv_string("a,b,c,d\n");
    REQUIRE(!four_col.has_value());
    CHECK(four_col.error().line == 1);

    // File loading: shipped CSV samples, missing file, and directory rejection.
    const auto data_dir = sample_data_dir();
    auto sample_file = orgchart::load_csv_file(data_dir / "sample.csv");
    REQUIRE(sample_file.has_value());
    CHECK(sample_file->size() == 5);

    auto company_file = orgchart::load_csv_file(data_dir / "company.csv");
    REQUIRE(company_file.has_value());
    CHECK(company_file->size() == 10);
    CHECK(company_file->has_distinct_ids());

    CHECK(!orgchart::load_csv_file(data_dir / "does_not_exist.csv").has_value());

    auto dir_as_file = orgchart::load_csv_file(data_dir);
    REQUIRE(!dir_as_file.has_value());
    CHECK(dir_as_file.error().message.find("directory") != std::string::npos);
}

void test_rendering_and_terminal_policy() {
    const auto chart = orgchart::OrgChart::default_sample();
    const auto harry_v = chart.find_by_name("Harry");
    REQUIRE(harry_v.size() == 1);
    const auto harry = harry_v.front();

    const orgchart::RenderOptions ascii_depth1{
        .format = orgchart::OutputFormat::Tree,
        .max_depth = 1,
        .use_ascii = true,
        .use_color = false,
    };
    const std::string tree_out = orgchart::render_subordinates(chart, harry, ascii_depth1);
    const std::string expected_tree =
        "Harry (3 subordinates: 2 direct, 1 indirect)\n"
        "|-- Chang\n"
        "`-- Mary (+1 more report)\n";
    CHECK(tree_out == expected_tree);

    CHECK(orgchart::render_subordinates(
              chart, harry, {.format = orgchart::OutputFormat::List, .max_depth = 0})
              .empty());
    CHECK(orgchart::render_subordinates(
              chart, harry, {.format = orgchart::OutputFormat::List, .max_depth = 1}) ==
          "Chang\nMary\n");
    CHECK(orgchart::render_all(
              chart, {.format = orgchart::OutputFormat::List, .max_depth = 0}) == "Joe\n");
    CHECK(orgchart::render_all(
              chart, {.format = orgchart::OutputFormat::List, .max_depth = 2}) ==
          "Joe\nHarry\nChang\nMary\n");

    const std::string json_d0 = orgchart::render_subordinates(
        chart, harry, {.format = orgchart::OutputFormat::Json, .max_depth = 0});
    CHECK(json_d0.find("\"direct_reports\": 2") != std::string::npos);
    CHECK(json_d0.find("\"total_subordinates\": 3") != std::string::npos);
    CHECK(json_d0.find("\"max_depth\": 0") != std::string::npos);
    CHECK(json_d0.find("\"shown_subordinates\": 0") != std::string::npos);
    CHECK(json_d0.find("\"truncated\": true") != std::string::npos);
    CHECK(json_d0.find("\"subordinates\": []") != std::string::npos);

    const std::string json_d1 = orgchart::render_subordinates(
        chart, harry, {.format = orgchart::OutputFormat::Json, .max_depth = 1});
    CHECK(json_d1.find("\"total_subordinates\": 3") != std::string::npos);
    CHECK(json_d1.find("\"shown_subordinates\": 2") != std::string::npos);
    CHECK(json_d1.find("\"truncated\": true") != std::string::npos);
    CHECK(json_d1.find("Alfonse") == std::string::npos);

    const std::string json_d2 = orgchart::render_subordinates(
        chart, harry, {.format = orgchart::OutputFormat::Json, .max_depth = 2});
    CHECK(json_d2.find("\"shown_subordinates\": 3") != std::string::npos);
    CHECK(json_d2.find("\"truncated\": false") != std::string::npos);

    // Continuation guide ("|   " and Unicode vertical bar) when a non-last child has children.
    orgchart::OrgChart::Builder branch_builder;
    branch_builder.add("Root")
        .add("FirstMgr", "Root")
        .add("LeafA", "FirstMgr")
        .add("SecondMgr", "Root")
        .add("LeafB", "SecondMgr");
    auto branch_built = branch_builder.build();
    REQUIRE(branch_built.has_value());
    const auto& branch_chart = *branch_built;
    const std::string ascii_cont = orgchart::render_all(
        branch_chart, {.format = orgchart::OutputFormat::Tree, .use_ascii = true});
    const std::string expected_ascii_cont =
        "Root (4 subordinates: 2 direct, 2 indirect)\n"
        "|-- FirstMgr\n"
        "|   `-- LeafA\n"
        "`-- SecondMgr\n"
        "    `-- LeafB\n";
    CHECK(ascii_cont == expected_ascii_cont);

    const std::string utf8_cont = orgchart::render_all(
        branch_chart, {.format = orgchart::OutputFormat::Tree, .use_ascii = false});
    CHECK(utf8_cont.find("\xe2\x94\x82   ") != std::string::npos);

    // Multi-root 3-column forest: consistent JSON ID schema and [id] badges in tree/chain.
    orgchart::OrgChart::Builder forest_builder;
    forest_builder.add_with_id("r1", "CEO One")
        .add_with_id("c1", "Dev One", "r1")
        .add_with_id("SameId", "SameId", "r1")
        .add_with_id("r2", "CEO Two");
    auto forest_built = forest_builder.build();
    REQUIRE(forest_built.has_value());
    const auto& forest = *forest_built;

    const std::string forest_tree =
        orgchart::render_all(forest, {.format = orgchart::OutputFormat::Tree, .use_ascii = true});
    CHECK(forest_tree.find("CEO One [r1] (2 subordinates: 2 direct, 0 indirect)\n") !=
          std::string::npos);
    CHECK(forest_tree.find("|-- Dev One [c1]\n") != std::string::npos);
    CHECK(forest_tree.find("\nCEO Two [r2] (0 subordinates)\n") != std::string::npos);

    const std::string forest_json =
        orgchart::render_all(forest, {.format = orgchart::OutputFormat::Json});
    CHECK(forest_json.starts_with("[\n"));
    CHECK(forest_json.find("\"id\": \"r1\"") != std::string::npos);
    CHECK(forest_json.find("\"manager_id\": null") != std::string::npos);
    CHECK(forest_json.find("\"id\": \"SameId\"") != std::string::npos);
    CHECK(forest_json.find("\"manager_id\": \"r1\"") != std::string::npos);

    const auto c1 = forest.find_by_id("c1");
    REQUIRE(c1.has_value());
    const std::string chain_json =
        orgchart::render_chain(forest, *c1, {.format = orgchart::OutputFormat::Json});
    CHECK(chain_json.find("\"id\": \"c1\"") != std::string::npos);
    CHECK(chain_json.find("\"chain\": [\"Dev One\", \"CEO One\"]") != std::string::npos);
    CHECK(chain_json.find("\"chain_ids\": [\"c1\", \"r1\"]") != std::string::npos);

    const std::string chain_utf8 =
        orgchart::render_chain(forest, *c1, {.format = orgchart::OutputFormat::List, .use_ascii = false});
    CHECK(chain_utf8 == "Dev One [c1] \xe2\x86\x92 CEO One [r1]\n");

    const std::string colored = orgchart::render_subordinates(
        chart, harry, {.format = orgchart::OutputFormat::Tree, .use_ascii = true, .use_color = true});
    CHECK(colored.find("\x1b[") != std::string::npos);
    CHECK(colored.find("\x1b[0m") != std::string::npos);

    // RFC 8259 JSON escaping: control chars, valid UTF-8 preserved, invalid bytes -> \ufffd.
    CHECK(orgchart::json_quote("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\n\\u0001\"");
    CHECK(orgchart::json_quote("Jos\xc3\xa9") == "\"Jos\xc3\xa9\"");
    CHECK(orgchart::json_quote("Jos\xe9") == "\"Jos\\ufffd\"");

    // Color policy: --no-color, NO_COLOR, TERM=dumb, and TTY.
    CHECK(orgchart::should_use_color(false, {.stdout_is_tty = true}));
    CHECK(!orgchart::should_use_color(true, {.stdout_is_tty = true}));
    CHECK(!orgchart::should_use_color(false, {.stdout_is_tty = false}));
    CHECK(!orgchart::should_use_color(false, {.stdout_is_tty = true, .no_color = true}));
    CHECK(!orgchart::should_use_color(false, {.stdout_is_tty = true, .dumb_term = true}));
}

void test_cli_end_to_end() {
    const orgchart::TerminalEnv non_tty{.stdout_is_tty = false, .utf8_locale = true};

    auto invoke = [&](std::vector<std::string_view> args, std::string stdin_data = {}) {
        std::istringstream in(stdin_data);
        std::ostringstream out;
        std::ostringstream err;
        const int code = orgchart::run_cli(args, in, out, err, non_tty);
        return std::tuple{code, out.str(), err.str()};
    };

    {
        const auto [code, out, err] = invoke({"Harry"});
        CHECK(code == 0);
        CHECK(out == "Chang\nMary\nAlfonse\n");
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"--help"});
        CHECK(code == 0);
        CHECK(out.find("Usage:") != std::string::npos);
        CHECK(out.find("Examples:") != std::string::npos);
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"Alfonse"});
        CHECK(code == 0);
        CHECK(out.empty());
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"Alfosne"});
        CHECK(code == 1);
        CHECK(out.empty());
        CHECK(err.find("Did you mean 'Alfonse'?") != std::string::npos);
    }
    {
        const auto [code, out, err] = invoke({"-f-", "Harry"}, "employee,manager\n");
        CHECK(code == 1);
        CHECK(out.empty());
        CHECK(err.find("org chart is empty") != std::string::npos);
    }
    // 3-column CSV: ambiguity reporting (including truncation cap), ID precedence, and JSON IDs.
    {
        const std::string csv =
            "id,name,manager_id\n"
            "e1,CEO,\n"
            "e2,Chris Chen,e1\n"
            "e3,Chris Chen,e1\n"
            "e4,e2,e3\n"
            "e5,Report,e2\n";
        const auto [code_ambig, out_ambig, err_ambig] = invoke({"Chris Chen", "-f", "-"}, csv);
        CHECK(code_ambig == 1);
        CHECK(out_ambig.empty());
        CHECK(err_ambig.find("ambiguous") != std::string::npos);

        // Querying "e2" resolves ID e2 (whose subordinate is Report), not the employee named "e2".
        const auto [code_id, out_id, err_id] = invoke({"e2", "-f-"}, csv);
        CHECK(code_id == 0);
        CHECK(out_id == "Report\n");
        CHECK(err_id.empty());

        const auto [code_rt, out_rt, err_rt] =
            invoke({"--reports-to", "--json", "e5", "e2", "-f", "-"}, csv);
        CHECK(code_rt == 0);
        CHECK(out_rt.find("\"employee_id\": \"e5\"") != std::string::npos);
        CHECK(out_rt.find("\"manager_id\": \"e2\"") != std::string::npos);
        CHECK(out_rt.find("\"reports_to\": true") != std::string::npos);
        CHECK(err_rt.empty());

        // Ambiguous names with >5 matches truncate cleanly.
        const std::string many_dups =
            "id,name,manager_id\n"
            "r0,CEO,\n"
            "a1,Sam,r0\na2,Sam,r0\na3,Sam,r0\na4,Sam,r0\na5,Sam,r0\na6,Sam,r0\na7,Sam,r0\n";
        const auto [code_many, out_many, err_many] = invoke({"Sam", "-f-"}, many_dups);
        CHECK(code_many == 1);
        CHECK(out_many.empty());
        CHECK(err_many.find("... and 2 more") != std::string::npos);
    }
    // Chain, --all, and --reports-to modes.
    {
        const auto [code, out, err] = invoke({"--chain=Alfonse", "--ascii"});
        CHECK(code == 0);
        CHECK(out == "Alfonse -> Mary -> Harry -> Joe\n");
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"--chain", "--json", "Alfonse"});
        CHECK(code == 0);
        CHECK(out.find("\"chain\": [\"Alfonse\", \"Mary\", \"Harry\", \"Joe\"]") != std::string::npos);
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"--all", "--depth", "1"});
        CHECK(code == 0);
        CHECK(out == "Joe\nHarry\n");
        CHECK(err.empty());
    }
    {
        const auto [code, out, err] = invoke({"--reports-to", "Alfonse", "Harry", "--json"});
        CHECK(code == 0);
        CHECK(out.find("\"reports_to\": true") != std::string::npos);
        CHECK(out.find("\"levels\": 2") != std::string::npos);
        CHECK(err.empty());
    }
    // End-of-flags sentinel '--' works uniformly across all modes.
    {
        const std::string csv = "-Root,\n-Child,-Root\n";
        const auto [c1, o1, e1] = invoke({"-f-", "--", "-Root"}, csv);
        CHECK(c1 == 0 && o1 == "-Child\n" && e1.empty());

        const auto [c2, o2, e2] = invoke({"--chain", "--ascii", "-f-", "--", "-Child"}, csv);
        CHECK(c2 == 0 && o2 == "-Child -> -Root\n" && e2.empty());

        const auto [c3, o3, e3] = invoke({"--reports-to", "-f-", "--", "-Child", "-Root"}, csv);
        CHECK(c3 == 0 && o3.starts_with("Yes:") && e3.empty());
    }
    // Usage error edge cases (exit code 2).
    {
        CHECK(std::get<0>(invoke({})) == 2);
        CHECK(std::get<0>(invoke({""})) == 2);
        CHECK(std::get<0>(invoke({"--bogus"})) == 2);
        CHECK(std::get<0>(invoke({"--file=", "Harry"})) == 2);
        CHECK(std::get<0>(invoke({"-f", "", "Harry"})) == 2);
        CHECK(std::get<0>(invoke({"Harry", "--depth", "-1"})) == 2);
        CHECK(std::get<0>(invoke({"--chain"})) == 2);
        CHECK(std::get<0>(invoke({"--chain="})) == 2);
        CHECK(std::get<0>(invoke({"--chain=Alfonse", "--chain=Harry"})) == 2);
        CHECK(std::get<0>(invoke({"--chain", ""})) == 2);
        CHECK(std::get<0>(invoke({"--chain", "Harry", "--depth", "1"})) == 2);
        CHECK(std::get<0>(invoke({"--chain", "Harry", "--tree"})) == 2);
        CHECK(std::get<0>(invoke({"--reports-to"})) == 2);
        CHECK(std::get<0>(invoke({"--reports-to", "Alfonse"})) == 2);
        CHECK(std::get<0>(invoke({"--reports-to", "Alfonse", "Harry", "--depth", "1"})) == 2);
        CHECK(std::get<0>(invoke({"--reports-to", "Alfonse", "Harry", "--tree"})) == 2);
        CHECK(std::get<0>(invoke({"--all", "--chain", "Harry"})) == 2);

        const auto [extra_code, extra_out, extra_err] = invoke({"Chris", "Chen"});
        CHECK(extra_code == 2);
        CHECK(extra_out.empty());
        CHECK(extra_err.find("quote names containing spaces") != std::string::npos);
    }
    {
        const std::string dir_str = sample_data_dir().string();
        const auto [code, out, err] = invoke({"-f", dir_str, "Harry"});
        CHECK(code == 1);
        CHECK(out.empty());
        CHECK(err.find("directory") != std::string::npos);
    }
    {
        const std::string csv_path = (sample_data_dir() / "company.csv").string();
        const auto [code, out, err] = invoke({"-f", csv_path, "e04"});
        CHECK(code == 0);
        CHECK(out == "Rachel Okafor\nBen Lindqvist\n");
        CHECK(err.empty());
    }
}

void test_randomized_malformed_inputs() {
    using namespace std::string_view_literals;

    // Exercise CSV loading, JSON serialization, fuzzy search, and CLI parsing on
    // pseudo-random byte streams including embedded NULs and invalid UTF-8.
    std::mt19937 rng(303);
    constexpr std::string_view kChars = "abc, \"#\r\n-\t\x00\xC3\xA9\xE0\x80\xFF"sv;
    static_assert(kChars.size() == 17);
    const auto chart = orgchart::OrgChart::default_sample();

    for (int i = 0; i < 300; ++i) {
        const std::size_t len = rng() % 64U;
        std::string payload;
        payload.reserve(len);
        for (std::size_t j = 0; j < len; ++j) {
            payload.push_back(kChars[rng() % kChars.size()]);
        }

        auto csv_res = orgchart::load_csv_string(payload);
        if (csv_res.has_value()) {
            const auto rendered =
                orgchart::render_all(*csv_res, {.format = orgchart::OutputFormat::Json});
            CHECK(!rendered.empty());
        }

        const auto suggestions = chart.suggest_names(payload, 3);
        CHECK(suggestions.size() <= 3);

        const std::array<std::string_view, 3> cli_args = {
            std::string_view{payload}.substr(0, std::min<std::size_t>(payload.size(), 8)),
            std::string_view{payload}.substr(
                std::min<std::size_t>(payload.size(), 8),
                std::min<std::size_t>(payload.size() > 8 ? payload.size() - 8 : 0, 8)),
            "--json",
        };
        auto cli_res = orgchart::parse_cli_args(cli_args);
        (void)cli_res;
    }
}

} // namespace

int main() {
    const std::array<std::pair<std::string_view, void (*)()>, 11> suites = {{
        {"default_sample", test_default_sample},
        {"empty_and_single_node", test_empty_and_single_node_charts},
        {"validation_and_cycles", test_validation_and_cycle_detection},
        {"forest_and_duplicate_names", test_forest_and_duplicate_names},
        {"fuzzy_and_utf8", test_fuzzy_matching_and_utf8},
        {"deep_chain_stack_safety", test_deep_chain_stack_safety},
        {"random_forests_vs_bfs", test_random_forests_against_reference_bfs},
        {"csv_loader", test_csv_loader},
        {"rendering_and_terminal", test_rendering_and_terminal_policy},
        {"cli_end_to_end", test_cli_end_to_end},
        {"randomized_malformed_inputs", test_randomized_malformed_inputs},
    }};

    for (const auto& [name, fn] : suites) {
        const int before = g_failures;
        fn();
        const bool ok = (g_failures == before);
        const std::string line = std::format("[{}] {}\n", ok ? "PASS" : "FAIL", name);
        std::fwrite(line.data(), 1, line.size(), ok ? stdout : stderr);
    }

    if (g_failures == 0) {
        const std::string summary =
            std::format("All {} suites passed ({} assertions).\n", suites.size(), g_assertions);
        std::fwrite(summary.data(), 1, summary.size(), stdout);
        return 0;
    }
    const std::string summary =
        std::format("{} of {} assertions failed.\n", g_failures, g_assertions);
    std::fwrite(summary.data(), 1, summary.size(), stderr);
    return 1;
}
