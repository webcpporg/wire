// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Must not compile: the manifest nests a sequence of records and a map,
// which have no CSV form, so codecs::encode refuses it at compile time.
// csv.cpp serializes the manifest's files with the same call and compiles.

#include "model.hpp"

#include <webcpp/data_formats/csv/codecs.hpp>

int main() {
    auto const text =
        webcpp::codecs::encode(webcpp::data_formats::csv::format(), conformance::demo_manifest());
    return text ? 0 : 1;
}
