// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through BSON: exact bytes with an explicit int64 width
// (std::uint64_t) and an explicit int32 width (std::int32_t), written by hand
// from BSON 1.1 and cross-checked against a small length-computing builder;
// direct typed parsing, views with projection, the Wire cursor driving
// wire::typed_reader, the pull serializer one byte at a time; declaration
// order of records and iteration order of maps preserved, the optional
// bytewise map order; and the BSON codes of closed records and integer
// ranges.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/bson.hpp>
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using boost::system::error_code;
using conformance::bytes;
using conformance::file_entry;
using conformance::hex;
using conformance::hex_of;
using conformance::manifest;

namespace {

/** The entry with an int32 length. */
struct file_entry32 {
    std::string name;
    std::int32_t size{};
    bool operator==(file_entry32 const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry32, (), (name, size))

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry32::size> = "length";

namespace {

// Written by hand from BSON 1.1. A document is an int32 total length, its
// elements and 0x00; an element is a type byte, a cstring name and a value; a
// string is an int32 length counting its 0x00, the bytes and 0x00.
//   36 = 4 + (1 + 5 + 4 + 5) + (1 + 7 + 8) + 1
constexpr std::string_view entry_hex =
    "24 00 00 00"
    " 02 6e 61 6d 65 00 05 00 00 00 64 65 6d 6f 00"
    " 12 6c 65 6e 67 74 68 00 2a 00 00 00 00 00 00 00"
    " 00";

//   32 = 4 + (1 + 5 + 4 + 5) + (1 + 7 + 4) + 1
constexpr std::string_view entry32_hex =
    "20 00 00 00"
    " 02 6e 61 6d 65 00 05 00 00 00 64 65 6d 6f 00"
    " 10 6c 65 6e 67 74 68 00 2a 00 00 00"
    " 00";

// {"files": [entry, {"name": "x", "length": 7}], "tags": {"k": "v"}}
//   second entry 33 = 4 + (1 + 5 + 4 + 2) + (1 + 7 + 8) + 1
//   array 80 = 4 + (1 + 2 + 36) + (1 + 2 + 33) + 1
//   tags 14 = 4 + (1 + 2 + 4 + 2) + 1
//   root 112 = 4 + (1 + 6 + 80) + (1 + 5 + 14) + 1
constexpr std::string_view manifest_hex =
    "70 00 00 00"
    " 04 66 69 6c 65 73 00"
    " 50 00 00 00"
    " 03 30 00"
    " 24 00 00 00 02 6e 61 6d 65 00 05 00 00 00 64 65 6d 6f 00"
    " 12 6c 65 6e 67 74 68 00 2a 00 00 00 00 00 00 00 00"
    " 03 31 00"
    " 21 00 00 00 02 6e 61 6d 65 00 02 00 00 00 78 00"
    " 12 6c 65 6e 67 74 68 00 07 00 00 00 00 00 00 00 00"
    " 00"
    " 03 74 61 67 73 00"
    " 0e 00 00 00 02 6b 00 02 00 00 00 76 00 00"
    " 00";

// The cross-check: a builder that computes every length from the grammar.
bytes cat(std::initializer_list<bytes> parts) {
    bytes out;
    for (auto const& p : parts) {
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

bytes le(std::uint64_t v, std::size_t n) {
    bytes out;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xffU));
    }
    return out;
}

bytes cstring(std::string_view s) {
    auto out = conformance::to_bytes(s);
    out.push_back(std::byte{0});
    return out;
}

bytes str(std::string_view s) {
    return cat({le(s.size() + 1, 4), cstring(s)});
}

bytes element(unsigned type, std::string_view name, bytes const& value) {
    return cat({{static_cast<std::byte>(type)}, cstring(name), value});
}

bytes document(std::initializer_list<bytes> elements) {
    auto const body = cat(elements);
    return cat({le(body.size() + 5, 4), body, {std::byte{0}}});
}

bytes built_entry(std::string_view name, std::uint64_t length) {
    return document({element(0x02, "name", str(name)), element(0x12, "length", le(length, 8))});
}

bytes encoded(auto const& value, bson::serialize_options const& options = {}) {
    error_code ec;
    bson::format const format{
        .limits = options.limits,
        .maps = options.maps,
        .resource = options.resource,
    };
    auto out =
        conformance::to_bytes(conformance::fixture(webcpp::codecs::encode(format, value), ec));
    BOOST_TEST(!ec);
    return out;
}

template <class T>
T parsed(bytes const& in, error_code& ec) {
    T out{};
    ec = webcpp::codecs::decode_into(bson::format(), bson::byte_view(in), out).error();
    return out;
}

template <class T>
T projected(bytes const& in, error_code& ec) {
    T out{};
    auto doc = bson::parse_view(in);
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    bson::adapters::project(doc->root(), out, ec);
    return out;
}

/** The Wire cursor's events drive the shared typed reader. */
template <class T>
T pumped(bytes const& in, error_code& ec) {
    T out{};
    bson::wire_cursor events(bson::byte_view(in), ec);
    if (ec) {
        return out;
    }
    bson::adapters::typed_reader<T> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = bson::errc::incomplete_document;
    }
    return out;
}

void cross_check() {
    BOOST_TEST_EQ(hex_of(built_entry("demo", 42)), entry_hex);
    BOOST_TEST_EQ(
        hex_of(document({element(0x02, "name", str("demo")), element(0x10, "length", le(42, 4))})),
        entry32_hex);
    auto const files = document(
        {element(0x03, "0", built_entry("demo", 42)), element(0x03, "1", built_entry("x", 7))});
    auto const tags = document({element(0x02, "k", str("v"))});
    BOOST_TEST_EQ(hex_of(document({element(0x04, "files", files), element(0x03, "tags", tags)})),
                  manifest_hex);
}

void exact_bytes() {
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_entry())), entry_hex);
    BOOST_TEST_EQ(hex_of(encoded(file_entry32{.name = "demo", .size = 42})), entry32_hex);
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_manifest())), manifest_hex);
}

void typed_recovery() {
    error_code ec;
    BOOST_TEST(parsed<file_entry>(hex(entry_hex), ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(hex(entry_hex), ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<manifest>(hex(manifest_hex), ec) == conformance::demo_manifest());
    BOOST_TEST(!ec);
    BOOST_TEST(projected<manifest>(hex(manifest_hex), ec) == conformance::demo_manifest());
    BOOST_TEST(!ec);
    // Each width reads back into its own type, and an int32 into the uint64 member exactly.
    file_entry32 const narrow{.name = "demo", .size = 42};
    BOOST_TEST(parsed<file_entry32>(hex(entry32_hex), ec) == narrow);
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<file_entry>(hex(entry32_hex), ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
}

void events_and_views() {
    error_code ev;
    error_code vw;
    auto const from_events = pumped<manifest>(hex(manifest_hex), ev);
    auto const from_view = projected<manifest>(hex(manifest_hex), vw);
    BOOST_TEST(!ev);
    BOOST_TEST(!vw);
    BOOST_TEST(from_events == from_view);
    BOOST_TEST(from_events == conformance::demo_manifest());
    BOOST_TEST(pumped<file_entry32>(hex(entry32_hex), ev) == (file_entry32{"demo", 42}));
    BOOST_TEST(!ev);
}

void pull_serializer() {
    auto const m = conformance::demo_manifest();
    bson::serializer sr;
    sr.reset(&m);
    error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    BOOST_TEST_EQ(reads, hex(manifest_hex).size());
    BOOST_TEST_EQ(hex_of(out), manifest_hex);
}

void ordering() {
    // Records keep declaration order: "name" before "length", never sorted.
    BOOST_TEST_LT(hex_of(encoded(conformance::demo_entry())).find("02 6e 61 6d 65"),
                  hex_of(encoded(conformance::demo_entry())).find("12 6c 65 6e 67 74 68"));
    // Maps keep their iteration order by default: here the map's own order is descending.
    std::map<std::string, std::string, std::greater<>> const descending{{"a", "1"}, {"b", "2"}};
    auto const iterated = document({element(0x02, "b", str("2")), element(0x02, "a", str("1"))});
    BOOST_TEST_EQ(hex_of(encoded(descending)), hex_of(iterated));
    error_code ec;
    BOOST_TEST(
        (parsed<std::map<std::string, std::string, std::greater<>>>(iterated, ec) == descending));
    BOOST_TEST(!ec);
    // The bytewise order is an explicit option, under which iteration no longer matters.
    auto const bytewise = document({element(0x02, "a", str("1")), element(0x02, "b", str("2"))});
    BOOST_TEST_EQ(hex_of(encoded(descending, {.maps = bson::map_order::bytewise})),
                  hex_of(bytewise));
    auto [forward, backward] = conformance::same_tags_two_ways();
    manifest const a{.files = {}, .tags = std::move(forward)};
    manifest const b{.files = {}, .tags = std::move(backward)};
    auto const sorted = document({
        element(0x04, "files", document({})),
        element(0x03, "tags",
                document({
                    element(0x02, "a", str("3")),
                    element(0x02, "b", str("2")),
                    element(0x02, "zz", str("1")),
                })),
    });
    BOOST_TEST_EQ(hex_of(encoded(a, {.maps = bson::map_order::bytewise})), hex_of(sorted));
    BOOST_TEST_EQ(hex_of(encoded(b, {.maps = bson::map_order::bytewise})), hex_of(sorted));
}

/** Every typed path fails with the same BSON code. */
void fails(bytes const& in, bson::errc expected) {
    error_code ec;
    (void)parsed<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)projected<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)pumped<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
}

void closed_records_and_overflow() {
    auto const name = element(0x02, "name", str("demo"));
    auto const length = element(0x12, "length", le(42, 8));
    fails(document({name}), bson::errc::missing_field);
    fails(document({name, length, element(0x10, "extra", le(1, 4))}), bson::errc::unknown_field);
    fails(document({name, length, element(0x02, "name", str("x"))}), bson::errc::duplicate_key);
    // An int64 -1 cannot be an unsigned size.
    fails(document({name, element(0x12, "length", le(~std::uint64_t{0}, 8))}),
          bson::errc::integer_overflow);
}

}  // namespace

int main() {
    cross_check();
    exact_bytes();
    typed_recovery();
    events_and_views();
    pull_serializer();
    ordering();
    closed_records_and_overflow();
    return boost::report_errors();
}
