// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Describe a record once, rename one member for every format, let one format
// rename another member again, print the key orders a writer can select and
// reach a member by its declaration index.

#include <webcpp/wire/schema.hpp>

#include <boost/describe.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <type_traits>

namespace wire = webcpp::wire;

// tag::record[]
namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

}  // namespace

// Every format writes and matches "length" for this member, unless it has its own override.
template <>
inline constexpr std::string_view wire::field_name<&file_entry::size> = "length";
// end::record[]

// tag::binding[]
namespace {

// A binding states which leaves a format admits.
struct plain_format {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t>;
};

// A format may rename a member again for itself: its override wins over wire::field_name.
struct renaming_format : plain_format {
    template <auto Member>
    static constexpr std::string_view override_name{};
};

}  // namespace

template <>
constexpr std::string_view renaming_format::override_name<&file_entry::name> = "path";
// end::binding[]

namespace {

char const* name(wire::key_order order) {
    switch (order) {
        case wire::key_order::declaration: return "declaration ";
        case wire::key_order::bytewise: return "bytewise    ";
        case wire::key_order::length_first: return "length_first";
    }
    return "?";
}

// tag::orders[]
template <class Binding>
void print_orders(char const* label) {
    using schema = wire::record_schema<file_entry, Binding>;
    static_assert(schema::unique, "two members resolve to the same key");
    static_assert(wire::source_for<file_entry, Binding>, "a member has no leaf in the binding");
    std::cout << label << '\n';
    for (auto const order :
         {wire::key_order::declaration, wire::key_order::bytewise, wire::key_order::length_first}) {
        std::cout << "  " << name(order);
        // A permutation of declaration indices, computed at compile time.
        for (std::size_t const i : schema::permutation(order)) {
            std::cout << ' ' << schema::declared[i];
        }
        std::cout << '\n';
    }
}

// end::orders[]

}  // namespace

int main() {
    print_orders<plain_format>("plain_format:");
    print_orders<renaming_format>("renaming_format:");

    // tag::lookup[]
    using schema = wire::record_schema<file_entry, plain_format>;
    std::cout << "find(\"length\") = " << schema::find("length") << '\n';
    std::cout << "find(\"size\") = " << schema::find("size") << " (npos = " << schema::npos
              << ")\n";
    file_entry entry{.name = "demo", .size = 42};
    schema::visit(entry, schema::find("length"), [](auto& member) {
        if constexpr (std::same_as<std::remove_cvref_t<decltype(member)>, std::uint64_t>) {
            member += 1;
        }
    });
    std::cout << "after visit: " << entry.name << ' ' << entry.size << '\n';
    // end::lookup[]
}
