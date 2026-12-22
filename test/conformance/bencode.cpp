// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through Bencode: exact bytes, direct typed parsing,
// views with projection, the cursor driving wire::typed_reader, the pull
// serializer one byte at a time, key order by unsigned bytes of the renamed
// keys, independence from unordered_map iteration, and the Bencode codes of
// closed records and integer ranges.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/bencode.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;
using conformance::file_entry;
using conformance::manifest;

namespace {

// Bencode sorts dictionary keys as unsigned bytes: the renamed "length"
// precedes "name", and "files" precedes "tags".
constexpr auto entry_bytes = "d6:lengthi42e4:name4:demoe"sv;
constexpr auto manifest_bytes =
    "d5:filesl"
    "d6:lengthi42e4:name4:demoe"
    "d6:lengthi7e4:name1:xe"
    "e4:tagsd1:k1:vee"sv;

template <class T>
T parsed(std::string_view in, error_code& ec) {
    T out{};
    ec = webcpp::codecs::decode_into(be::format(), in, out).error();
    return out;
}

template <class T>
T projected(std::string_view in, error_code& ec) {
    T out{};
    auto doc = be::views::parse_view(be::as_bytes(in));
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    be::adapters::project(doc->root(), out, ec);
    return out;
}

/** The cursor's generic events drive the shared typed reader. */
template <class T>
T pumped(std::string_view in, error_code& ec) {
    T out{};
    be::cursor native(be::as_bytes(in));
    be::adapters::wire_cursor events(native, ec);
    if (ec) {
        return out;
    }
    wire::typed_reader<T, be::adapters::wire_binding> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = be::errc::incomplete_document;
    }
    return out;
}

void exact_bytes() {
    error_code ec;
    BOOST_TEST_EQ(
        conformance::fixture(webcpp::codecs::encode(be::format(), conformance::demo_entry(),
                                                    webcpp::codecs::tokens::return_string),
                             ec),
        entry_bytes);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(
        conformance::fixture(webcpp::codecs::encode(be::format(), conformance::demo_manifest(),
                                                    webcpp::codecs::tokens::return_string),
                             ec),
        manifest_bytes);
    BOOST_TEST(!ec);
}

void typed_recovery() {
    auto const entry = conformance::demo_entry();
    auto const m = conformance::demo_manifest();
    error_code ec;
    BOOST_TEST(parsed<file_entry>(entry_bytes, ec) == entry);
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<manifest>(manifest_bytes, ec) == m);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(entry_bytes, ec) == entry);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<manifest>(manifest_bytes, ec) == m);
    BOOST_TEST(!ec);
}

void events_and_views() {
    // The same typed data from the generic events of the cursor and from the view.
    error_code ev;
    error_code vw;
    auto const from_events = pumped<manifest>(manifest_bytes, ev);
    auto const from_view = projected<manifest>(manifest_bytes, vw);
    BOOST_TEST(!ev);
    BOOST_TEST(!vw);
    BOOST_TEST(from_events == from_view);
    BOOST_TEST(from_events == conformance::demo_manifest());
    BOOST_TEST(pumped<file_entry>(entry_bytes, ev) == conformance::demo_entry());
    BOOST_TEST(!ev);
}

void pull_serializer() {
    auto const m = conformance::demo_manifest();
    be::serializer sr;
    sr.reset(&m);
    error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    BOOST_TEST_EQ(reads, manifest_bytes.size());
    BOOST_TEST_EQ(conformance::hex_of(out), conformance::hex_of(manifest_bytes));
}

void ordering() {
    // Bencode always sorts: two maps with the same tags write the same bytes.
    auto [forward, backward] = conformance::same_tags_two_ways();
    manifest a{.files = {}, .tags = std::move(forward)};
    manifest b{.files = {}, .tags = std::move(backward)};
    constexpr auto sorted = "d5:filesle4:tagsd1:a1:31:b1:22:zz1:1ee"sv;
    error_code ec;
    BOOST_TEST_EQ(
        conformance::fixture(
            webcpp::codecs::encode(be::format(), a, webcpp::codecs::tokens::return_string), ec),
        sorted);
    BOOST_TEST_EQ(
        conformance::fixture(
            webcpp::codecs::encode(be::format(), b, webcpp::codecs::tokens::return_string), ec),
        sorted);
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<manifest>(sorted, ec) == a);
    BOOST_TEST(!ec);
    // The key order is the order of the renamed keys: "size" would follow "name".
    BOOST_TEST_LT(
        conformance::fixture(webcpp::codecs::encode(be::format(), conformance::demo_entry(),
                                                    webcpp::codecs::tokens::return_string),
                             ec)
            .find("6:length"),
        conformance::fixture(webcpp::codecs::encode(be::format(), conformance::demo_entry(),
                                                    webcpp::codecs::tokens::return_string),
                             ec)
            .find("4:name"));
}

/** Every typed path fails with the expected Bencode code. */
void fails(std::string_view in, be::errc direct, be::errc grammar) {
    error_code ec;
    (void)parsed<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(direct));
    (void)projected<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(grammar));
    (void)pumped<file_entry>(in, ec);
    BOOST_TEST_EQ(ec, make_error_code(grammar));
}

void closed_records_and_overflow() {
    using be::errc;
    // A closed record: a missing or an unknown key is a failed conversion.
    fails("d4:name4:demoe"sv, errc::conversion_failed, errc::conversion_failed);
    fails("d5:extrai1e6:lengthi42e4:name4:demoe"sv, errc::conversion_failed,
          errc::conversion_failed);
    // A repeated key is malformed Bencode. The views and the cursor check the
    // grammar first; the direct parser leaves key order to the record, which
    // reports the mismatched name.
    fails("d6:lengthi1e6:lengthi2e4:name4:demoe"sv, errc::conversion_failed,
          errc::duplicate_dictionary_key);
    // Integers are range checked, beyond 64 bits and below zero.
    fails("d6:lengthi18446744073709551616e4:name4:demoe"sv, errc::integer_overflow,
          errc::integer_overflow);
    fails("d6:lengthi-1e4:name4:demoe"sv, errc::integer_overflow, errc::integer_overflow);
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
