// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Drive wire::output_traversal with a structural writer that prints each
// operation: records in the key order the writer selects, a dynamic map in
// sorted key order, and a traversal that resumes after a refused operation.

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/output.hpp>

#include <boost/describe.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wire = webcpp::wire;

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace

template <>
inline constexpr std::string_view wire::field_name<&file_entry::size> = "length";

namespace {

struct binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
};

// tag::writer[]
// A structural writer: every operation prints one line, indented by depth, and
// reports whether it was accepted. All operations return the same type.
class print_writer {
    wire::key_order order_;
    std::size_t budget_;
    std::size_t depth_{};

    // Accept an operation while the budget lasts; a refused one changes nothing.
    bool step(std::string_view what, std::string const& detail, int nesting) {
        if (budget_ == 0) {
            std::cout << "refused " << what << '\n';
            return false;
        }
        --budget_;
        if (nesting < 0) {
            --depth_;
        }
        std::cout << std::string(2 * depth_, ' ') << what;
        if (!detail.empty()) {
            std::cout << ' ' << detail;
        }
        std::cout << '\n';
        if (nesting > 0) {
            ++depth_;
        }
        return true;
    }

    static std::string size_text(std::optional<std::size_t> size) {
        return size ? std::to_string(*size) : "unsized";
    }

public:
    explicit print_writer(wire::key_order order,
                          std::size_t budget = std::numeric_limits<std::size_t>::max())
        : order_(order), budget_(budget) {}

    // Raise the budget of a writer that refused an operation.
    void allow(std::size_t operations) { budget_ = operations; }

    // Records follow one of the schema's precomputed permutations.
    [[nodiscard]] wire::key_order record_order() const { return order_; }

    // Dynamic map entries are sorted by pointer, without changing the map.
    [[nodiscard]] static bool map_key_less(std::string const& a, std::string const& b) {
        return wire::compare_bytes(a, b) < 0;
    }

    bool begin_record(std::size_t count) { return step("begin_record", std::to_string(count), 1); }

    bool field(std::string_view key) { return step("field", std::string(key), 0); }

    bool end_record() { return step("end_record", {}, -1); }

    bool begin_sequence(std::optional<std::size_t> size) {
        return step("begin_sequence", size_text(size), 1);
    }

    bool end_sequence() { return step("end_sequence", {}, -1); }

    bool begin_map(std::optional<std::size_t> size) {
        return step("begin_map", size_text(size), 1);
    }

    bool map_key(std::string const& key) { return step("map_key", key, 0); }

    bool end_map() { return step("end_map", {}, -1); }

    template <class T>
    bool leaf(T const& value) {
        if constexpr (std::same_as<T, std::string>) {
            return step("leaf", '"' + value + '"', 0);
        } else {
            return step("leaf", std::to_string(value), 0);
        }
    }
};

// end::writer[]

}  // namespace

int main() {
    // tag::traverse[]
    manifest const value{
        .files = {{.name = "demo", .size = 42}},
        .tags = {{"origin", "upload"}, {"kind", "archive"}},
    };
    std::cout << "manifest, declaration order:\n";
    print_writer writer(wire::key_order::declaration);
    // Each successful call submits exactly one operation to the writer.
    wire::output_traversal<manifest, binding> traversal(value);
    while (!traversal.done() && traversal(writer)) {
    }
    // end::traverse[]

    // tag::orders[]
    std::cout << "file_entry, bytewise order:\n";
    file_entry const entry{.name = "demo", .size = 42};
    print_writer bytewise(wire::key_order::bytewise);
    wire::output_traversal<file_entry, binding> sorted(entry);
    while (!sorted.done() && sorted(bytewise)) {
    }
    // end::orders[]

    // tag::resume[]
    std::cout << "file_entry, two operations per call:\n";
    print_writer limited(wire::key_order::declaration, 2);
    wire::output_traversal<file_entry, binding> resumable(entry);
    while (!resumable.done()) {
        if (!resumable(limited)) {
            // The refused operation was not consumed: the next call submits it again.
            limited.allow(2);
        }
    }
    // end::resume[]
}
