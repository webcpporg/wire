// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_CURSOR_HPP
#define WEBCPP_WIRE_CURSOR_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/event.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/container/small_vector.hpp>
#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace webcpp::wire {

/** A pull source of generic events over stable input.

    The contract every Wire cursor follows:
    - A cursor is primed by its constructor or factory: unless `done()`,
      `current()` is the first event.
    - `current()` is valid until the next call of `next` or `skip`. Payload
      slices borrow the cursor's input, which the caller keeps alive and
      unchanged; they never point into an expired caller buffer.
    - `next(ec)` advances by one event. Normal exhaustion makes `done()` true
      with ec clear. A failure sets ec, makes `done()` true and is sticky:
      every later call reports the same code.
    - An optional `error() const` returns the sticky error code, including
      failures before the first event was available.
    - `skip(ec)`, when provided, consumes the subtree opened by the current
      begin event and the matching end event, leaving the cursor after it.
    @tparam C Cursor type.
*/
template <class C>
concept event_cursor = requires(C& c, C const& cc, boost::system::error_code& ec) {
    { cc.done() } -> std::convertible_to<bool>;
    { cc.current() } -> std::convertible_to<event>;
    c.next(ec);
};

/** Skip the subtree of the current begin event with the cursor's own skip
    when it has one, otherwise by counting nested begin and end events.

    On a scalar event it advances by one event.
    @tparam C Cursor type.
    @param c Cursor whose current event opens a container, or a scalar.
    @param ec Set on failure.
*/
template <event_cursor C>
void skip_value(C& c, boost::system::error_code& ec) {
    if constexpr (requires { c.skip(ec); }) {
        c.skip(ec);
    } else {
        std::size_t depth = 0;
        do {
            event const e = c.current();
            if (e.kind == event_kind::begin_array || e.kind == event_kind::begin_map) {
                ++depth;
            } else if (e.kind == event_kind::end_array || e.kind == event_kind::end_map) {
                --depth;
            }
            c.next(ec);
        } while (!ec && depth != 0 && !c.done());
    }
}

/** How a pump returned. */
enum class drive_status : std::uint8_t {
    /** The cursor is exhausted. */
    completed,
    /** The visitor stopped after consuming an event; call again to resume. */
    stopped,
    /** The cursor or the visitor reported an error. */
    failed,
};

/** Pump events from a cursor into a visitor.

    Each event is delivered once. When the visitor returns flow::stop the
    event counts as consumed: the cursor advances past it before the pump
    returns, so resuming never redelivers it. flow::skip on a begin event
    consumes the subtree. A visitor error leaves the cursor on the rejected
    event and is returned unchanged.
    @tparam C Cursor type.
    @tparam V Visitor type.
    @param in Primed cursor.
    @param out Visitor.
    @param ec Clear on entry; set on failure.
    @return Why the pump returned.
    @see "Events and cursors"
*/
template <event_cursor C, visitor V>
drive_status drive(C& in, V& out, boost::system::error_code& ec) {
    auto const check_error = [&] {
        if constexpr (requires(C const& cursor) {
                          { cursor.error() } -> std::convertible_to<boost::system::error_code>;
                      }) {
            if (!ec) {
                ec = std::as_const(in).error();
            }
        }
    };
    check_error();
    while (!ec && !in.done()) {
        event const e = in.current();
        auto const action = out(e, ec);
        if (ec) {
            return drive_status::failed;
        }
        if (action == flow::skip &&
            (e.kind == event_kind::begin_array || e.kind == event_kind::begin_map)) {
            skip_value(in, ec);
            check_error();
            continue;
        }
        in.next(ec);
        check_error();
        if (action == flow::stop) {
            return ec ? drive_status::failed : drive_status::stopped;
        }
    }
    return ec ? drive_status::failed : drive_status::completed;
}

/** Compute the position and depth of each event from the container events.

    Cursors that do not know whether a value is a key share this tracker. A
    map alternates key and value; a sequence holds elements. Tags and
    partial fragments do not complete a value.
*/
class position_tracker {
    struct frame {
        bool map;
        bool expect_value;
    };

    boost::container::small_vector<frame, 16> stack_;

public:
    /** Annotate one event and update the nesting state.

        An end event is annotated with the position of the container it
        closes. A container completes its key or value position when it
        closes; a tag or a partial fragment completes nothing.
        @param e Event to annotate in place.
    */
    void annotate(event& e) {
        bool const opening = e.kind == event_kind::begin_array || e.kind == event_kind::begin_map;
        bool const closing = e.kind == event_kind::end_array || e.kind == event_kind::end_map;
        if (closing && !stack_.empty()) {
            stack_.pop_back();
        }
        e.depth = static_cast<std::uint32_t>(stack_.size());
        if (stack_.empty()) {
            e.where = position::root;
        } else if (!stack_.back().map) {
            e.where = position::element;
        } else {
            e.where = stack_.back().expect_value ? position::value : position::key;
        }
        if (opening) {
            stack_.push_back({.map = e.kind == event_kind::begin_map, .expect_value = false});
            return;
        }
        bool const completes = closing || (e.kind != event_kind::tag && !e.partial);
        if (completes && !stack_.empty() && stack_.back().map) {
            stack_.back().expect_value = !stack_.back().expect_value;
        }
    }

    /** Forget all state. */
    void reset() noexcept { stack_.clear(); }

    /** Current nesting depth.
        @return The number of containers open after the last annotated event.
    */
    [[nodiscard]] std::size_t depth() const noexcept { return stack_.size(); }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_CURSOR_HPP
