// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The first milestone: one renamed C++ record, described once, written in
// the two correct key orders and recovered from both real views.

#include "fixture.hpp"

#include <webcpp/data_formats/bencode.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>
#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace cb = webcpp::data_formats::cbor;
using boost::system::error_code;

namespace {
struct file_entry {
    std::string name;
    std::uint64_t size;
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

int main() {
    file_entry const entry{.name = "demo", .size = 42};

    // Bencode compares unsigned key bytes: "length" precedes "name".
    error_code ec;
    auto const bencoded = conformance::fixture(
        webcpp::codecs::encode(be::format(), entry, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(bencoded, "d6:lengthi42e4:name4:demoe");
    auto document = be::views::parse_view(be::as_bytes(bencoded));
    BOOST_TEST(document.has_value());
    file_entry from_bencode{};
    be::adapters::project(document->root(), from_bencode, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(from_bencode == entry);

    // Deterministic CBOR compares complete encodings: 0x64 "name" precedes 0x66 "length".
    // CBOR converts whole values only through webcpp::codecs (Codecs decision 31).
    std::array<std::uint8_t, 256> keys{};
    cb::format format;
    format.encoding.profile = cb::encoding_profile::rfc8949_core_deterministic;
    format.workspace.key_bytes = cb::writable_bytes(keys);
    auto const encoded = webcpp::codecs::encode(format, entry);
    BOOST_TEST(encoded.has_value());
    auto const cbored = encoded ? *encoded : std::vector<std::uint8_t>{};
    std::vector<std::uint8_t> const expected{
        0xa2, 0x64, 0x6e, 0x61, 0x6d, 0x65, 0x64, 0x64, 0x65, 0x6d,
        0x6f, 0x66, 0x6c, 0x65, 0x6e, 0x67, 0x74, 0x68, 0x18, 0x2a,
    };
    BOOST_TEST(cbored == expected);
    auto item = cb::views::read(cb::bytes_view(cbored));
    BOOST_TEST(item.has_value());
    file_entry from_cbor{};
    cb::adapters::project(item->root(), from_cbor, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(from_cbor == entry);
    return boost::report_errors();
}
