// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Schema discovery, name precedence, collisions and precomputed orders.

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <forward_list>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace wire = webcpp::wire;
using namespace std::string_view_literals;

namespace {
namespace model {
struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct single {
    int value{};
};
BOOST_DESCRIBE_STRUCT(single, (), (value))

struct pair {
    int a{};
    int b{};
};
BOOST_DESCRIBE_STRUCT(pair, (), (a, b))

struct collides {
    int a{};
    int b{};
};
BOOST_DESCRIBE_STRUCT(collides, (), (a, b))

struct keys {
    int zero{};
    int empty{};
    int high{};
};
BOOST_DESCRIBE_STRUCT(keys, (), (zero, empty, high))

struct hidden {
    int visible{};

private:
    int secret_{};
    BOOST_DESCRIBE_CLASS(hidden, (), (visible), (), (secret_))
};

struct cycle {
    std::vector<cycle> children;
};
BOOST_DESCRIBE_STRUCT(cycle, (), (children))
}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::pair::a> = "a\0"sv;
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::pair::b> = "a\xff"sv;
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::collides::b> = "a";
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::keys::zero> = "a\0b"sv;
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::keys::empty> = ""sv;
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::keys::high> = "\xff"sv;

namespace {

/** A binding with integer and string leaves and no format override. */
struct plain {
    template <class T>
    static constexpr bool leaf =
        std::same_as<T, std::string> || std::same_as<T, std::uint64_t> || std::same_as<T, int>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
};

struct unsized_map : std::map<std::string, int> {
    [[nodiscard]] std::size_t size() const = delete;
};

struct counted : plain {
    static constexpr bool sized_ranges_only = true;
};

struct short_keys : plain {
    static consteval bool valid_name(std::string_view name) { return name.size() <= 4; }
};

/** A binding whose own override wins over the shared name. */
struct renaming : short_keys {
    template <auto Member>
    static constexpr std::string_view override_name = {};
};
}  // namespace

template <>
constexpr std::string_view renaming::override_name<&model::file_entry::size> = "len";

int main() {
    using schema = wire::record_schema<model::file_entry, plain>;
    static_assert(schema::count == 2);
    static_assert(schema::declared[0] == "name" && schema::declared[1] == "length");
    static_assert(schema::unique);
    // Bencode order: "length" < "name". Deterministic CBOR order: "name" (4) < "length" (6).
    static_assert(schema::permutation(wire::key_order::bytewise)[0] == 1);
    static_assert(schema::permutation(wire::key_order::length_first)[0] == 0);
    static_assert(schema::permutation(wire::key_order::declaration)[0] == 0);
    static_assert(schema::find("length") == 1 && schema::find("name") == 0 &&
                  schema::find("size") == schema::npos);

    using one = wire::record_schema<model::single, plain>;
    static_assert(one::find("value") == 0 && one::find("values") == one::npos);
    using two = wire::record_schema<model::pair, plain>;
    static_assert(two::find("a\0"sv) == 0 && two::find("a\xff"sv) == 1);
    static_assert(two::find("a") == two::npos && two::find("a\0b"sv) == two::npos);
    static_assert(wire::record_schema<model::collides, plain>::find("a") == 1);

    // Precedence: a format override, then the shared name, then the identifier.
    using renamed = wire::record_schema<model::file_entry, renaming>;
    static_assert(renamed::declared[1] == "len");

    // The format sees the final key, including overrides that repair a shared name.
    static_assert(!wire::source_for<model::file_entry, short_keys>);
    static_assert(!wire::destination_for<std::vector<model::file_entry>, short_keys>);
    static_assert(!wire::source_for<std::map<std::string, model::file_entry>, short_keys>);
    static_assert(wire::source_for<model::file_entry, renaming>);
    static_assert(wire::destination_for<model::file_entry, renaming>);

    // Only bindings requiring counts reject a sequence of unknown length.
    using unsized = std::forward_list<int>;
    static_assert(wire::source_for<unsized, plain>);
    static_assert(!wire::source_for<unsized, counted>);
    static_assert(wire::source_for<unsized_map, plain>);
    static_assert(!wire::source_for<unsized_map, counted>);
    static_assert(!wire::source_for<std::vector<unsized>, counted>);
    static_assert(!wire::source_for<std::map<std::string, unsized>, counted>);
    static_assert(wire::source_for<std::map<std::string, std::vector<int>>, counted>);

    // A post-rename collision makes the schema ineligible.
    static_assert(!wire::record_schema<model::collides, plain>::unique);
    static_assert(!wire::source_for<model::collides, plain>);
    static_assert(wire::source_for<model::file_entry, plain>);
    static_assert(wire::destination_for<std::vector<model::file_entry>, plain>);
    static_assert(wire::destination_for<std::map<std::string, model::file_entry>, plain>);

    // Embedded zeroes, an explicit empty name and high bytes keep their meaning.
    using key_schema = wire::record_schema<model::keys, plain>;
    static_assert(key_schema::declared[0].size() == 3 && key_schema::declared[1].empty() &&
                  key_schema::declared[1].data() != nullptr);
    constexpr auto const& bytewise = key_schema::permutation(wire::key_order::bytewise);
    static_assert(key_schema::declared[bytewise[0]].empty());
    static_assert(key_schema::declared[bytewise[2]] == "\xff"sv);
    static_assert(key_schema::find(""sv) == 1 && key_schema::find("a\0b"sv) == 0 &&
                  key_schema::find("a"sv) == key_schema::npos);

    // Private described members, cycles and unsupported leaves are rejected.
    static_assert(!wire::source_for<model::hidden, plain>);
    static_assert(!wire::source_for<model::cycle, plain>);
    static_assert(!wire::source_for<std::vector<double>, plain>);
    static_assert(!wire::source_for<std::map<int, int>, plain>);

    BOOST_TEST_EQ(schema::find("length"), 1u);
    return boost::report_errors();
}
