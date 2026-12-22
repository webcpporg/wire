// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {

// Accept any fragment to make the bridge solely responsible for validation.
struct accepting_writer {
    wire::fragment_state fragments{};
    std::size_t calls{};
    std::string output;

    bool fragment(wire::event const& e, bool first) {
        BOOST_TEST_EQ(first, output.empty());
        ++calls;
        output.append(wire::as_text(e.data));
        return true;
    }

    static error_code error_of(bool /*result*/) { return wire::errc::sink_rejected; }
};

void refused_without_writing(accepting_writer& writer, wire::event const& event) {
    auto const before = writer.fragments;
    auto const calls = writer.calls;
    auto const bytes = writer.output;
    error_code ec;
    BOOST_TEST(wire::forward(event, writer, ec) == wire::flow::next);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    BOOST_TEST_EQ(writer.calls, calls);
    BOOST_TEST_EQ(writer.output, bytes);
    BOOST_TEST_EQ(writer.fragments.remaining, before.remaining);
    BOOST_TEST_EQ(writer.fragments.total, before.total);
    BOOST_TEST_EQ(writer.fragments.depth, before.depth);
    BOOST_TEST(writer.fragments.where == before.where);
    BOOST_TEST(writer.fragments.kind == before.kind);
}

void missing_fragment_total(wire::event_kind kind) {
    accepting_writer writer;
    // Exercise both the opening and the continuation. Retry each exact
    // fragment with the total restored on the same writer.
    for (bool const first : {true, false}) {
        std::string_view const payload = first ? "a" : "b";
        auto part = kind == wire::event_kind::text ? wire::make_text(payload)
                                                   : wire::make_bytes(wire::as_bytes(payload));
        part.depth = 2;
        part.where = wire::position::element;
        part.partial = first;
        part.count.reset();
        refused_without_writing(writer, part);

        part.count = 2;
        auto other = part;
        other.kind = wire::event_kind::integer;
        refused_without_writing(writer, other);

        error_code ec;
        BOOST_TEST(wire::forward(part, writer, ec) == wire::flow::next);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(writer.calls, first ? 1u : 2u);
        BOOST_TEST_EQ(writer.output, first ? "a" : "ab");
        BOOST_TEST_EQ(writer.fragments.remaining, first ? 1u : 0u);
    }
}

}  // namespace

int main() {
    missing_fragment_total(wire::event_kind::text);
    missing_fragment_total(wire::event_kind::bytes);
    return boost::report_errors();
}
