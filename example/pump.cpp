// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Pump events from a cursor into visitors: one stops after each key and
// resumes without redelivery, one skips a subtree, and one rejects an event,
// which leaves the cursor on it.

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <iostream>
#include <utility>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {

// tag::cursor[]
// A cursor over recorded events, primed at construction. A format's cursor reads bytes instead.
class recorded {
    std::vector<wire::event> events_;
    std::size_t at_{};

public:
    explicit recorded(std::vector<wire::event> events) : events_(std::move(events)) {}

    [[nodiscard]] bool done() const { return at_ == events_.size(); }

    [[nodiscard]] wire::event current() const { return events_[at_]; }

    void next(error_code& /*ec*/) { ++at_; }
};

// end::cursor[]

wire::event container(wire::event_kind kind) {
    wire::event e{};
    e.kind = kind;
    return e;
}

// The events of {"name": "demo", "parts": [1, 2], "length": 42}.
std::vector<wire::event> entry_events() {
    using enum wire::event_kind;
    return {
        container(begin_map),     wire::make_text("name"), wire::make_text("demo"),
        wire::make_text("parts"), container(begin_array),  wire::make_unsigned(1),
        wire::make_unsigned(2),   container(end_array),    wire::make_text("length"),
        wire::make_unsigned(42),  container(end_map),
    };
}

char const* name(wire::drive_status status) {
    switch (status) {
        case wire::drive_status::completed: return "completed";
        case wire::drive_status::stopped: return "stopped";
        case wire::drive_status::failed: return "failed";
    }
    return "?";
}

void stop_at_keys() {
    // tag::stop[]
    recorded input(entry_events());
    wire::position_tracker where;
    auto visitor = [&](wire::event const& e, error_code& /*ec*/) {
        auto annotated = e;
        where.annotate(annotated);
        if (annotated.where != wire::position::key) {
            return wire::flow::next;
        }
        std::cout << "key " << wire::as_text(e.data) << '\n';
        // The key is consumed: the next call of drive starts after it.
        return wire::flow::stop;
    };
    error_code ec;
    wire::drive_status status{};
    while ((status = wire::drive(input, visitor, ec)) == wire::drive_status::stopped) {
        std::cout << "  resumed\n";
    }
    std::cout << "drive " << name(status) << '\n';
    // end::stop[]
}

void skip_arrays() {
    // tag::skip[]
    recorded input(entry_events());
    std::size_t delivered = 0;
    auto visitor = [&](wire::event const& e, error_code& /*ec*/) {
        ++delivered;
        // On a begin event, skip consumes the whole subtree without delivering it.
        return e.kind == wire::event_kind::begin_array ? wire::flow::skip : wire::flow::next;
    };
    error_code ec;
    auto const status = wire::drive(input, visitor, ec);
    std::cout << "skip: " << delivered << " of " << entry_events().size()
              << " events delivered, drive " << name(status) << '\n';
    // end::skip[]
}

void reject_integers() {
    // tag::reject[]
    recorded input(entry_events());
    auto visitor = [](wire::event const& e, error_code& ec) {
        if (e.kind == wire::event_kind::integer) {
            ec = wire::errc::unsupported_value;
        }
        return wire::flow::next;
    };
    error_code ec;
    auto const status = wire::drive(input, visitor, ec);
    // The cursor stays on the rejected event.
    std::cout << "reject: drive " << name(status) << ", " << ec.message() << ", current "
              << input.current().argument << '\n';
    // end::reject[]
}

}  // namespace

int main() {
    stop_at_keys();
    skip_arrays();
    reject_integers();
}
