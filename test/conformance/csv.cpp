// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared schema through CSV: the entry as a one-record table with a
// header and CRLF, the manifest refused (it nests a sequence and a map) and
// its files written as a table instead; direct typed parsing, views with
// projection, the Wire cursor driving wire::typed_reader into positional
// rows, the pull serializer one byte at a time; column order preserved on
// output and matched by name on input; and the CSV codes of closed records
// and integer ranges.

#include "fixture.hpp"

#include "model.hpp"

#include <webcpp/data_formats/csv.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/core/lightweight_test.hpp>

#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;
using conformance::file_entry;
using conformance::manifest;

namespace {

using files = std::vector<file_entry>;
using rows = std::vector<std::vector<std::string>>;

// CSV has no nesting: a manifest has no table form and is refused at
// compile time (csv_nested.cpp checks the refusal); its files are a table.
static_assert(!csv::table_source<manifest>);
static_assert(csv::table_source<file_entry> && csv::table_destination<file_entry>);
static_assert(csv::table_source<files> && csv::table_destination<files>);

// RFC 4180 with a header record: the resolved column names in declaration
// order, then one data record, each ended by CRLF.
constexpr auto entry_text = "name,length\r\ndemo,42\r\n"sv;
constexpr auto files_text = "name,length\r\ndemo,42\r\nx,7\r\n"sv;

/** An application binding of positional rows: every field is text, and no map has a key. */
struct rows_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string>;
};

template <class T>
T parsed(std::string_view in, error_code& ec, csv::read_options const& o = {}) {
    T out{};
    ec = webcpp::codecs::decode_into(csv::format{.read = o}, in, out).error();
    return out;
}

template <class T>
T projected(std::string_view in, error_code& ec, csv::read_options const& o = {}) {
    T out{};
    auto doc = csv::parse_view(in, o.parsing);
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    csv::adapters::project(*doc, out, ec, o);
    return out;
}

/** The generic events of the Wire cursor fill positional rows. */
rows pumped(std::string_view in, error_code& ec) {
    rows out;
    csv::wire_cursor events(in, ec, csv::read_options{}.parsing);
    if (ec) {
        return out;
    }
    wire::typed_reader<rows, rows_binding> reader(out);
    auto const status = wire::drive(events, reader, ec);
    if (!ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        ec = csv::errc::invalid_state;
    }
    return out;
}

void exact_bytes() {
    error_code ec;
    BOOST_TEST_EQ(
        conformance::fixture(webcpp::codecs::encode(csv::format(), conformance::demo_entry()), ec),
        entry_text);
    BOOST_TEST(!ec);
    // The explicit representation of the nested data: the files as a table.
    BOOST_TEST_EQ(
        conformance::fixture(
            webcpp::codecs::encode(csv::format(), conformance::demo_manifest().files), ec),
        files_text);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(conformance::fixture(
                      webcpp::codecs::encode(csv::format(), files{conformance::demo_entry()}), ec),
                  entry_text);
    BOOST_TEST(!ec);
}

void typed_recovery() {
    auto const m = conformance::demo_manifest();
    error_code ec;
    BOOST_TEST(parsed<file_entry>(entry_text, ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(entry_text, ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(parsed<files>(files_text, ec) == m.files);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<files>(files_text, ec) == m.files);
    BOOST_TEST(!ec);
}

void events_and_views() {
    // Records: decode_into drives wire::typed_reader from parser events; the
    // view is projected. Rows: the Wire cursor's events and the view agree.
    error_code ev;
    error_code vw;
    BOOST_TEST(parsed<files>(files_text, ev) == projected<files>(files_text, vw));
    BOOST_TEST(!ev);
    BOOST_TEST(!vw);
    rows const expected{{"name", "length"}, {"demo", "42"}, {"x", "7"}};
    BOOST_TEST(pumped(files_text, ev) == expected);
    BOOST_TEST(!ev);
    BOOST_TEST(projected<rows>(files_text, vw) == expected);
    BOOST_TEST(!vw);
    BOOST_TEST(parsed<rows>(files_text, ev) == expected);
    BOOST_TEST(!ev);
}

void pull_serializer() {
    auto const table = conformance::demo_manifest().files;
    csv::serializer sr;
    sr.reset(&table);
    error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    BOOST_TEST_EQ(reads, files_text.size());
    BOOST_TEST_EQ(conformance::hex_of(out), conformance::hex_of(files_text));
}

void ordering() {
    // Columns are written in declaration order, never sorted, and matched by
    // name on input in any order.
    error_code ec;
    BOOST_TEST(parsed<file_entry>("length,name\r\n42,demo\r\n"sv, ec) == conformance::demo_entry());
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>("length,name\r\n42,demo\r\n"sv, ec) ==
               conformance::demo_entry());
    BOOST_TEST(!ec);
}

/** Direct parsing and projection fail with the same CSV code. */
void fails(std::string_view in, csv::errc expected, csv::read_options const& o = {}) {
    error_code ec;
    (void)parsed<file_entry>(in, ec, o);
    BOOST_TEST_EQ(ec, make_error_code(expected));
    (void)projected<file_entry>(in, ec, o);
    BOOST_TEST_EQ(ec, make_error_code(expected));
}

void closed_records_and_overflow() {
    using csv::errc;
    fails("name\r\ndemo\r\n"sv, errc::missing_field);
    fails("name,length,extra\r\ndemo,42,x\r\n"sv, errc::unknown_field);
    // A repeated column is refused by the dialect, or by the mapping when the
    // dialect allows it.
    fails("name,length,name\r\ndemo,42,x\r\n"sv, errc::duplicate_header);
    csv::read_options repeated;
    repeated.parsing.dialect.duplicates = csv::duplicate_headers::allow;
    fails("name,length,name\r\ndemo,42,x\r\n"sv, errc::duplicate_key, repeated);
    fails("name,length\r\ndemo,18446744073709551616\r\n"sv, errc::integer_overflow);
    fails("name,length\r\ndemo,-1\r\n"sv, errc::integer_overflow);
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
