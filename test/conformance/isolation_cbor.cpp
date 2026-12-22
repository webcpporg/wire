// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// All formats share an include directory. Only the selected format may
// enter this translation unit, and Codecs must stay off the include path.

#include "model.hpp"

#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>
#include <webcpp/wire.hpp>

#if __has_include(<webcpp/codecs.hpp>) || \
    defined(WEBCPP_DATA_FORMATS_BENCODE_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_MESSAGE_PACK_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_UBJSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_CSV_CONFIG_HPP)
#error "unexpected format dependency or Codecs include path"
#endif

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

int main() {
    namespace cbor = webcpp::data_formats::cbor;
    auto const entry = conformance::demo_entry();
    cbor::adapters::serializer sr;
    sr.reset(&entry);
    boost::system::error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(conformance::hex_of(out),
                  "a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a");
    std::vector<std::uint8_t> input;
    for (auto const b : out) {
        input.push_back(std::to_integer<std::uint8_t>(b));
    }
    auto doc = cbor::views::read(cbor::bytes_view(input));
    BOOST_TEST(doc.has_value());
    conformance::file_entry back{};
    if (doc) {
        cbor::adapters::project(doc->root(), back, ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(back == entry);
    return boost::report_errors();
}
