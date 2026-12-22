// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Generic algorithms over the cursors of every format, through
// wire::drive only: one key-printing visitor over Bencode, CBOR (an integer
// key printed as an integer), MessagePack, UBJSON and BSON, with and without
// skipping a subtree; one visitor that materializes the record with
// wire::typed_reader from each cursor; and a different, row-visiting
// algorithm over the CSV cursor and the CSV push parser.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/bencode.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>
#include <webcpp/data_formats/bson.hpp>
#include <webcpp/data_formats/bson/codecs.hpp>
#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/csv.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>
#include <webcpp/data_formats/message_pack.hpp>
#include <webcpp/data_formats/message_pack/codecs.hpp>
#include <webcpp/data_formats/ubjson.hpp>
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace bson = webcpp::data_formats::bson;
namespace cbor = webcpp::data_formats::cbor;
namespace csv = webcpp::data_formats::csv;
namespace mp = webcpp::data_formats::message_pack;
namespace ub = webcpp::data_formats::ubjson;
namespace wire = webcpp::wire;
using boost::system::error_code;
using conformance::bytes;
using conformance::manifest;

namespace {

/** The decimal spelling of a generic integer, -2^64 included. */
std::string decimal(wire::event const& e) {
    if (!e.negative) {
        return std::to_string(e.argument);
    }
    if (e.argument == std::numeric_limits<std::uint64_t>::max()) {
        return "-18446744073709551616";
    }
    return "-" + std::to_string(e.argument + 1);
}

/** The generic algorithm: print each map key as depth:key, from any cursor.

    Positions come from wire::position_tracker, so the visitor needs nothing
    from a cursor but its events. Where a cursor reports positions itself,
    they are compared with the tracker's. Text and byte keys print their
    octets, integer keys their decimal value. With `skip_key` set, the value
    of that key is skipped with wire::flow::skip.
*/
struct key_printer {
    std::string out;
    std::string skip_key;
    std::size_t disagreements{};
    wire::position_tracker tracker;
    std::string last_key;
    bool in_key{};

    wire::flow operator()(wire::event const& e, error_code& ec) {
        auto seen = e;
        tracker.annotate(seen);
        if (seen.where != e.where || seen.depth != e.depth) {
            ++disagreements;
        }
        if (seen.where == wire::position::key) {
            if (!in_key) {
                if (!out.empty()) {
                    out += ' ';
                }
                out += std::to_string(seen.depth) + ':';
                last_key.clear();
            }
            switch (e.kind) {
                case wire::event_kind::text:
                case wire::event_kind::bytes: last_key += wire::as_text(e.data); break;
                case wire::event_kind::integer: last_key += decimal(e); break;
                default: ec = wire::errc::type_mismatch; return wire::flow::next;
            }
            in_key = e.partial;
            if (!in_key) {
                out += last_key;
            }
            return wire::flow::next;
        }
        bool const opens =
            e.kind == wire::event_kind::begin_array || e.kind == wire::event_kind::begin_map;
        if (opens && seen.where == wire::position::value && !skip_key.empty() &&
            last_key == skip_key) {
            // The pump consumes the subtree: close it in the tracker too.
            wire::event close{};
            close.kind = e.kind == wire::event_kind::begin_array ? wire::event_kind::end_array
                                                                 : wire::event_kind::end_map;
            tracker.annotate(close);
            return wire::flow::skip;
        }
        return wire::flow::next;
    }
};

/** Run the key printer over a primed cursor until it is exhausted. */
template <class Cursor>
key_printer print_keys(Cursor& c, std::string_view skip_key = {}) {
    key_printer printer;
    printer.skip_key = skip_key;
    error_code ec;
    auto const status = wire::drive(c, printer, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(status == wire::drive_status::completed);
    BOOST_TEST_EQ(printer.disagreements, 0U);
    return printer;
}

/** Materialize a destination from a primed cursor with wire::typed_reader. */
template <template <class> class Reader, class T, class Cursor>
bool materialize(Cursor& c, T& out) {
    Reader<T> reader(out);
    error_code ec;
    auto const status = wire::drive(c, reader, ec);
    BOOST_TEST(!ec);
    return !ec && status == wire::drive_status::stopped && reader.done() && c.done();
}

template <class T>
using bencode_reader = wire::typed_reader<T, be::adapters::wire_binding>;
template <class T>
using cbor_reader = cbor::adapters::typed_reader<T>;
template <class T>
using message_pack_reader = mp::adapters::typed_reader<T>;
template <class T>
using ubjson_reader = ub::adapters::typed_reader<T>;
template <class T>
using bson_reader = bson::adapters::typed_reader<T>;

/** Encoded manifests, written by each library (their bytes are checked in its own program). */
struct encodings {
    std::string bencode;
    std::vector<std::uint8_t> cbor;
    bytes message_pack;
    std::string ubjson;
    bytes bson;
};

encodings encode_all(manifest const& m) {
    encodings out;
    error_code ec;
    out.bencode = conformance::fixture(
        webcpp::codecs::encode(be::format(), m, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    std::array<std::uint8_t, 256> keys{};
    std::vector<std::uint8_t> storage(512);
    cbor::bytes_encoder encoder(cbor::span_sink(cbor::writable_bytes(storage)),
                                {.profile = cbor::encoding_profile::rfc8949_core_deterministic},
                                {.key_bytes = cbor::writable_bytes(keys)});
    BOOST_TEST(cbor::adapters::write(encoder, m).has_value());
    auto const size = encoder.finish();
    BOOST_TEST(size.has_value());
    storage.resize(size ? *size : 0);
    out.cbor = std::move(storage);
    out.message_pack = conformance::to_bytes(
        conformance::fixture(webcpp::codecs::encode(mp::formats::message_pack_t(), m), ec));
    BOOST_TEST(!ec);
    out.ubjson = conformance::fixture(
        webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    out.bson =
        conformance::to_bytes(conformance::fixture(webcpp::codecs::encode(bson::format(), m), ec));
    BOOST_TEST(!ec);
    return out;
}

void failed_priming() {
    auto const check = [](auto& cursor, error_code expected) {
        if (!BOOST_TEST(expected && cursor.done())) {
            return;
        }
        key_printer visitor;
        for (int attempt = 0; attempt < 2; ++attempt) {
            error_code ec;
            BOOST_TEST(wire::drive(cursor, visitor, ec) == wire::drive_status::failed);
            BOOST_TEST(ec == expected);
            BOOST_TEST(visitor.out.empty());
        }
    };
    error_code ec;
    auto const invalid = conformance::hex("c1");
    mp::cursor pack(mp::byte_view(invalid), ec);
    check(pack, ec);
    bson::wire_cursor document(bson::byte_view(invalid), ec);
    check(document, ec);
    be::cursor native(be::as_bytes("x"));
    be::adapters::wire_cursor bencode(native, ec);
    check(bencode, ec);
    ub::cursor universal(ub::byte_view(invalid), ec);
    check(universal, ec);
}

// The consumer owns a small window with a 64-bit origin in the stream.
// MessagePack reports positions within the window. Wire carries their sum
// through the pump even when the consumer's address space is only 32 bits.
struct message_pack_window {
    mp::cursor& local;
    std::uint64_t origin;

    [[nodiscard]] bool done() const { return local.done(); }

    [[nodiscard]] wire::event current() const {
        auto event = local.current().to_wire();
        event.offset += origin;
        return event;
    }

    void next(error_code& ec) { local.next(ec); }

    [[nodiscard]] error_code error() const { return local.error(); }
};

void window_offsets(std::uint64_t origin) {
    auto const input = conformance::hex("93 01 02 03");
    error_code ec;
    mp::cursor local(mp::byte_view(input), ec);
    message_pack_window cursor{.local = local, .origin = origin};
    std::vector<std::uint64_t> offsets;
    std::vector<int> values;
    message_pack_reader<decltype(values)> reader(values);
    auto visitor = [&](wire::event const& event, error_code& error) {
        if (event.kind == wire::event_kind::integer) {
            offsets.push_back(event.offset);
        }
        return reader(event, error);
    };
    BOOST_TEST(wire::drive(cursor, visitor, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec && cursor.done() && reader.done());
    BOOST_TEST(values == (std::vector<int>{1, 2, 3}));
    BOOST_TEST(offsets == (std::vector<std::uint64_t>{origin + 1, origin + 2, origin + 3}));
}

void wide_offset() {
    constexpr auto boundary = std::uint64_t{1} << 32U;
    csv::event field{};
    field.kind = csv::event_kind::field_end;
    field.offset = boundary + 17;
    BOOST_TEST_EQ(csv::adapters::to_wire(field).offset, field.offset);
    window_offsets(boundary - 2);
    window_offsets(boundary + 17);
}

void compare_delivery(wire::event const& e, wire::event const& expected) {
    BOOST_TEST(e.kind == expected.kind);
    BOOST_TEST(e.where == expected.where);
    BOOST_TEST(e.count == expected.count);
    BOOST_TEST(e.negative == expected.negative);
    BOOST_TEST(e.partial == expected.partial);
    BOOST_TEST(e.non_preferred == expected.non_preferred);
    BOOST_TEST_EQ(e.width, expected.width);
    BOOST_TEST_EQ(e.depth, expected.depth);
    BOOST_TEST_EQ(e.subtype, expected.subtype);
    BOOST_TEST_EQ(e.argument, expected.argument);
    BOOST_TEST_EQ(e.offset, expected.offset);
    BOOST_TEST(std::ranges::equal(e.data, expected.data));
}

/** Compare each delivery with an independent cursor stepped by hand. */
template <class Cursor>
void compare_resume(Cursor& paused, Cursor& direct) {
    std::size_t calls = 0;
    error_code ec;
    auto const visitor = [&](wire::event const& e, error_code& error) {
        ++calls;
        if (direct.done()) {
            error = wire::errc::invalid_state;
            return wire::flow::stop;
        }
        wire::event const expected = direct.current();
        compare_delivery(e, expected);
        direct.next(error);
        return wire::flow::stop;
    };
    while (!direct.done() && calls < 64) {
        auto const before = calls;
        auto const status = wire::drive(paused, visitor, ec);
        if (!BOOST_TEST(!ec && status == wire::drive_status::stopped && calls == before + 1)) {
            return;
        }
    }
    BOOST_TEST(calls > 1 && direct.done() && paused.done());
    auto const before = calls;
    BOOST_TEST(wire::drive(paused, visitor, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec && calls == before);
}

void pause_at_every_event() {
    error_code ec;
    auto const bencode = be::as_bytes("li1ei2ee");
    be::cursor first(bencode);
    be::cursor second(bencode);
    be::adapters::wire_cursor paused(first, ec);
    be::adapters::wire_cursor direct(second, ec);
    BOOST_TEST(!ec);
    compare_resume(paused, direct);

    auto const compare = [&]<class Cursor>(std::type_identity<Cursor>, auto input) {
        error_code error;
        Cursor pump(input, error);
        BOOST_TEST(!error);
        Cursor baseline(input, error);
        BOOST_TEST(!error);
        compare_resume(pump, baseline);
    };
    constexpr std::array<std::uint8_t, 3> cbor_data{0x82, 1, 2};
    compare(std::type_identity<cbor::adapters::wire_cursor>(), cbor::bytes_view(cbor_data));
    constexpr std::array mp_data{std::byte{0x92}, std::byte{1}, std::byte{2}};
    compare(std::type_identity<mp::cursor>(), mp::byte_view(mp_data));
    compare(std::type_identity<ub::cursor>(), ub::as_bytes("[U1U2]"));
    constexpr std::array<std::byte, 12> document{
        std::byte{12}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0x10}, std::byte{'n'},
        std::byte{0},  std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0},    std::byte{0},
    };
    compare(std::type_identity<bson::wire_cursor>(), bson::byte_view(document));
    compare(std::type_identity<csv::wire_cursor>(), std::string_view("one,two\r\n"));
}

void key_printing() {
    auto const all = encode_all(conformance::demo_manifest());
    // Bencode sorts keys as bytes, deterministic CBOR by encoded length first,
    // the other formats keep declaration order.
    constexpr std::string_view sorted_bytes = "1:files 3:length 3:name 3:length 3:name 1:tags 2:k";
    constexpr std::string_view length_first = "1:tags 2:k 1:files 3:name 3:length 3:name 3:length";
    constexpr std::string_view declared = "1:files 3:name 3:length 3:name 3:length 1:tags 2:k";
    for (std::string_view const skip : {"", "files"}) {
        error_code ec;
        be::cursor be_native(be::as_bytes(all.bencode));
        be::adapters::wire_cursor be_cursor(be_native, ec);
        BOOST_TEST(!ec);
        cbor::adapters::wire_cursor cbor_cursor(cbor::bytes_view(all.cbor), ec);
        BOOST_TEST(!ec);
        mp::cursor mp_cursor(mp::byte_view(all.message_pack), ec);
        BOOST_TEST(!ec);
        ub::cursor ub_cursor(ub::as_bytes(all.ubjson), ec);
        BOOST_TEST(!ec);
        bson::wire_cursor bson_cursor(bson::byte_view(all.bson), ec);
        BOOST_TEST(!ec);
        bool const whole = skip.empty();
        BOOST_TEST_EQ(print_keys(be_cursor, skip).out, whole ? sorted_bytes : "1:files 1:tags 2:k");
        BOOST_TEST_EQ(print_keys(cbor_cursor, skip).out,
                      whole ? length_first : "1:tags 2:k 1:files");
        BOOST_TEST_EQ(print_keys(mp_cursor, skip).out, whole ? declared : "1:files 1:tags 2:k");
        BOOST_TEST_EQ(print_keys(ub_cursor, skip).out, whole ? declared : "1:files 1:tags 2:k");
        BOOST_TEST_EQ(print_keys(bson_cursor, skip).out, whole ? declared : "1:files 1:tags 2:k");
    }
}

void integer_keys() {
    // CBOR map keys may be integers: the same visitor prints them as integers,
    // in the order of each deterministic profile.
    auto const core = conformance::hex("a2 18 18 61 78 20 61 79");
    auto const length_first = conformance::hex("a2 20 61 79 18 18 61 78");
    // Integer keys at the extremes of the generic range: 2^64 - 1 and -2^64.
    auto const extremes =
        conformance::hex("a2 1b ff ff ff ff ff ff ff ff 61 61 3b ff ff ff ff ff ff ff ff 61 62");
    std::vector<std::pair<conformance::bytes, std::string_view>> const cases{
        {core, "1:24 1:-1"},
        {length_first, "1:-1 1:24"},
        {extremes, "1:18446744073709551615 1:-18446744073709551616"},
    };
    std::vector<std::uint8_t> input;
    for (auto const& [encoded, expected] : cases) {
        input.clear();
        for (auto const b : encoded) {
            input.push_back(std::to_integer<std::uint8_t>(b));
        }
        error_code ec;
        cbor::adapters::wire_cursor c(cbor::bytes_view(input), ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(print_keys(c).out, expected);
    }
}

void materializing() {
    auto const m = conformance::demo_manifest();
    auto const all = encode_all(m);
    error_code ec;
    be::cursor be_native(be::as_bytes(all.bencode));
    be::adapters::wire_cursor be_cursor(be_native, ec);
    BOOST_TEST(!ec);
    cbor::adapters::wire_cursor cbor_cursor(cbor::bytes_view(all.cbor), ec);
    BOOST_TEST(!ec);
    mp::cursor mp_cursor(mp::byte_view(all.message_pack), ec);
    BOOST_TEST(!ec);
    ub::cursor ub_cursor(ub::as_bytes(all.ubjson), ec);
    BOOST_TEST(!ec);
    bson::wire_cursor bson_cursor(bson::byte_view(all.bson), ec);
    BOOST_TEST(!ec);
    std::array<manifest, 5> out{};
    BOOST_TEST(materialize<bencode_reader>(be_cursor, out[0]));
    BOOST_TEST(materialize<cbor_reader>(cbor_cursor, out[1]));
    BOOST_TEST(materialize<message_pack_reader>(mp_cursor, out[2]));
    BOOST_TEST(materialize<ubjson_reader>(ub_cursor, out[3]));
    BOOST_TEST(materialize<bson_reader>(bson_cursor, out[4]));
    for (auto const& value : out) {
        BOOST_TEST(value == m);
    }
}

/** A different algorithm: print each row of a table as fields joined by '|'.

    Rows are the arrays at depth 1 of the tracker; fields are their text
    elements, assembled from fragments when a producer splits them.
*/
struct row_printer {
    std::string out;
    std::vector<std::string> row;
    wire::position_tracker tracker;
    bool in_field{};

    wire::flow operator()(wire::event const& e, error_code& ec) {
        auto seen = e;
        tracker.annotate(seen);
        switch (e.kind) {
            case wire::event_kind::begin_array:
                if (seen.depth == 1) {
                    row.clear();
                }
                return wire::flow::next;
            case wire::event_kind::end_array:
                if (seen.depth == 1) {
                    for (std::size_t i = 0; i < row.size(); ++i) {
                        out += (i == 0 ? "" : "|") + row[i];
                    }
                    out += '\n';
                }
                return wire::flow::next;
            case wire::event_kind::text:
                if (!in_field) {
                    row.emplace_back();
                }
                row.back() += wire::as_text(e.data);
                in_field = e.partial;
                return wire::flow::next;
            default: ec = wire::errc::unsupported_shape; return wire::flow::next;
        }
    }
};

void row_visiting() {
    error_code ec;
    auto const text = conformance::fixture(
        webcpp::codecs::encode(csv::format(), conformance::demo_manifest().files), ec);
    BOOST_TEST(!ec);
    constexpr std::string_view expected = "name|length\ndemo|42\nx|7\n";
    // The pull cursor.
    csv::wire_cursor c(text, ec, csv::read_options{}.parsing);
    BOOST_TEST(!ec);
    row_printer rows;
    BOOST_TEST(wire::drive(c, rows, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(rows.out, expected);
    // The push parser at every split: the same visitor sees fragments.
    for (std::size_t k = 0; k <= text.size(); ++k) {
        row_printer pushed;
        csv::adapters::wire_parser<row_printer&> p(csv::read_options{}.parsing, pushed);
        auto const n = p.write_some(true, std::string_view(text).substr(0, k), ec);
        BOOST_TEST(!ec);
        static_cast<void>(p.write_some(false, std::string_view(text).substr(n), ec));
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(pushed.out, expected);
    }
}

}  // namespace

int main() {
    failed_priming();
    wide_offset();
    pause_at_every_event();
    key_printing();
    integer_keys();
    materializing();
    row_visiting();
    return boost::report_errors();
}
