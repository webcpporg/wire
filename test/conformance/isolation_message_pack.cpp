// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// All formats share an include directory. Only the selected format may
// enter this translation unit, and Codecs must stay off the include path.

#include "model.hpp"

#include <webcpp/data_formats/message_pack.hpp>
#include <webcpp/wire.hpp>

#if __has_include(<webcpp/codecs.hpp>) || \
    defined(WEBCPP_DATA_FORMATS_BENCODE_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_CBOR_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_UBJSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_CSV_CONFIG_HPP)
#error "unexpected format dependency or Codecs include path"
#endif

#include <boost/core/lightweight_test.hpp>

int main() {
    namespace mp = webcpp::data_formats::message_pack;
    auto const entry = conformance::demo_entry();
    mp::serializer sr;
    sr.reset(&entry);
    boost::system::error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(conformance::hex_of(out),
                  "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a");
    conformance::file_entry back{};
    auto const doc = mp::parse_view(out);
    if (BOOST_TEST(doc.has_value())) {
        mp::adapters::project(doc->root(), back, ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(back == conformance::demo_entry());
    return boost::report_errors();
}
