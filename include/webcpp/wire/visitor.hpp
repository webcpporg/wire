// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_VISITOR_HPP
#define WEBCPP_WIRE_VISITOR_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstdint>

namespace webcpp::wire {

/** What a visitor asks the producer to do after accepting an event. */
enum class flow : std::uint8_t {
    /** Continue with the next event. */
    next,
    /** The event is consumed; return to the caller, who may resume later. */
    stop,
    /** For a begin event: consume the whole subtree without delivering it. */
    skip,
};

/** A consumer of pushed generic events.

    The visitor returns flow::next to continue. It reports a failure by
    setting the error code; the producer then stops with that error, which
    is never a voluntary stop. Event payloads expire when the call returns.
    @tparam V Visitor type.
*/
template <class V>
concept visitor = requires(V& v, event const& e, boost::system::error_code& ec) {
    { v(e, ec) } -> std::same_as<flow>;
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_VISITOR_HPP
