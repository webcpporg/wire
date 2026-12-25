// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/throw_exception.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <forward_list>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {

struct binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, int> || std::same_as<T, std::string>;

    template <class T>
    static constexpr bool map_key = std::same_as<T, std::string>;
};

struct record {
    std::map<std::string, std::vector<int>> tags;
    int id{};
};
BOOST_DESCRIBE_STRUCT(record, (), (tags, id))

// Refuse each operation once. The accepted trace must match an independent
// transcript, including key order and empty containers.
struct retry_writer {
    // A move-only response also verifies that every layer returns the
    // writer's actual result, including the payload of a successful call.
    struct response {
        std::unique_ptr<std::string> value{};

        explicit operator bool() const noexcept { return value != nullptr; }

        bool operator!() const = delete;
        bool operator&&(bool) const = delete;
        friend bool operator&&(bool, response const&) = delete;
    };

    bool sort{};
    std::vector<std::string> attempts;
    std::optional<std::size_t> direct_budget{};

    response offer(std::string_view token) {
        attempts.emplace_back(token);
        if (direct_budget ? attempts.size() > *direct_budget : attempts.size() % 2 != 0) {
            return {};
        }
        return {.value = std::make_unique<std::string>(token)};
    }

    static wire::key_order record_order() { return wire::key_order::length_first; }

    response begin_record(std::size_t size, std::array<std::string_view, 2> const& keys) {
        BOOST_TEST_EQ(size, 2u);
        BOOST_TEST_EQ(keys.front(), "tags");
        BOOST_TEST_EQ(keys.back(), "id");
        return offer("{");
    }

    response field(std::string_view key) { return offer(key); }

    response end_record() { return offer("}"); }

    [[nodiscard]] bool sort_map_keys() const { return sort; }

    [[nodiscard]] bool map_key_less(std::string const& a, std::string const& b) const {
        BOOST_TEST(sort);
        return a > b;
    }

    response begin_map(std::optional<std::size_t> size) {
        BOOST_TEST(size == 2u);
        return offer("(");
    }

    response map_key(std::string const& key) { return offer(key); }

    response end_map() { return offer(")"); }

    response begin_sequence(std::optional<std::size_t> size) {
        return offer(size ? "[" + std::to_string(*size) : "[?");
    }

    response end_sequence() { return offer("]"); }

    response leaf(int value) { return offer(std::to_string(value)); }
};

template <class T>
void retry_every_step(T const& source, bool sort, std::span<std::string_view const> expected) {
    // Direct writing must stop at the first refusal, including on close.
    for (std::size_t budget = 0; budget <= expected.size(); ++budget) {
        retry_writer direct{.sort = sort, .attempts = {}, .direct_budget = budget};
        BOOST_TEST_EQ(wire::write_direct<binding>(source, direct), budget == expected.size());
        auto const submitted = (std::min)(budget + 1, expected.size());
        BOOST_TEST(std::ranges::equal(direct.attempts, expected.first(submitted)));
    }
    wire::output_traversal<T, binding> next(source);
    retry_writer writer{.sort = sort, .attempts = {}};
    BOOST_TEST(!next.done());
    for (auto const token : expected) {
        for (bool const accept : {false, true}) {
            auto const before = writer.attempts.size();
            auto const result = next(writer);
            BOOST_TEST_EQ(static_cast<bool>(result), accept);
            if (result) {
                BOOST_TEST_EQ(*result.value, token);
            }
            if (!BOOST_TEST_EQ(writer.attempts.size(), before + 1)) {
                return;
            }
            BOOST_TEST_EQ(writer.attempts.back(), token);
            BOOST_TEST_EQ(next.done(), accept && writer.attempts.size() == 2 * expected.size());
        }
    }
}

// A map accepted in its source order needs no table of entry pointers.
template <class Map>
void map_order_storage(Map const& entries, bool sort, bool reorder) {
    wire::detail::output_state<Map, binding> state;
    retry_writer writer{.sort = sort, .attempts = {}, .direct_budget = 1};
    if (!BOOST_TEST(static_cast<bool>(state(entries, writer)))) {
        return;
    }
    BOOST_TEST_EQ(state.order.capacity() != 0, reorder);
}

// Range-for would call these non-callable names. The ranges customization
// points instead find the hidden friends, with a separate sentinel.
template <class Container>
struct adl_source : Container {
    enum { begin, end };

    friend auto begin(adl_source const& source) {
        using difference = std::ranges::range_difference_t<Container const>;
        return std::counted_iterator(source.Container::begin(),
                                     static_cast<difference>(source.size()));
    }

    friend std::default_sentinel_t end(adl_source const& /*source*/) { return {}; }
};

void adl_sources() {
    using numbers = adl_source<std::vector<int>>;
    using dictionary = adl_source<std::map<std::string, int>>;
    static_assert(wire::sequence_for<numbers, binding> &&
                  !std::ranges::common_range<numbers const>);
    static_assert(wire::map_for<dictionary, binding> &&
                  !std::ranges::common_range<dictionary const>);
    numbers const values{{1, 2}};
    dictionary const entries{{{"a", 3}, {"b", 4}}};
    retry_every_step(values, false, std::array{"[2"sv, "1"sv, "2"sv, "]"sv});
    retry_every_step(entries, false, std::array{"("sv, "a"sv, "3"sv, "b"sv, "4"sv, ")"sv});
    retry_every_step(entries, true, std::array{"("sv, "b"sv, "4"sv, "a"sv, "3"sv, ")"sv});
}

struct empty_record {};
BOOST_DESCRIBE_STRUCT(empty_record, (), ())

struct observing_writer {
    mutable std::size_t calls{};

    [[nodiscard]] wire::key_order record_order() const {
        ++calls;
        return wire::key_order::declaration;
    }

    static bool begin_record(std::size_t size) { return size == 0; }

    static bool end_record() { return true; }
};

void empty_record_order() {
    empty_record const value;
    observing_writer direct;
    observing_writer resumed;
    BOOST_TEST(wire::write_direct<binding>(value, direct));
    wire::output_traversal<empty_record, binding> next(value);
    BOOST_TEST(next(resumed));
    BOOST_TEST(next(resumed));
    BOOST_TEST(next.done());
    BOOST_TEST_EQ(resumed.calls, 1u);
    BOOST_TEST_EQ(direct.calls, resumed.calls);
}

// A fixed permutation takes precedence over the inherited runtime selector.
struct fixed_writer : retry_writer {
    using static_record_names =
        std::integral_constant<wire::key_order, wire::key_order::declaration>;
    using verify_source_extent = void;
    using verify_source_order = void;
    std::size_t fields{};

    template <class Layout, std::size_t Index>
    response static_field() {
        ++fields;
        return field(Layout::declared[Index]);
    }
};

struct unchecked_writer : retry_writer {
    using verify_source_order = std::false_type;
    using verify_source_extent = std::false_type;
};

struct reported_sequence : std::vector<int> {
    std::size_t reported{};

    [[nodiscard]] std::size_t size() const noexcept { return reported; }
};

void check_selected_constraints() {
    std::map<std::string, int> const entries{{"a", 1}, {"b", 2}};
    unchecked_writer plain;
    plain.direct_budget = 32;
    BOOST_TEST(wire::write_direct<binding>(entries, plain));
    reported_sequence items;
    items.push_back(7);
    for (auto const count : {0u, 1u, 2u}) {
        items.reported = count;
        fixed_writer checked;
        checked.direct_budget = 32;
        BOOST_TEST_EQ(wire::write_direct<binding>(items, checked), count == 1u);
        BOOST_TEST_EQ(checked.attempts.size(), count == 0u ? 1u : count == 1u ? 3u : 2u);
        BOOST_TEST(wire::write_direct<binding>(items, plain));
    }
}

void fixed_order() {
    record const item{.tags = {{"a", {}}, {"b", {}}}, .id = 3};
    fixed_writer direct;
    direct.sort = true;
    direct.direct_budget = 32;
    BOOST_TEST(wire::write_direct<binding>(item, direct));
    BOOST_TEST_EQ(direct.fields, 2u);
    BOOST_TEST_EQ(direct.attempts.at(1), "tags");
    fixed_writer resumed;
    resumed.sort = true;
    resumed.direct_budget = 32;
    wire::output_traversal<record, binding> next(item);
    while (!next.done()) {
        if (!BOOST_TEST(static_cast<bool>(next(resumed)))) {
            return;
        }
    }
    BOOST_TEST(std::ranges::equal(direct.attempts, resumed.attempts));

    fixed_writer refused;
    refused.direct_budget = 1;
    BOOST_TEST(!wire::write_direct<binding>(item, refused));
    BOOST_TEST_EQ(refused.fields, 1u);
    BOOST_TEST_EQ(refused.attempts.size(), 2u);
}

void traversal_retries() {
    record const item{.tags = {{"a", {}}, {"b", {4, 5}}}, .id = 3};
    constexpr auto sorted = std::to_array<std::string_view>({
        "{",
        "id",
        "3",
        "tags",
        "(",
        "b",
        "[2",
        "4",
        "5",
        "]",
        "a",
        "[0",
        "]",
        ")",
        "}",
    });
    constexpr auto natural = std::to_array<std::string_view>({
        "{",
        "id",
        "3",
        "tags",
        "(",
        "a",
        "[0",
        "]",
        "b",
        "[2",
        "4",
        "5",
        "]",
        ")",
        "}",
    });
    map_order_storage(item.tags, false, false);
    map_order_storage(item.tags, true, true);
    std::map<std::string, std::vector<int>, std::greater<>> const descending{item.tags.begin(),
                                                                             item.tags.end()};
    map_order_storage(descending, true, false);
    retry_every_step(descending, true, std::span(sorted).subspan(4, 10));
    retry_every_step(item, true, sorted);
    retry_every_step(item, false, natural);
    retry_every_step(item.id, false, std::array{"3"sv});
    retry_every_step(std::forward_list<int>{1, 2}, false, std::array{"[?"sv, "1"sv, "2"sv, "]"sv});
}

struct calls {
    std::size_t plans{};
    std::size_t writes{};
};

enum class refusal { none, plan, write };

// A one-step encoder. A failing write deliberately leaves an undelivered
// prefix so that a reset must discard it before sending another root.
struct planned_format {
    using binding = ::binding;

    struct options_type {
        calls* observed{};
        refusal fail{};
    };

    struct pull_encoder {
        wire::packet_sink sink;
        options_type options;
        std::optional<std::size_t> planned{};
        bool finished{};

        [[nodiscard]] bool done() const { return finished; }
    };

    static pull_encoder make_encoder(wire::packet& packet, options_type options) {
        return {.sink = {&packet}, .options = options};
    }

    static void plan(std::string const& source, pull_encoder& encoder, error_code& ec) {
        ++encoder.options.observed->plans;
        if (encoder.options.fail == refusal::plan) {
            ec = wire::errc::output_limit_exceeded;
        } else {
            encoder.planned = source.size();
        }
    }

    template <class E>
    struct writer {
        E& encoder;

        bool leaf(std::string const& value) {
            BOOST_TEST(encoder.planned == value.size());
            ++encoder.options.observed->writes;
            error_code ec;
            encoder.sink.write(wire::as_bytes("<"), ec);
            if (encoder.options.fail == refusal::write) {
                return false;
            }
            encoder.sink.write_borrowed(wire::as_bytes(value), ec);
            encoder.sink.write(wire::as_bytes(">"), ec);
            encoder.finished = true;
            return !ec;
        }
    };

    static error_code error_of(bool /*result*/) { return wire::errc::sink_rejected; }
};

void serializer_recovery(refusal fail, wire::errc reason) {
    calls observed;
    wire::basic_serializer<planned_format> serial;
    std::string const old = "old";
    std::string const fresh = "new";
    std::array<char, 8> data{};
    error_code ec;
    serial.reset(&old, {.observed = &observed, .fail = fail});
    BOOST_TEST(serial.read(data.data(), 0, ec).empty());
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(observed.plans, 0u);
    for (int attempt = 0; attempt < 2; ++attempt) {
        ec.clear();
        BOOST_TEST(serial.read(data.data(), data.size(), ec).empty());
        BOOST_TEST(ec == reason);
        BOOST_TEST(!serial.done());
        BOOST_TEST_EQ(observed.plans, 1u);
        BOOST_TEST_EQ(observed.writes, fail == refusal::plan ? 0u : 1u);
    }
    serial.reset(&old, {.observed = &observed});
    BOOST_TEST_EQ(serial.read(data.data(), 2, ec), "<o");
    BOOST_TEST(!ec && !serial.done());
    auto const writes = observed.writes;
    BOOST_TEST_EQ(serial.read(data.data(), 1, ec), "l");
    BOOST_TEST_EQ(observed.writes, writes);
    BOOST_TEST_EQ(observed.plans, 2u);

    // Abandon a partially delivered borrowed segment and its copied suffix.
    serial.reset(&fresh, {.observed = &observed});
    BOOST_TEST_EQ(serial.read(data.data(), 5, ec), "<new>");
    BOOST_TEST(!ec && serial.done());
    BOOST_TEST_EQ(observed.plans, 3u);
    BOOST_TEST_EQ(observed.writes, writes + 1);
    serial.reset<std::string>(nullptr, {.observed = &observed});
    BOOST_TEST(serial.read(data.data(), data.size(), ec).empty());
    BOOST_TEST(ec == wire::errc::invalid_state);
    BOOST_TEST_EQ(observed.plans, 3u);
}

#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
struct interrupted_format : planned_format {
    struct binding : ::binding {
        static error_code error(wire::errc reason) {
            if (reason == wire::errc::invalid_state) {
                return boost::system::errc::make_error_code(
                    boost::system::errc::operation_canceled);
            }
            return wire::make_error_code(reason);
        }
    };

    static void plan(std::string const& source, pull_encoder& encoder, error_code& ec) {
        planned_format::plan(source, encoder, ec);
        // Interrupt only the first plan, after recording state in the encoder.
        if (encoder.options.observed->plans == 1) {
            boost::throw_exception(std::runtime_error("planning interrupted"));
        }
    }
};

void interrupted_plan() {
    calls observed;
    wire::basic_serializer<interrupted_format> serial;
    std::string const old = "old";
    std::string const fresh = "fresh";
    std::array<char, 8> data{};
    error_code ec;
    serial.reset(&old, {.observed = &observed});
    BOOST_TEST_THROWS(serial.read(data.data(), data.size(), ec), std::runtime_error);
    for (int attempt = 0; attempt < 2; ++attempt) {
        ec.clear();
        BOOST_TEST(serial.read(data.data(), data.size(), ec).empty());
        BOOST_TEST(ec == boost::system::errc::operation_canceled);
        BOOST_TEST(!serial.done());
        BOOST_TEST_EQ(observed.plans, 1u);
        BOOST_TEST_EQ(observed.writes, 0u);
    }
    serial.reset(&fresh, {.observed = &observed});
    BOOST_TEST_EQ(serial.read(data.data(), data.size(), ec), "<fresh>");
    BOOST_TEST(!ec && serial.done());
    BOOST_TEST_EQ(observed.plans, 2u);
    BOOST_TEST_EQ(observed.writes, 1u);
}
#endif

void segmented_packet() {
    wire::packet packet;
    wire::packet_sink const handle{&packet};
    std::string scratch(96, 'x');
    std::string const stable = "borrowed";
    error_code ec;
    handle.write({}, ec);
    handle.write_borrowed({}, ec);
    BOOST_TEST(packet.empty());
    handle.write(wire::as_bytes("head"), ec);
    handle.write(wire::as_bytes(scratch), ec);
    handle.write_borrowed(wire::as_bytes(stable), ec);
    scratch.assign(256, 'y');
    handle.write(wire::as_bytes(scratch), ec);
    handle.write(wire::as_bytes("tail"), ec);
    auto const expected = "head" + std::string(96, 'x') + stable + scratch + "tail";
    scratch.clear();
    BOOST_TEST_EQ(packet.copy_into({}), 0u);
    BOOST_TEST_EQ(handle.position(), expected.size());
    std::array<std::byte, 13> bytes{};
    std::string received;
    while (received.size() < expected.size()) {
        auto const copied = packet.copy_into(bytes);
        if (!BOOST_TEST(copied > 0 && copied <= bytes.size())) {
            return;
        }
        received.append(wire::as_text(std::span(bytes).first(copied)));
        BOOST_TEST_EQ(packet.empty(), received.size() == expected.size());
    }
    BOOST_TEST_EQ(received, expected);
    handle.write(wire::as_bytes("again"), ec);
    BOOST_TEST_EQ(packet.copy_into(bytes), 5u);
    BOOST_TEST_EQ(wire::as_text(std::span(bytes).first(5)), "again");
    BOOST_TEST_EQ(handle.position(), expected.size() + 5);
    BOOST_TEST(!ec);
}

template <wire::seekable_sink Sink>
void backpatch(Sink& sink) {
    error_code ec;
    sink.write(wire::as_bytes("abcd"), ec);
    sink.patch(1, wire::as_bytes("XY"), ec);
    sink.patch(4, {}, ec);
    BOOST_TEST(!ec);
    sink.patch(3, wire::as_bytes("12"), ec);
    BOOST_TEST(ec == wire::errc::invalid_state);
    ec.clear();
    sink.patch(std::numeric_limits<std::size_t>::max(), wire::as_bytes("z"), ec);
    BOOST_TEST(ec == wire::errc::invalid_state);
    BOOST_TEST_EQ(sink.position(), 4u);
}

void group_capacity() {
    error_code ec;
    std::string storage = "-----";
    wire::span_sink bounded(std::as_writable_bytes(std::span(storage)));
    BOOST_TEST_EQ(bounded.remaining(), 5u);
    bounded.write(wire::as_bytes("ab"), ec);
    wire::check_capacity(bounded, 3, ec);
    BOOST_TEST(!ec);
    wire::check_capacity(bounded, 4, ec);
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(storage, "ab---");
    BOOST_TEST_EQ(bounded.position(), 2u);
    BOOST_TEST_EQ(bounded.remaining(), 3u);
    ec.clear();
    wire::check_capacity<wire::span_sink&>(bounded, 4, ec);
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    ec.clear();

    wire::count_sink count;
    count.write(wire::as_bytes("x"), ec);
    auto const max_size = std::numeric_limits<std::size_t>::max();
    wire::check_capacity(count, max_size - 1, ec);
    BOOST_TEST(!ec);
    wire::check_capacity(count, max_size, ec);
    BOOST_TEST(ec == wire::errc::output_limit_exceeded);
    BOOST_TEST_EQ(count.position(), 1u);
    ec.clear();
    wire::check_capacity<wire::count_sink&>(count, max_size, ec);
    BOOST_TEST(ec == wire::errc::output_limit_exceeded);

    ec.clear();
    wire::append_sink const dynamic(storage);
    wire::check_capacity(dynamic, max_size, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(storage, "ab---");
}

void sink_boundaries() {
    std::string storage = "------";
    wire::span_sink bounded(std::as_writable_bytes(std::span(storage)));
    backpatch(bounded);
    error_code ec;
    bounded.write(wire::as_bytes("123"), ec);
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(storage, "aXYd--");
    ec.clear();
    bounded.write(wire::as_bytes("12"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(wire::as_text(bounded.written()), "aXYd12");
    std::string dynamic;
    wire::append_sink appended(dynamic);
    backpatch(appended);
    BOOST_TEST_EQ(dynamic, "aXYd");
}

}  // namespace

int main() {
    traversal_retries();
    fixed_order();
    empty_record_order();
    check_selected_constraints();
    adl_sources();
    serializer_recovery(refusal::plan, wire::errc::output_limit_exceeded);
    serializer_recovery(refusal::write, wire::errc::sink_rejected);
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
    interrupted_plan();
#endif
    segmented_packet();
    group_capacity();
    sink_boundaries();
    return boost::report_errors();
}
