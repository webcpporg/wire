// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_TEST_CONFORMANCE_FIXTURE_HPP
#define WEBCPP_WIRE_TEST_CONFORMANCE_FIXTURE_HPP

#include <webcpp/codecs.hpp>

#include <utility>

namespace conformance {

/** Extract the output of a complete conversion for a fixture assertion. */
template <class T>
T fixture(webcpp::codecs::result<T> result, boost::system::error_code& ec) {
    ec = result.error();
    return result ? std::move(*result) : T{};
}

}  // namespace conformance

#endif  // WEBCPP_WIRE_TEST_CONFORMANCE_FIXTURE_HPP
