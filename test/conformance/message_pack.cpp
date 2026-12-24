// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through MessagePack: exact bytes in the general profile
// (declaration order, map iteration) and in the deterministic profile
// (keys in the order of their encodings), direct typed parsing, views with
// projection, the cursor driving wire::typed_reader, the pull serializer
// one byte at a time, and the MessagePack codes of closed records and
// integer ranges.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/message_pack.hpp>
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/output.hpp>

#include <boost/core/lightweight_test.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mp = webcpp::data_formats::message_pack;
namespace wire = webcpp::wire;
using boost::system::error_code;
using conformance::bytes;
using conformance::file_entry;
using conformance::hex;
using conformance::hex_of;
using conformance::manifest;

namespace {

// fixmap 2, fixstr "name", fixstr "demo", fixstr "length", positive fixint 42.
constexpr std::string_view entry_hex = "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a";

// General profile: declaration order; fixarray 2 of entries; fixmap 1 of tags.
constexpr std::string_view manifest_hex =
    "82 a5 66 69 6c 65 73 92"
    " 82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a"
    " 82 a4 6e 61 6d 65 a1 78 a6 6c 65 6e 67 74 68 07"
    " a4 74 61 67 73 81 a1 6b a1 76";

// Deterministic profile: a4 "tags" precedes a5 "files"; a4 "name" precedes a6 "length".
constexpr std::string_view manifest_deterministic_hex =
    "82 a4 74 61 67 73 81 a1 6b a1 76"
    " a5 66 69 6c 65 73 92"
    " 82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a"
    " 82 a4 6e 61 6d 65 a1 78 a6 6c 65 6e 67 74 68 07";

mp::encode_options general() {
    return {};
}

mp::encode_options deterministic() {
    mp::encode_options options{};
    options.profile = mp::encoding_profile::deterministic;
    return options;
}

bytes encoded(auto const& value, mp::encode_options const& options = {}) {
    error_code ec;
    auto out = conformance::to_bytes(conformance::fixture(
        webcpp::codecs::encode(mp::formats::message_pack_t{.writing = options}, value), ec));
    BOOST_TEST(!ec);
    return out;
}

template <class T>
T parsed(bytes const& in, error_code& ec) {
    T out{};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(in), out).error();
    return out;
}

template <class T>
T projected(bytes const& in, error_code& ec) {
    T out{};
    auto doc = mp::parse_view(in);
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    mp::adapters::project(doc->root(), out, ec);
    return out;
}

/** The cursor's events, converted to wire::event, drive the shared typed reader. */
template <class T>
T pumped(bytes const& in, error_code& ec) {
    T out{};
    mp::cursor events(mp::byte_view(in), ec);
    if (ec) {
        return out;
    }
    mp::adapters::typed_reader<T> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = mp::errc::incomplete;
    }
    return out;
}

void exact_bytes() {
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_entry())), entry_hex);
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_entry(), deterministic())), entry_hex);
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_manifest())), manifest_hex);
    BOOST_TEST_EQ(hex_of(encoded(conformance::demo_manifest(), deterministic())),
                  manifest_deterministic_hex);
}

void typed_recovery() {
    auto const m = conformance::demo_manifest();
    error_code ec;
    BOOST_TEST(parsed<file_entry>(hex(entry_hex), ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(hex(entry_hex), ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    for (auto const text : {manifest_hex, manifest_deterministic_hex}) {
        BOOST_TEST(parsed<manifest>(hex(text), ec) == m);
        BOOST_TEST(!ec);
        BOOST_TEST(projected<manifest>(hex(text), ec) == m);
        BOOST_TEST(!ec);
    }
}

void events_and_views() {
    for (auto const text : {manifest_hex, manifest_deterministic_hex}) {
        error_code ev;
        error_code vw;
        auto const from_events = pumped<manifest>(hex(text), ev);
        auto const from_view = projected<manifest>(hex(text), vw);
        BOOST_TEST(!ev);
        BOOST_TEST(!vw);
        BOOST_TEST(from_events == from_view);
        BOOST_TEST(from_events == conformance::demo_manifest());
    }
}

void pull_serializer() {
    auto const m = conformance::demo_manifest();
    for (auto const& options : {general(), deterministic()}) {
        mp::serializer sr;
        sr.reset(&m, options);
        error_code ec;
        std::size_t reads{};
        auto const out = conformance::one_byte_reads(sr, ec, reads);
        BOOST_TEST(!ec);
        BOOST_TEST(sr.done());
        auto const complete = encoded(m, options);
        BOOST_TEST_EQ(reads, complete.size());
        BOOST_TEST_EQ(hex_of(out), hex_of(complete));
    }
}

void ordering() {
    // The deterministic profile sorts map keys by their minimal encodings,
    // whatever the iteration order: a1 61, a1 62, a2 7a 7a.
    auto [forward, backward] = conformance::same_tags_two_ways();
    manifest const a{.files = {}, .tags = std::move(forward)};
    manifest const b{.files = {}, .tags = std::move(backward)};
    constexpr std::string_view sorted =
        "82 a4 74 61 67 73 83 a1 61 a1 33 a1 62 a1 32 a2 7a 7a a1 31 a5 66 69 6c 65 73 90";
    BOOST_TEST_EQ(hex_of(encoded(a, deterministic())), sorted);
    BOOST_TEST_EQ(hex_of(encoded(b, deterministic())), sorted);
    error_code ec;
    BOOST_TEST(parsed<manifest>(hex(sorted), ec) == a);
    BOOST_TEST(!ec);
    // The general profile keeps declaration order for records: the renamed
    // "length" stays second although it sorts first as bytes.
    auto const general = hex_of(encoded(conformance::demo_entry()));
    BOOST_TEST_LT(general.find("a4 6e 61 6d 65"), general.find("a6 6c 65 6e 67 74 68"));
}

/** Every typed path fails with the same MessagePack code. */
void fails(std::string_view text, mp::errc expected) {
    error_code ec;
    (void)parsed<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)projected<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)pumped<file_entry>(hex(text), ec);
    BOOST_TEST_EQ(ec, make_error_code(expected));
}

// A schema-aware writer can inspect the resolved names before emitting the map.
template <class Encoder>
struct header_writer {
    Encoder& encoder;
    bool received{};

    auto begin_record(std::size_t count, auto const& names) {
        BOOST_TEST_EQ(count, 2U);
        BOOST_TEST_EQ(names[0], "name");
        BOOST_TEST_EQ(names[1], "length");
        received = true;
        return encoder.begin_map(count);
    }

    auto field(std::string_view name) { return encoder.str(name); }

    auto leaf(std::string const& value) { return encoder.str(value); }

    auto leaf(std::uint64_t value) { return encoder.integer(value); }

    auto end_record() { return encoder.end_map(); }
};

struct entry_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t>;
};

void record_header() {
    auto const item = conformance::demo_entry();
    bytes output;
    mp::encoder encoder{mp::append_sink<bytes>(output)};
    header_writer<decltype(encoder)> writer{
        .encoder = encoder,
        .received = false,
    };
    wire::output_traversal<file_entry, entry_binding> next(item);
    while (!next.done()) {
        if (!next(writer)) {
            BOOST_ERROR("The MessagePack writer rejected a schema operation");
            return;
        }
    }
    BOOST_TEST(writer.received);
    BOOST_TEST(encoder.finish());
    BOOST_TEST_EQ(hex_of(output), entry_hex);

    bytes direct;
    mp::encoder complete{mp::append_sink<bytes>(direct)};
    header_writer<decltype(complete)> direct_writer{.encoder = complete};
    BOOST_TEST(wire::write_direct<entry_binding>(item, direct_writer));
    BOOST_TEST(direct_writer.received);
    BOOST_TEST(complete.finish());
    BOOST_TEST(direct == output);
}

void closed_records_and_overflow() {
    fails("81 a1 80 01", mp::errc::invalid_utf8);
    fails("81 a4 6e 61 6d 65 a4 64 65 6d 6f", mp::errc::missing_field);
    fails("83 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a a5 65 78 74 72 61 01",
          mp::errc::unknown_field);
    fails("83 a4 6e 61 6d 65 a4 64 65 6d 6f a4 6e 61 6d 65 a1 78 a6 6c 65 6e 67 74 68 2a",
          mp::errc::duplicate_key);
    // A negative fixint -1 cannot be an unsigned size.
    fails("82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 ff", mp::errc::integer_overflow);
}

}  // namespace

int main() {
    exact_bytes();
    typed_recovery();
    events_and_views();
    pull_serializer();
    ordering();
    record_header();
    closed_records_and_overflow();
    return boost::report_errors();
}
