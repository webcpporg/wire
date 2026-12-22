// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Forward generic events into an event writer that declares only what its
// format represents: what it lacks, fragments and values outside its domain
// are refused and write nothing, and a pump stops on the first refusal.

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <ios>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;
using result = boost::system::result<void>;

namespace {

// tag::writer[]
// An event writer for a format of arrays, maps, text and 64-bit signed
// integers, with counted arrays. It has no bytes, no floating point and no
// fragments, so it declares no operation for them.
class trace_writer {
    std::string out_;

    result put(std::string_view token) {
        out_ += out_.empty() ? "" : " ";
        out_ += token;
        return {};
    }

public:
    [[nodiscard]] std::string const& output() const { return out_; }

    result begin_array(std::optional<std::uint64_t> count) {
        if (!count) {
            return wire::make_error_code(wire::errc::unsupported_shape);  // counts are required
        }
        return put("[" + std::to_string(*count));
    }

    result end_array() { return put("]"); }

    result begin_map(std::optional<std::uint64_t> /*count*/) { return put("{"); }

    result end_map() { return put("}"); }

    result text(std::string_view s) { return put('"' + std::string(s) + '"'); }

    // The value is -1 - argument when negative: only the int64 range is representable.
    result integer(bool negative, std::uint64_t argument) {
        constexpr auto max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (argument > max) {
            return wire::make_error_code(wire::errc::unsupported_value);
        }
        auto const value = static_cast<std::int64_t>(argument);
        return put(std::to_string(negative ? -1 - value : value));
    }

    // The error of a failed result, which forward reports.
    static error_code error_of(result const& r) { return r.error(); }
};

// end::writer[]

// A cursor over recorded events, primed at construction.
class recorded {
    std::vector<wire::event> events_;
    std::size_t at_{};

public:
    explicit recorded(std::vector<wire::event> events) : events_(std::move(events)) {}

    [[nodiscard]] bool done() const { return at_ == events_.size(); }

    [[nodiscard]] wire::event current() const { return events_[at_]; }

    [[nodiscard]] std::size_t position() const { return at_; }

    void next(error_code& /*ec*/) { ++at_; }
};

wire::event container(wire::event_kind kind, std::optional<std::uint64_t> count = {}) {
    wire::event e{};
    e.kind = kind;
    e.count = count;
    return e;
}

}  // namespace

int main() {
    // tag::forward[]
    trace_writer writer;
    error_code ec;
    for (auto const& e : {
             container(wire::event_kind::begin_map, 2),
             wire::make_text("name"),
             wire::make_text("demo"),
             wire::make_text("sizes"),
             container(wire::event_kind::begin_array, 2),
             wire::make_integer(-5),
             wire::make_unsigned(42),
             container(wire::event_kind::end_array),
             container(wire::event_kind::end_map),
         }) {
        wire::forward(e, writer, ec);
    }
    std::cout << "forwarded: " << writer.output() << " (" << (ec ? ec.message() : "ok") << ")\n";
    // end::forward[]

    // tag::refused[]
    // Each refusal writes nothing: the writer's output is unchanged.
    std::string const before = writer.output();
    std::array<std::byte, 2> const payload{std::byte{1}, std::byte{2}};
    auto fragment = wire::make_text("de");
    fragment.partial = true;
    auto const show = [&](char const* label, wire::event const& e) {
        error_code refused;
        wire::forward(e, writer, refused);
        std::cout << label << ": " << refused.message() << '\n';
    };
    show("bytes", wire::make_bytes(payload));
    show("fragment", fragment);
    show("2^63", wire::make_unsigned(std::uint64_t{1} << 63U));
    show("unsized array", container(wire::event_kind::begin_array));
    std::cout << "unchanged: " << std::boolalpha << (writer.output() == before) << '\n';
    // end::refused[]

    // tag::pump[]
    // A cursor pumped into the writer through encoder_visitor stops on the first refusal and
    // stays on the refused event.
    trace_writer target;
    wire::encoder_visitor<trace_writer> visitor{target};
    recorded input({
        container(wire::event_kind::begin_array, 2),
        wire::make_text("ok"),
        wire::make_bytes(payload),
        container(wire::event_kind::end_array),
    });
    error_code pumped;
    wire::drive(input, visitor, pumped);
    std::cout << "pump: " << target.output() << ", " << pumped.message() << " at event "
              << input.position() << '\n';
    // end::pump[]
}
