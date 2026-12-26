// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/throw_exception.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <initializer_list>
#include <list>
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {

// An indexed cursor with independent counters for its two ways of advancing.
struct cursor {
    std::span<wire::event const> events;
    std::size_t after_subtree{};
    std::size_t at{};
    std::size_t advances{};
    std::size_t skips{};
    bool refuse{};
    error_code failure{};

    [[nodiscard]] bool done() const { return failure || at == events.size(); }

    [[nodiscard]] error_code error() const { return failure; }

    [[nodiscard]] wire::event current() const { return events[at]; }

    void advance_to(std::size_t position, error_code& ec) {
        if (refuse) {
            failure = wire::errc::incomplete;
        }
        ec = failure;
        if (!ec) {
            at = position;
        }
    }

    void next(error_code& ec) {
        ++advances;
        advance_to(at + 1, ec);
    }

    void skip(error_code& ec) {
        ++skips;
        advance_to(after_subtree, ec);
    }
};

void cursor_control() {
    using enum wire::event_kind;
    std::array const events{
        wire::event{.kind = begin_array},
        wire::make_integer(1),
        wire::event{.kind = end_array},
        wire::make_integer(2),
        wire::make_integer(3),
    };
    cursor in{.events = events, .after_subtree = 3};
    std::vector<wire::event_kind> visited;
    auto skip = [&](wire::event const& e, error_code&) {
        visited.push_back(e.kind);
        return wire::flow::skip;
    };
    error_code ec;
    BOOST_TEST(wire::drive(in, skip, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec && in.done());
    BOOST_TEST(visited == (std::vector{begin_array, integer, integer}));
    BOOST_TEST_EQ(in.skips, 1u);
    BOOST_TEST_EQ(in.advances, 2u);

    // A failing advance takes precedence over stop, and a failing native
    // skip must not fall back to walking descendants. Both errors persist.
    for (auto const action : {wire::flow::stop, wire::flow::skip}) {
        cursor broken{.events = events, .after_subtree = 3, .refuse = true};
        std::size_t deliveries = 0;
        auto visitor = [&](wire::event const&, error_code&) {
            ++deliveries;
            return action;
        };
        for (int attempt = 0; attempt < 2; ++attempt) {
            ec.clear();
            BOOST_TEST(wire::drive(broken, visitor, ec) == wire::drive_status::failed);
            BOOST_TEST(broken.done() && ec == wire::errc::incomplete);
            BOOST_TEST_EQ(deliveries, 1u);
            BOOST_TEST_EQ(broken.skips, action == wire::flow::skip ? 1u : 0u);
            BOOST_TEST_EQ(broken.advances, action == wire::flow::stop ? 1u : 0u);
        }
    }
}

// A writer with a transient refusal. It never accepts bytes on failure.
struct fragment_writer {
    wire::fragment_state fragments{};
    std::size_t reject{};
    std::size_t attempts{};
    std::string accepted;

    bool fragment(wire::event const& e, bool first) {
        BOOST_TEST_EQ(first, accepted.empty());
        if (attempts++ == reject) {
            return false;
        }
        accepted.append(wire::as_text(e.data));
        return true;
    }

    static error_code error_of(bool /*result*/) { return wire::errc::sink_rejected; }
};

wire::event part(std::string_view bytes, bool partial) {
    auto e = wire::make_text(bytes);
    e.count = 6;
    e.where = wire::position::element;
    e.depth = 1;
    e.partial = partial;
    return e;
}

// A conflicting parent must be refused before reaching the writer.
void wrong_parent(fragment_writer& writer, wire::event const& next) {
    auto const attempts = writer.attempts;
    auto const remaining = writer.fragments.remaining;
    for (bool const change_depth : {false, true}) {
        auto other = next;
        if (change_depth) {
            ++other.depth;
        } else {
            other.where = wire::position::key;
        }
        error_code ec;
        wire::forward(other, writer, ec);
        BOOST_TEST(ec == wire::errc::unsupported_value);
        BOOST_TEST_EQ(writer.attempts, attempts);
        BOOST_TEST_EQ(writer.fragments.remaining, remaining);
    }
}

void fragment_retries() {
    std::array const events{part("ab", true), part("cd", true), part("ef", false)};
    constexpr std::string_view expected = "abcdef";
    for (std::size_t fail = 0; fail < events.size(); ++fail) {
        cursor in{.events = events};
        fragment_writer writer{.reject = fail, .accepted = {}};
        wire::encoder_visitor visitor{writer};
        error_code ec;
        BOOST_TEST(wire::drive(in, visitor, ec) == wire::drive_status::failed);
        BOOST_TEST(ec == wire::errc::sink_rejected);
        BOOST_TEST_EQ(in.at, fail);
        BOOST_TEST_EQ(writer.accepted, expected.substr(0, 2 * fail));
        auto const remaining = fail == 0 ? 0 : expected.size() - (2 * fail);
        BOOST_TEST_EQ(writer.fragments.remaining, remaining);
        if (fail != 0) {
            wrong_parent(writer, events[fail]);
        }
        ec.clear();
        BOOST_TEST(wire::drive(in, visitor, ec) == wire::drive_status::completed);
        BOOST_TEST(!ec && in.done());
        BOOST_TEST_EQ(in.advances, events.size());
        BOOST_TEST_EQ(writer.accepted, expected);
        BOOST_TEST_EQ(writer.attempts, events.size() + 1);
        BOOST_TEST_EQ(writer.fragments.remaining, 0u);
    }
}

struct checked_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, int>;

    static error_code error(wire::errc code) {
        if (code == wire::errc::sink_rejected) {
            return boost::system::errc::make_error_code(boost::system::errc::no_buffer_space);
        }
        return wire::make_error_code(code);
    }
};

struct sample_row {
    int value{};
    std::string text;
};
BOOST_DESCRIBE_STRUCT(sample_row, (), (value, text))

struct row_binding : checked_binding {
    template <class T>
    static constexpr bool map_key = std::same_as<T, int>;

    template <class T>
    static constexpr bool leaf = std::same_as<T, int> || std::same_as<T, std::string>;
};

struct event_source {
    std::span<wire::event const> input;
    std::size_t pos{};

    wire::event operator()(bool bytes, error_code& ec) {
        BOOST_TEST(!bytes);
        if (pos == input.size()) {
            ec = wire::errc::incomplete;
            return {};
        }
        return input[pos++];
    }
};

void complete_value() {
    using enum wire::event_kind;
    std::array const events{
        wire::event{.kind = begin_array},
        wire::event{.kind = begin_map},
        wire::make_text("extra"),
        wire::event{.kind = tag},
        wire::event{.kind = begin_array},
        wire::event{.kind = begin_map},
        wire::event{.kind = end_map},
        wire::event{.kind = end_array},
        part("te", true),
        wire::make_text("xt"),
        part("he", true),
        wire::make_text("llo"),
        wire::make_text("value"),
        wire::make_integer(17),
        wire::event{.kind = end_map},
        wire::event{.kind = end_array},
        wire::make_integer(11),
    };
    error_code ec = wire::errc::invalid_state;
    std::vector<sample_row> out(3);
    auto const* const storage = out.data();
    event_source in{.input = events};
    wire::read_value<row_binding>(out, in, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
    BOOST_TEST_EQ(in.pos, 3u);
    wire::project_options const opt{.unknown = wire::unknown_keys::ignore};
    for (std::size_t n = 0; n < events.size() - 1; ++n) {
        event_source cut{.input = std::span(events).first(n)};
        wire::read_value<row_binding>(out, cut, ec, opt);
        BOOST_TEST(ec == wire::errc::incomplete);
        BOOST_TEST_EQ(cut.pos, n);
        BOOST_TEST_EQ(out.size(), 3u);
    }
    in.pos = 0;
    wire::read_value<row_binding>(out, in, ec, opt);
    BOOST_TEST(!ec && out.data() == storage && out.size() == 1);
    BOOST_TEST(!out.empty() && out.front().value == 17 && out.front().text == "hello");
    BOOST_TEST_EQ(in.pos, events.size() - 1);
    int last = 0;
    wire::read_value<row_binding>(last, in, ec);
    BOOST_TEST(!ec && last == 11 && in.pos == events.size());

    auto invalid = events;
    invalid[12] = wire::make_text("text");
    event_source duplicate{.input = invalid};
    wire::read_value<row_binding>(out, duplicate, ec, opt);
    BOOST_TEST(ec == wire::errc::duplicate_key && duplicate.pos == 13);
    invalid[12] = wire::event{.kind = end_map};
    event_source missing{.input = invalid};
    wire::read_value<row_binding>(out, missing, ec, opt);
    BOOST_TEST(ec == wire::errc::missing_field && missing.pos == 13);
}

void complete_map() {
    using enum wire::event_kind;
    std::array const events{
        wire::event{.kind = begin_map}, wire::make_integer(7),    wire::event{.kind = begin_array},
        wire::make_text("blue"),        wire::make_text("green"), wire::event{.kind = end_array},
        wire::event{.kind = end_map},
    };
    std::map<int, std::vector<std::string>> out{{1, {"old"}}};
    error_code ec;
    event_source wrong{.input = std::span(events).subspan(1)};
    wire::read_value<row_binding>(out, wrong, ec);
    BOOST_TEST(ec == wire::errc::type_mismatch && out.size() == 1 && out.contains(1));

    event_source partial{.input = std::span(events).first(5)};
    wire::read_value<row_binding>(out, partial, ec);
    BOOST_TEST(ec == wire::errc::incomplete && out.empty());

    event_source in{.input = events};
    wire::read_value<row_binding>(out, in, ec);
    BOOST_TEST(!ec && in.pos == events.size());
    decltype(out) const expected{{7, {"blue", "green"}}};
    BOOST_TEST(out == expected);
}

void consecutive_roots() {
    std::array const events{wire::make_integer(7), wire::make_integer(11)};
    cursor in{.events = events};
    int first = 0;
    wire::typed_reader<int, checked_binding> reader(first);
    error_code ec;
    BOOST_TEST(wire::drive(in, reader, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec && reader.done() && first == 7);
    BOOST_TEST_EQ(in.at, 1u);

    // A completed reader cannot claim the next root, even after the caller resumes the pump.
    BOOST_TEST(wire::drive(in, reader, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == wire::errc::invalid_state && reader.done() && first == 7);
    BOOST_TEST(!in.done() && in.current().argument == 11);
    BOOST_TEST_EQ(in.advances, 1u);
    BOOST_TEST_EQ(in.skips, 0u);

    ec.clear();
    int second = 0;
    wire::typed_reader<int, checked_binding> next(second);
    BOOST_TEST(wire::drive(in, next, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec && next.done() && second == 11 && in.done());
    BOOST_TEST_EQ(in.advances, 2u);
}

#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
struct construction_failure : std::exception {};

struct throwing_binding : row_binding {
    struct key_state {
        [[nodiscard]] static bool feed(std::span<std::byte const> data) {
            if (data.size() == 1) {
                boost::throw_exception(construction_failure{});
            }
            return true;
        }

        [[nodiscard]] static bool finish() { return true; }
    };
};

void interrupted_key() {
    using enum wire::event_kind;
    sample_row out;
    wire::typed_reader<sample_row, throwing_binding> reader(out);
    error_code ec;
    reader(wire::event{.kind = begin_map}, ec);
    reader(wire::make_text("text"), ec);
    reader(wire::make_text("hello"), ec);
    reader(wire::make_text("value"), ec);
    reader(wire::make_integer(17), ec);
    BOOST_TEST(!ec && !reader.done());
    BOOST_TEST_THROWS(reader(wire::make_text("x"), ec), construction_failure);
    reader(wire::event{.kind = end_map}, ec);
    BOOST_TEST(ec == wire::errc::type_mismatch && !reader.done());
}

// A staged root has no allocator. Mapped values get a per-destination construction counter.
struct guarded_number {
    struct allocator_type {
        std::size_t* attempts{};
    };

    int value{};

    guarded_number() { boost::throw_exception(construction_failure{}); }

    explicit guarded_number(int initial) : value(initial) {}

    explicit guarded_number(allocator_type const& probe) {
        if (++*probe.attempts == 2) {
            boost::throw_exception(construction_failure{});
        }
    }
};

struct number_map : std::map<int, guarded_number> {
    guarded_number::allocator_type probe;

    [[nodiscard]] guarded_number::allocator_type get_allocator() const noexcept { return probe; }
};

struct number_binding : checked_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, guarded_number> || std::same_as<T, int>;

    template <class T>
    static constexpr bool map_key = std::same_as<T, int>;

    static wire::accept accept_leaf(guarded_number& out, wire::event const& e, error_code& ec) {
        auto const number = wire::to_integer<int>(e);
        if (!number) {
            ec = number.error();
            return wire::accept::failed;
        }
        out.value = *number;
        return wire::accept::complete;
    }
};

void interrupted_construction(cursor& in, auto& reader, std::size_t rejected) {
    error_code ec;
    BOOST_TEST_THROWS(wire::drive(in, reader, ec), construction_failure);
    BOOST_TEST(!ec && !reader.done() && !in.done());
    BOOST_TEST_EQ(in.at, rejected);
    for (int attempt = 0; attempt < 2; ++attempt) {
        ec.clear();
        BOOST_TEST(wire::drive(in, reader, ec) == wire::drive_status::failed);
        BOOST_TEST(ec == wire::errc::invalid_state && !reader.done());
        BOOST_TEST(!in.error() && !in.done());
        BOOST_TEST_EQ(in.at, rejected);
        BOOST_TEST_EQ(in.advances, rejected);
    }
}

void interrupted_map_value() {
    using enum wire::event_kind;
    std::array const events{
        wire::event{.kind = begin_map, .count = 2},
        wire::event{.kind = integer, .where = wire::position::key, .depth = 1, .argument = 1},
        wire::event{.kind = integer, .where = wire::position::value, .depth = 1, .argument = 7},
        wire::event{.kind = integer, .where = wire::position::key, .depth = 1, .argument = 2},
        wire::event{.kind = integer, .where = wire::position::value, .depth = 1, .argument = 11},
        wire::event{.kind = end_map},
    };
    std::size_t attempts = 0;
    number_map out;
    out.probe.attempts = &attempts;
    cursor in{.events = events};
    wire::typed_reader<number_map, number_binding> reader(out);
    // The second key triggers construction of its mapped value before the cursor advances.
    interrupted_construction(in, reader, 3);
    BOOST_TEST_EQ(attempts, 2u);
    BOOST_TEST(out.size() == 1 && out.contains(1) && out.at(1).value == 7);

    cursor replay{.events = events};
    wire::typed_reader<number_map, number_binding> fresh(out);
    error_code ec;
    BOOST_TEST(wire::drive(replay, fresh, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec && fresh.done() && replay.done());
    BOOST_TEST_EQ(attempts, 4u);
    BOOST_TEST(out.size() == 2 && out.contains(1) && out.at(1).value == 7);
    BOOST_TEST(out.contains(2) && out.at(2).value == 11);
}

void interrupted_root() {
    std::array const events{wire::make_integer(7)};
    cursor in{.events = events};
    guarded_number out(42);
    wire::typed_reader<guarded_number, number_binding> reader(out);
    interrupted_construction(in, reader, 0);
    BOOST_TEST_EQ(out.value, 42);

    // A new reader in reuse mode can fill the existing object without staging a root.
    wire::typed_reader<guarded_number, number_binding, true> fresh(out);
    error_code ec;
    BOOST_TEST(wire::drive(in, fresh, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec && fresh.done() && in.done());
    BOOST_TEST_EQ(out.value, 7);
}
#endif

enum class rejection { full, boolean, pair, unchanged };

// A destination with room for one complete value. The void response tests
// that the reader verifies actual growth even when insertion reports nothing.
template <rejection Mode>
struct one_slot {
    std::list<int> values{99};
    std::size_t clears{};
    std::size_t attempts{};

    [[nodiscard]] auto begin() const { return values.begin(); }

    [[nodiscard]] auto end() const { return values.end(); }

    // Keep the explicit responses independent of the growth check.
    [[nodiscard]] auto size() const
        requires(Mode == rejection::unchanged)
    {
        return values.size();
    }

    void clear() {
        ++clears;
        values.clear();
    }

    [[nodiscard]] bool full() const { return Mode == rejection::full && !values.empty(); }

    auto push_back(int value) {
        ++attempts;
        bool const inserted = values.empty();
        if (inserted) {
            values.push_back(value);
        }
        if constexpr (Mode == rejection::boolean) {
            return inserted;
        } else if constexpr (Mode == rejection::pair) {
            return std::pair{values.begin(), inserted};
        }
    }
};

template <rejection Mode>
void refused_insertion() {
    using enum wire::event_kind;
    std::array const events{
        wire::event{.kind = begin_array},
        wire::make_integer(7),
        wire::make_integer(8),
        wire::event{.kind = end_array},
    };
    cursor in{.events = events};
    one_slot<Mode> out;
    static_assert(std::ranges::sized_range<one_slot<Mode> const> == (Mode == rejection::unchanged));
    wire::typed_reader<one_slot<Mode>, checked_binding> reader(out);
    error_code ec;
    BOOST_TEST(wire::drive(in, reader, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == boost::system::errc::no_buffer_space);
    BOOST_TEST_EQ(in.at, 2u);
    BOOST_TEST(!reader.done());
    BOOST_TEST_EQ(out.clears, 1u);
    BOOST_TEST_EQ(out.attempts, Mode == rejection::full ? 1u : 2u);
    BOOST_TEST(out.values == std::list{7});

    one_slot<Mode> fresh;
    event_source source{.input = events};
    wire::read_value<checked_binding>(fresh, source, ec);
    BOOST_TEST(ec == boost::system::errc::no_buffer_space);
    BOOST_TEST_EQ(source.pos, 3u);
    BOOST_TEST(fresh.values == std::list{7});
}

}  // namespace

int main() {
    cursor_control();
    consecutive_roots();
    complete_value();
    complete_map();
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
    interrupted_key();
    interrupted_map_value();
    interrupted_root();
#endif
    fragment_retries();
    refused_insertion<rejection::full>();
    refused_insertion<rejection::boolean>();
    refused_insertion<rejection::pair>();
    refused_insertion<rejection::unchanged>();
    return boost::report_errors();
}
