// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_BRIDGE_HPP
#define WEBCPP_WIRE_BRIDGE_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace webcpp::wire {

/** Per-writer state for forwarding a definite text or byte string in parts.

    The state never retains a borrowed payload. Use a fresh state after resetting
    the encoder if the previous stream ended in the middle of a string.
*/
struct fragment_state {
    /** Total payload length of the current string. */
    std::uint64_t total{};
    /** Bytes still expected, zero between strings. */
    std::uint64_t remaining{};
    /** Depth of the opening fragment. */
    std::uint32_t depth{};
    /** Text or bytes, as announced by the first fragment. */
    event_kind kind{};
    /** Position of the opening fragment within its parent. */
    position where{};
};

namespace detail {

/** Keep the error of a writer result that reports a failure.
    @param w Event writer that produced the result.
    @param r Result of one writer operation.
    @param ec Set to the writer's error when r reports a failure.
*/
template <class W, class R>
void keep_error(W& w, R const& r, boost::system::error_code& ec) {
    if (!r) {
        ec = w.error_of(r);
    }
}

/** Check a fragment before giving any of its bytes to the writer. */
template <class W>
bool forward_fragment(event const& e, W& w, boost::system::error_code& ec) {
    fragment_state& state = w.fragments;
    bool const first = state.remaining == 0;
    if (!e.count || (e.kind != event_kind::text && e.kind != event_kind::bytes)) {
        return false;
    }
    if (!first && (state.total != *e.count || state.kind != e.kind || state.depth != e.depth ||
                   state.where != e.where)) {
        return false;
    }
    auto const left = first ? *e.count : state.remaining;
    if (e.data.size() > left || e.partial != (e.data.size() < left)) {
        return false;
    }
    auto const result = w.fragment(e, first);
    if (result) {
        state = {
            .total = *e.count,
            .remaining = left - e.data.size(),
            .depth = e.depth,
            .kind = e.kind,
            .where = e.where,
        };
    } else {
        ec = w.error_of(result);
    }
    return true;
}

/** Forward a container boundary, a null, an undefined or a boolean event.
    @param e Event to forward.
    @param w Event writer.
    @param ec Set on encoder failure.
    @return True when the writer declares the event's operation and was called.
*/
template <class W>
bool forward_structure(event const& e, W& w, boost::system::error_code& ec) {
    switch (e.kind) {
        case event_kind::begin_array:
            if constexpr (requires { w.begin_array(e.count, e.subtype); }) {
                detail::keep_error(w, w.begin_array(e.count, e.subtype), ec);
                return true;
            } else if constexpr (requires { w.begin_array(e.count); }) {
                detail::keep_error(w, w.begin_array(e.count), ec);
                return true;
            }
            break;
        case event_kind::end_array:
            if constexpr (requires { w.end_array(); }) {
                detail::keep_error(w, w.end_array(), ec);
                return true;
            }
            break;
        case event_kind::begin_map:
            if constexpr (requires { w.begin_map(e.count, e.subtype); }) {
                detail::keep_error(w, w.begin_map(e.count, e.subtype), ec);
                return true;
            } else if constexpr (requires { w.begin_map(e.count); }) {
                detail::keep_error(w, w.begin_map(e.count), ec);
                return true;
            }
            break;
        case event_kind::end_map:
            if constexpr (requires { w.end_map(); }) {
                detail::keep_error(w, w.end_map(), ec);
                return true;
            }
            break;
        case event_kind::null:
            if constexpr (requires { w.null(); }) {
                detail::keep_error(w, w.null(), ec);
                return true;
            }
            break;
        case event_kind::undefined:
            if constexpr (requires { w.undefined(); }) {
                detail::keep_error(w, w.undefined(), ec);
                return true;
            }
            break;
        case event_kind::boolean:
            if constexpr (requires { w.boolean(true); }) {
                detail::keep_error(w, w.boolean(e.argument != 0), ec);
                return true;
            }
            break;
        default: break;
    }
    return false;
}

/** Forward a number, a string, a tag, an extension or a native event.
    @param e Event to forward.
    @param w Event writer.
    @param ec Set on encoder failure.
    @return True when the writer declares the event's operation and was called.
*/
template <class W>
bool forward_value(event const& e, W& w, boost::system::error_code& ec) {
    switch (e.kind) {
        case event_kind::integer:
            // A writer that distinguishes integer widths (BSON int32 and int64) receives
            // the producer's subtype; others receive the value alone.
            if constexpr (requires { w.integer(e.negative, e.argument, e.subtype); }) {
                detail::keep_error(w, w.integer(e.negative, e.argument, e.subtype), ec);
                return true;
            } else if constexpr (requires { w.integer(e.negative, e.argument); }) {
                detail::keep_error(w, w.integer(e.negative, e.argument), ec);
                return true;
            }
            break;
        case event_kind::decimal:
            if constexpr (requires { w.decimal(std::string_view{}); }) {
                detail::keep_error(w, w.decimal(as_text(e.data)), ec);
                return true;
            }
            break;
        case event_kind::floating:
            if constexpr (requires { w.floating(e.width, e.argument); }) {
                detail::keep_error(w, w.floating(e.width, e.argument), ec);
                return true;
            }
            break;
        case event_kind::text:
            if constexpr (requires { w.text(std::string_view{}); }) {
                detail::keep_error(w, w.text(as_text(e.data)), ec);
                return true;
            }
            break;
        case event_kind::bytes:
            if constexpr (requires { w.bytes(e.data); }) {
                detail::keep_error(w, w.bytes(e.data), ec);
                return true;
            }
            break;
        case event_kind::tag:
            if constexpr (requires { w.tag(e.argument); }) {
                detail::keep_error(w, w.tag(e.argument), ec);
                return true;
            }
            break;
        case event_kind::extension:
            if constexpr (requires { w.extension(e.subtype, e.data); }) {
                detail::keep_error(w, w.extension(e.subtype, e.data), ec);
                return true;
            }
            break;
        case event_kind::native:
            if constexpr (requires { w.native(e.subtype, e.data); }) {
                detail::keep_error(w, w.native(e.subtype, e.data), ec);
                return true;
            }
            break;
        default: break;
    }
    return false;
}

}  // namespace detail

/** Forward one generic event to a format's event writer, checking for loss.

    An event writer is a thin adapter over a push encoder. It declares only
    the operations its format can represent exactly:
    `begin_array(count)`, `end_array()`, `begin_map(count)`, `end_map()`
    (either begin operation can take a second argument for the container subtype),
    `null()`, `undefined()`, `boolean(b)`, `integer(negative, argument)` (or
    `integer(negative, argument, subtype)` to receive the producer's width code),
    `decimal(text)`, `floating(width, bits)`, `text(s)`, `bytes(b)`, `tag(n)`,
    `extension(type, payload)` and `native(type, encoding)`, each returning a
    result contextually convertible to bool, plus `error_of(result)`. A count
    is optional. A writer that needs a count refuses nullopt.

    To accept split text and bytes, provide a fragment_state member named
    `fragments` and `fragment(event, first)`. Each part carries the same
    total byte count, kind, depth and position. Only the last clears partial.
    The bridge refuses an interleaved or inconsistent event before writing it.
    An unsupported operation, unknown fragment length or non-preferred head
    yields unsupported_value. Accepted earlier parts are not rolled back.
    @tparam W Event writer type.
    @param e Event to forward.
    @param w Event writer.
    @param ec Set on refusal or encoder failure.
    @return flow::next.
    @see "Bridges between formats"
*/
template <class W>
flow forward(event const& e, W& w, boost::system::error_code& ec) {
    if (e.non_preferred) {
        ec = make_error_code(errc::unsupported_value);
        return flow::next;
    }
    if constexpr (requires {
                      w.fragments.remaining;
                      w.fragment(e, true);
                  }) {
        if (e.partial || w.fragments.remaining != 0) {
            if (!detail::forward_fragment(e, w, ec)) {
                ec = make_error_code(errc::unsupported_value);
            }
            return flow::next;
        }
    }
    if (e.partial || !(detail::forward_structure(e, w, ec) || detail::forward_value(e, w, ec))) {
        ec = make_error_code(errc::unsupported_value);
    }
    return flow::next;
}

/** Present an event writer as a visitor, so a cursor pump writes into an encoder.
    @tparam W Event writer.
*/
template <class W>
struct encoder_visitor {
    /** The borrowed event writer. */
    W& writer;

    /** Forward one event with loss checking.
        @param e Event to forward.
        @param ec Set on refusal or encoder failure.
        @return flow::next, so a pump continues until the cursor ends or ec is set.
    */
    flow operator()(event const& e, boost::system::error_code& ec) {
        return wire::forward(e, writer, ec);
    }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_BRIDGE_HPP
