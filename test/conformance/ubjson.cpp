// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through UBJSON: exact bytes with the library's minimal
// markers (counted containers, the smallest integer marker), written by hand
// from Draft 12; direct typed parsing, views with projection, the cursor
// driving wire::typed_reader, the pull serializer one byte at a time;
// declaration order of records and iteration order of maps; and the UBJSON
// codes of closed records and integer ranges.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/ubjson.hpp>
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <string_view>

namespace ub = webcpp::data_formats::ubjson;
namespace wire = webcpp::wire;
using boost::system::error_code;
using conformance::bytes;
using conformance::file_entry;
using conformance::hex;
using conformance::hex_of;
using conformance::manifest;

namespace {

// Draft 12: `{` `#` U 2 opens an object of two pairs, with no closing `}`.
// A key is a length (U n) and its bytes without the S marker; a string
// value is S, a length and the bytes; 42 takes U, the smallest marker.
constexpr std::string_view entry_hex =
    "7b 23 55 02"
    " 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f"
    " 55 06 6c 65 6e 67 74 68 55 2a";

// `[` `#` U 2 opens the counted array of the two entries.
constexpr std::string_view manifest_hex =
    "7b 23 55 02"
    " 55 05 66 69 6c 65 73 5b 23 55 02"
    " 7b 23 55 02 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 55 2a"
    " 7b 23 55 02 55 04 6e 61 6d 65 53 55 01 78 55 06 6c 65 6e 67 74 68 55 07"
    " 55 04 74 61 67 73 7b 23 55 01 55 01 6b 53 55 01 76";

bytes encoded(auto const& value) {
    error_code ec;
    auto const out = conformance::fixture(
        webcpp::codecs::encode(ub::format(), value, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    return conformance::to_bytes(out);
}

template <class T>
T parsed(bytes const& in, error_code& ec) {
    T out{};
    ec = webcpp::codecs::decode_into(ub::format(), ub::byte_view(in), out).error();
    return out;
}

template <class T>
T projected(bytes const& in, error_code& ec) {
    T out{};
    auto doc = ub::parse_view(ub::byte_view(in));
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    ub::adapters::project(doc->root(), out, ec);
    return out;
}

/** The cursor's events, converted to wire::event, drive the shared typed reader. */
template <class T>
T pumped(bytes const& in, error_code& ec) {
    T out{};
    ub::cursor events(ub::byte_view(in), ec);
    if (ec) {
        return out;
    }
    ub::adapters::typed_reader<T> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = ub::errc::incomplete;
    }
    return out;
}

void exact_bytes() {
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_entry())), entry_hex);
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
}

void pull_serializer() {
    auto const m = conformance::demo_manifest();
    ub::serializer sr;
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
    // Records keep declaration order: the renamed "length" stays second.
    auto const entry = hex_of(encoded(conformance::demo_entry()));
    BOOST_TEST_LT(entry.find("55 04 6e 61 6d 65"), entry.find("55 06 6c 65 6e 67 74 68"));
    // UBJSON has no sorting profile: a map is written in its iteration order,
    // and the same map reads back from either order.
    auto [forward, backward] = conformance::same_tags_two_ways();
    manifest const a{.files = {}, .tags = std::move(forward)};
    error_code ec;
    BOOST_TEST(parsed<manifest>(encoded(a), ec) == a);
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<manifest>(encoded(manifest{.files = {}, .tags = backward}), ec) == a);
    BOOST_TEST(!ec);
}

/** Every typed path fails with the same UBJSON code. */
void fails(std::string_view text, ub::errc expected) {
    error_code ec;
    (void)parsed<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)projected<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)pumped<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
}

void closed_records_and_overflow() {
    fails("7b 23 55 01 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f", ub::errc::missing_field);
    fails(
        "7b 23 55 03 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 55 2a"
        " 55 05 65 78 74 72 61 55 01",
        ub::errc::unknown_field);
    // An unsized object, closed by `}`, repeating "name".
    fails(
        "7b 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 04 6e 61 6d 65 53 55 01 78"
        " 55 06 6c 65 6e 67 74 68 55 2a 7d",
        ub::errc::duplicate_key);
    // An int8 -1 cannot be an unsigned size.
    fails("7b 23 55 02 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 69 ff",
          ub::errc::integer_overflow);
}

}  // namespace

int main() {
    exact_bytes();
    typed_recovery();
    events_and_views();
    pull_serializer();
    ordering();
    closed_records_and_overflow();
    return boost::report_errors();
}
