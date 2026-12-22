// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through CBOR: exact bytes in the core deterministic,
// length-first and general profiles (records and mixed integer keys), whole
// values through webcpp::codecs, lazy views with projection, the Wire cursor
// driving wire::typed_reader, the pull serializer one byte at a time,
// independence from unordered_map iteration, and the CBOR or Wire codes of
// closed records and integer ranges.

#include "model.hpp"

#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace wire = webcpp::wire;
using boost::system::error_code;
using conformance::file_entry;
using conformance::manifest;

namespace {

using octets = std::vector<std::uint8_t>;

octets u8(std::string_view text) {
    octets out;
    for (auto const b : conformance::hex(text)) {
        out.push_back(std::to_integer<std::uint8_t>(b));
    }
    return out;
}

// {"name": "demo", "length": 42}: 0x64 "name" precedes 0x66 "length" in
// both deterministic orders and in declaration order.
constexpr std::string_view entry_hex =
    "a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a";

// Deterministic: the 4-byte key "tags" precedes the 5-byte key "files".
constexpr std::string_view manifest_deterministic_hex =
    "a2 64 74 61 67 73 a1 61 6b 61 76"
    " 65 66 69 6c 65 73 82"
    " a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a"
    " a2 64 6e 61 6d 65 61 78 66 6c 65 6e 67 74 68 07";

// General: declaration order, "files" then "tags".
constexpr std::string_view manifest_general_hex =
    "a2 65 66 69 6c 65 73 82"
    " a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a"
    " a2 64 6e 61 6d 65 61 78 66 6c 65 6e 67 74 68 07"
    " 64 74 61 67 73 a1 61 6b 61 76";

/** A format of a profile, with key storage for the deterministic ones. */
cbor::format format_of(cbor::encoding_profile profile, std::array<std::uint8_t, 256>& keys) {
    cbor::format format;
    format.encoding.profile = profile;
    format.workspace.key_bytes = cbor::writable_bytes(keys);
    return format;
}

template <class T>
octets encoded(T const& value, cbor::encoding_profile profile) {
    std::array<std::uint8_t, 256> keys{};
    auto const out = codecs::encode(format_of(profile, keys), value);
    BOOST_TEST(out.has_value());
    return out ? *out : octets{};
}

template <class T>
T decoded(octets const& in, error_code& ec) {
    T out{};
    ec = codecs::decode_into(cbor::format(), in, out).error();
    return out;
}

template <class T>
T projected(octets const& in, error_code& ec) {
    T out{};
    auto doc = cbor::views::read(cbor::bytes_view(in));
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    cbor::adapters::project(doc->root(), out, ec);
    return out;
}

/** The Wire cursor's events drive the shared typed reader. */
template <class T>
T pumped(octets const& in, error_code& ec) {
    T out{};
    cbor::adapters::wire_cursor events(cbor::bytes_view(in), ec);
    if (ec) {
        return out;
    }
    cbor::adapters::typed_reader<T> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = cbor::errc::unexpected_eof;
    }
    return out;
}

void exact_bytes() {
    using enum cbor::encoding_profile;
    auto const entry = conformance::demo_entry();
    auto const m = conformance::demo_manifest();
    for (auto const profile : {rfc8949_core_deterministic, rfc8949_length_first, general}) {
        BOOST_TEST_EQ(conformance::hex_of(encoded(entry, profile)), entry_hex);
    }
    BOOST_TEST_EQ(conformance::hex_of(encoded(m, rfc8949_core_deterministic)),
                  manifest_deterministic_hex);
    BOOST_TEST_EQ(conformance::hex_of(encoded(m, rfc8949_length_first)),
                  manifest_deterministic_hex);
    BOOST_TEST_EQ(conformance::hex_of(encoded(m, general)), manifest_general_hex);
}

void mixed_integer_keys() {
    // 24 is 18 18 and -1 is 20. Core deterministic compares the encodings as
    // bytes (24 first); length-first compares their lengths first (-1 first).
    using enum cbor::encoding_profile;
    std::map<std::int64_t, int> const keys{{24, 1}, {-1, 2}};
    BOOST_TEST_EQ(conformance::hex_of(encoded(keys, rfc8949_core_deterministic)),
                  "a2 18 18 01 20 02");
    BOOST_TEST_EQ(conformance::hex_of(encoded(keys, rfc8949_length_first)), "a2 20 02 18 18 01");
    for (auto const* text : {"a2 18 18 01 20 02", "a2 20 02 18 18 01"}) {
        error_code ec;
        BOOST_TEST((decoded<std::map<std::int64_t, int>>(u8(text), ec) == keys));
        BOOST_TEST(!ec);
        BOOST_TEST((projected<std::map<std::int64_t, int>>(u8(text), ec) == keys));
        BOOST_TEST(!ec);
        BOOST_TEST((pumped<std::map<std::int64_t, int>>(u8(text), ec) == keys));
        BOOST_TEST(!ec);
    }
}

void typed_recovery() {
    auto const entry = conformance::demo_entry();
    auto const m = conformance::demo_manifest();
    error_code ec;
    for (auto const text : {manifest_deterministic_hex, manifest_general_hex}) {
        BOOST_TEST(decoded<manifest>(u8(text), ec) == m);
        BOOST_TEST(!ec);
        BOOST_TEST(projected<manifest>(u8(text), ec) == m);
        BOOST_TEST(!ec);
    }
    BOOST_TEST(decoded<file_entry>(u8(entry_hex), ec) == entry);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(u8(entry_hex), ec) == entry);
    BOOST_TEST(!ec);
}

void events_and_views() {
    for (auto const text : {manifest_deterministic_hex, manifest_general_hex}) {
        error_code ev;
        error_code vw;
        auto const from_events = pumped<manifest>(u8(text), ev);
        auto const from_view = projected<manifest>(u8(text), vw);
        BOOST_TEST(!ev);
        BOOST_TEST(!vw);
        BOOST_TEST(from_events == from_view);
        BOOST_TEST(from_events == conformance::demo_manifest());
    }
}

void pull_serializer() {
    auto const m = conformance::demo_manifest();
    for (auto const profile :
         {cbor::encoding_profile::rfc8949_core_deterministic, cbor::encoding_profile::general}) {
        std::array<std::uint8_t, 256> keys{};
        cbor::adapters::serializer sr;
        sr.reset(&m, cbor::adapters::serializer_options{
                         .encoding = {.profile = profile},
                         .workspace = {.key_bytes = cbor::writable_bytes(keys)},
                     });
        error_code ec;
        std::size_t reads{};
        auto const out = conformance::one_byte_reads(sr, ec, reads);
        BOOST_TEST(!ec);
        BOOST_TEST(sr.done());
        auto const complete = encoded(m, profile);
        BOOST_TEST_EQ(reads, complete.size());
        BOOST_TEST_EQ(conformance::hex_of(out), conformance::hex_of(complete));
    }
}

void ordering() {
    // Deterministic profiles sort map keys by their encodings, whatever the
    // iteration order: "a" (61 61), "b" (61 62), "zz" (62 7a 7a).
    auto [forward, backward] = conformance::same_tags_two_ways();
    manifest const a{.files = {}, .tags = std::move(forward)};
    manifest const b{.files = {}, .tags = std::move(backward)};
    constexpr std::string_view sorted =
        "a2 64 74 61 67 73 a3 61 61 61 33 61 62 61 32 62 7a 7a 61 31 65 66 69 6c 65 73 80";
    using enum cbor::encoding_profile;
    for (auto const profile : {rfc8949_core_deterministic, rfc8949_length_first}) {
        BOOST_TEST_EQ(conformance::hex_of(encoded(a, profile)), sorted);
        BOOST_TEST_EQ(conformance::hex_of(encoded(b, profile)), sorted);
    }
    error_code ec;
    BOOST_TEST(decoded<manifest>(u8(sorted), ec) == a);
    BOOST_TEST(!ec);
}

/** Every typed path fails with the same code. */
void fails(std::string_view text, error_code const& expected) {
    error_code ec;
    (void)decoded<file_entry>(u8(text), ec);
    BOOST_TEST_EQ(ec, expected);
    (void)projected<file_entry>(u8(text), ec);
    BOOST_TEST_EQ(ec, expected);
    (void)pumped<file_entry>(u8(text), ec);
    BOOST_TEST_EQ(ec, expected);
}

void closed_records_and_overflow() {
    // CBOR has no code for a missing or an unknown field: the binding keeps
    // the webcpp.wire codes. A repeated key and an out-of-range integer have
    // CBOR codes.
    fails("a1 64 6e 61 6d 65 64 64 65 6d 6f", wire::errc::missing_field);
    fails(
        "a3 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a"
        " 65 65 78 74 72 61 01",
        wire::errc::unknown_field);
    fails(
        "a3 64 6e 61 6d 65 64 64 65 6d 6f 64 6e 61 6d 65 61 78"
        " 66 6c 65 6e 67 74 68 18 2a",
        cbor::errc::duplicate_key);
    fails("a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 20",
          cbor::errc::number_out_of_range);
}

}  // namespace

int main() {
    exact_bytes();
    mixed_integer_keys();
    error_code ec;
    (void)projected<file_entry>(u8("a1 7f 61 80 ff 01"), ec);
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
    typed_recovery();
    events_and_views();
    pull_serializer();
    ordering();
    closed_records_and_overflow();
    return boost::report_errors();
}
