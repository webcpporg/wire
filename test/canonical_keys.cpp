// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <optional>
#include <string_view>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {

// Declaration order deliberately differs from the sorted input order.
struct record {
    int b{};
    int a{};
    bool operator==(record const&) const = default;
};
BOOST_DESCRIBE_STRUCT(record, (), (b, a))

struct node {
    std::array<std::string_view, 2> keys{};
    std::size_t* reads{};
    int value{};
};

struct ordered_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, int>;

    static constexpr std::optional canonical_record_order = wire::key_order::bytewise;

    static std::optional<std::size_t> entry_count(node const& map) { return map.keys.size(); }

    template <class F>
    static void each_entry(node const& map, F&& visit, error_code& /*ec*/) {
        int value = 40;
        for (auto const key : map.keys) {
            if (!visit(key, node{.reads = map.reads, .value = value})) {
                return;
            }
            ++value;
        }
    }

    static std::optional<std::string_view> record_key(std::string_view key, error_code& /*ec*/) {
        return key;
    }

    static void read_leaf(node const& field, int& out, error_code& /*ec*/) {
        ++*field.reads;
        out = field.value;
    }
};

void canonical_name_mismatch() {
    std::size_t reads = 0;
    record const previous{.b = 10, .a = 20};
    record out = previous;
    error_code ec;
    // Both keys are sorted and the count is exact. Reject the second name
    // before reading its value or publishing the first field.
    node const changed{.keys = {"a", "c"}, .reads = &reads};
    wire::project<ordered_binding>(changed, out, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
    BOOST_TEST_EQ(reads, 1u);
    BOOST_TEST(out == previous);

    node const correct{.keys = {"a", "b"}, .reads = &reads};
    wire::project<ordered_binding>(correct, out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(reads, 3u);
    BOOST_TEST(out == (record{.b = 41, .a = 40}));
}

}  // namespace

int main() {
    canonical_name_mismatch();
    return boost::report_errors();
}
