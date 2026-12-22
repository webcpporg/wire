// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// All formats share an include directory. Only the selected format may
// enter this translation unit, and Codecs must stay off the include path.

#include "model.hpp"

#include <webcpp/data_formats/bencode.hpp>
#include <webcpp/wire.hpp>

#if __has_include(<webcpp/codecs.hpp>) || \
    defined(WEBCPP_DATA_FORMATS_CBOR_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_MESSAGE_PACK_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_UBJSON_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_CSV_CONFIG_HPP)
#error "unexpected format dependency or Codecs include path"
#endif

#include <boost/core/lightweight_test.hpp>

int main() {
    namespace be = webcpp::data_formats::bencode;
    auto const entry = conformance::demo_entry();
    be::serializer sr;
    sr.reset(&entry);
    boost::system::error_code ec;
    std::size_t reads{};
    auto const out = conformance::one_byte_reads(sr, ec, reads);
    BOOST_TEST(!ec);
    BOOST_TEST(out == conformance::to_bytes(std::string_view("d6:lengthi42e4:name4:demoe")));
    conformance::file_entry back{};
    auto const doc = be::views::parse_view(out);
    if (BOOST_TEST(doc.has_value())) {
        be::adapters::project(doc->root(), back, ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(back == conformance::demo_entry());
    return boost::report_errors();
}
