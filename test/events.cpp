// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Format-independent contracts: the cursor pump, skipping, positions, typed
// input from fragmented events, the pull serializer engine and the bridge.

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {
namespace model {
struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))
}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace {

/** A toy binding: text strings, 64-bit integers, text keys. */
struct toy_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t> ||
                                 std::same_as<T, std::int64_t>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
};

/** Count fragments independently in each value, including adjacent values of the same type. */
struct counting_binding : toy_binding {
    template <class T>
        requires std::same_as<T, std::string>
    using leaf_state = std::size_t;

    static wire::accept accept_leaf(std::size_t& count, std::string& out, wire::event const& e,
                                    error_code& /*ec*/) {
        ++count;
        out.append(wire::as_text(e.data));
        if (e.partial) {
            return wire::accept::pending;
        }
        out += std::to_string(count);
        return wire::accept::complete;
    }
};

/** A cursor over recorded events, primed at construction. */
class vector_cursor {
    std::vector<wire::event> events_;
    std::size_t at_{};

public:
    explicit vector_cursor(std::vector<wire::event> events) : events_(std::move(events)) {}

    [[nodiscard]] bool done() const { return at_ == events_.size(); }

    [[nodiscard]] wire::event current() const { return events_[at_]; }

    void next(error_code& /*ec*/) { ++at_; }
};

wire::event begin(wire::event_kind kind, std::optional<std::uint64_t> n = {}) {
    wire::event e{};
    e.kind = kind;
    e.count = n;
    return e;
}

wire::event end(wire::event_kind kind) {
    wire::event e{};
    e.kind = kind;
    return e;
}

/** Events of the manifest {"files":[{"name":"demo","length":42}],"tags":{"k":"v"}}. */
std::vector<wire::event> manifest_events() {
    using enum wire::event_kind;
    return {
        begin(begin_map),
        wire::make_text("files"),
        begin(begin_array),
        begin(begin_map),
        wire::make_text("length"),
        wire::make_unsigned(42),
        wire::make_text("name"),
        wire::make_text("demo"),
        end(end_map),
        end(end_array),
        wire::make_text("tags"),
        begin(begin_map),
        wire::make_text("k"),
        wire::make_text("v"),
        end(end_map),
        end(end_map),
    };
}

/** Split every text event at byte k into two fragments. */
std::vector<wire::event> split_texts(std::vector<wire::event> const& in, std::size_t k) {
    std::vector<wire::event> out;
    for (auto const& e : in) {
        if (e.kind == wire::event_kind::text && k <= e.data.size()) {
            auto first = e;
            auto second = e;
            first.data = e.data.first(k);
            first.partial = true;
            second.data = e.data.subspan(k);
            out.push_back(first);
            out.push_back(second);
        } else {
            out.push_back(e);
        }
    }
    return out;
}

model::manifest expected_manifest() {
    return {.files = {{.name = "demo", .size = 42}}, .tags = {{"k", "v"}}};
}

void typed_input_at_every_split() {
    auto const expected = expected_manifest();
    for (std::size_t k = 0; k <= 6; ++k) {
        vector_cursor in(split_texts(manifest_events(), k));
        model::manifest out{};
        wire::typed_reader<model::manifest, toy_binding> reader(out);
        error_code ec;
        auto const status = wire::drive(in, reader, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(status == wire::drive_status::stopped);
        BOOST_TEST(reader.done());
        BOOST_TEST(out == expected);
    }
}

void record_key_storage() {
    // Only a fragmented key needs private storage between callbacks.
    using record = model::file_entry;
    wire::detail::input_state<toy_binding, record, true> input;
    record out;
    error_code ec;
    auto const pending = [&](wire::event const& e) {
        BOOST_TEST(input(out, e, ec, {}) == wire::accept::pending);
        BOOST_TEST(!ec);
    };
    pending({.kind = wire::event_kind::begin_map});
    auto const unused = input.record.key_bytes;
    std::string first = "name";
    pending(wire::make_text(first));
    BOOST_TEST(input.record.key_bytes == unused);
    first.assign(first.size(), 'x');
    pending(wire::make_text("value"));
    std::string prefix = "len";
    auto part = wire::make_text(prefix);
    part.partial = true;
    pending(part);
    prefix.assign(prefix.size(), 'x');
    pending(wire::make_text("gth"));
    pending(wire::make_integer(42));
    BOOST_TEST(input(out, {.kind = wire::event_kind::end_map}, ec, {}) == wire::accept::complete);
    BOOST_TEST(out.name == "value" && out.size == 42);
}

struct validating_binding : toy_binding {
    struct key_state {
        static bool feed(wire::byte_view name) {
            return name.empty() || name.front() != std::byte{0xff};
        }

        static bool finish() { return true; }
    };
};

void invalid_key_blocks_publication() {
    model::file_entry out{.name = "previous", .size = 99};
    wire::typed_reader<model::file_entry, validating_binding> reader(out);
    error_code ec;
    reader({.kind = wire::event_kind::begin_map}, ec);
    reader(wire::make_text("name"), ec);
    reader(wire::make_text("new"), ec);
    reader(wire::make_text("length"), ec);
    reader(wire::make_integer(42), ec);
    BOOST_TEST(!ec);
    reader(wire::make_text("\xff"), ec);
    BOOST_TEST(ec == wire::errc::invalid_text);
    ec.clear();
    // Skipping a rejected key must not publish the staged record.
    reader({.kind = wire::event_kind::end_map}, ec);
    BOOST_TEST(ec == wire::errc::type_mismatch);
    BOOST_TEST(!reader.done());
    BOOST_TEST(out.name == "previous" && out.size == 99);
}

struct allocator_probe {
    std::pmr::memory_resource* resource{};
    unsigned* constructed{};
};

struct leading_element {
    using allocator_type = allocator_probe;
    std::pmr::memory_resource* origin;

    leading_element(std::allocator_arg_t /*tag*/, allocator_type const& allocator)
        : origin(allocator.resource) {
        ++*allocator.constructed;
    }
};

struct leading_binding : toy_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, leading_element>;
};

struct leading_destination : std::vector<leading_element> {
    allocator_probe probe;

    [[nodiscard]] allocator_probe get_allocator() const noexcept { return probe; }
};

void allocator_first_construction() {
    std::pmr::monotonic_buffer_resource pool;
    unsigned constructed = 0;
    leading_destination out;
    out.probe = {.resource = &pool, .constructed = &constructed};
    std::optional<leading_element> pending;
    auto const& element = wire::stage_element(pending, out);
    BOOST_TEST(element.origin == &pool);
    BOOST_TEST_EQ(constructed, 1u);
    pending.reset();
    wire::sequence_input<leading_destination, leading_binding, false> sequence;
    sequence.begin(out);
    auto const* first = &sequence.current(out);
    BOOST_TEST(first->origin == &pool);
    BOOST_TEST(&sequence.current(out) == first);
    BOOST_TEST_EQ(constructed, 2u);
    sequence.begin(out);
    BOOST_TEST(!sequence.active());
    BOOST_TEST(sequence.current(out).origin == &pool);
    BOOST_TEST_EQ(constructed, 3u);
    error_code ec;
    BOOST_TEST(sequence.publish(out, ec));
    BOOST_TEST(!ec && out.size() == 1 && out.front().origin == &pool);
}

void stage_nested_vectors() {
    // An empty row must be constructible even when its cells need an argument.
    struct cell {
        explicit cell(int /*value*/) {}
    };

    static_assert(!std::default_initializable<cell>);
    auto const check = []<class Row, class Allocator>(std::vector<Row, Allocator> const& out) {
        std::optional<Row> pending;
        auto& row = wire::stage_element(pending, out);
        BOOST_TEST(pending && &row == &*pending);
        BOOST_TEST(row.empty());
        BOOST_TEST(row.get_allocator() == out.get_allocator());
        row.emplace_back(42);
        BOOST_TEST_EQ(row.size(), 1u);
        BOOST_TEST(out.empty());
    };
    std::pmr::monotonic_buffer_resource pool;
    check(std::pmr::vector<std::pmr::vector<int>>(&pool));
    check(std::pmr::vector<std::pmr::vector<cell>>(&pool));
    check(std::vector<std::vector<cell>>{});

    // The count overload would instantiate an unavailable allocator-only constructor.
    struct allocator_cell {
        using allocator_type = std::pmr::polymorphic_allocator<int>;
        allocator_cell() = default;

        allocator_cell(int /*value*/, allocator_type /*allocator*/) {}
    };

    using row_type = std::pmr::vector<allocator_cell>;
    static_assert(std::default_initializable<allocator_cell>);
    static_assert(std::uses_allocator_v<allocator_cell, row_type::allocator_type>);
    std::pmr::vector<row_type> const out(&pool);
    std::optional<row_type> pending;
    auto const& row = wire::stage_element(pending, out);
    BOOST_TEST(row.empty() && row.get_allocator().resource() == &pool);
}

template <bool Reuse>
void publish_requires_an_element() {
    std::vector<std::string> out{"previous", "stale"};
    wire::sequence_input<decltype(out), toy_binding, Reuse> input;
    input.begin(out);
    error_code ec;
    BOOST_TEST(!input.publish(out, ec));
    BOOST_TEST(ec == wire::errc::invalid_state);
    BOOST_TEST(!input.active());
    ec.clear();
    auto* const value = &input.current(out);
    *value = "committed";
    BOOST_TEST(&input.current(out) == value);
    BOOST_TEST(input.publish(out, ec));
    BOOST_TEST(!ec);
    BOOST_TEST(!input.publish(out, ec));
    BOOST_TEST(ec == wire::errc::invalid_state);
    input.finish(out);
    BOOST_TEST(out == (std::vector<std::string>{"committed"}));
    input.begin(out);
    input.current(out) = "discarded";
    input.begin(out);
    BOOST_TEST(!input.publish(out, ec));
    input.finish(out);
    BOOST_TEST(out.empty());
}

void interrupted_sequence() {
    std::vector<std::string> out{"previous"};
    wire::sequence_input<decltype(out), toy_binding, false> input;
    input.begin(out);
    input.current(out).append("partial");
    BOOST_TEST(input.active());
    input.begin(out);
    BOOST_TEST(!input.active());
    input.current(out).append("complete");
    error_code ec;
    BOOST_TEST(input.publish(out, ec));
    decltype(input)::finish(out);
    BOOST_TEST(!ec && out == (std::vector<std::string>{"complete"}));
}

void insertion_only_elements() {
    // A checked sequence can append an element without assigning it.
    struct values : std::vector<std::uint64_t> {
        values() = default;
        values(values&&) = default;
        values& operator=(values&&) = delete;
    };
    using enum wire::event_kind;
    vector_cursor in({
        begin(begin_map),
        wire::make_text("items"),
        begin(begin_array),
        begin(begin_array),
        begin(begin_array),
        wire::make_unsigned(7),
        end(end_array),
        end(end_array),
        end(end_array),
        end(end_map),
    });
    std::map<std::string, std::vector<std::vector<values>>> out;
    wire::typed_reader<decltype(out), toy_binding, true> reader(out);
    error_code ec;
    wire::drive(in, reader, ec);
    BOOST_TEST(!ec && reader.done());
    BOOST_TEST(out.size() == 1 && out.begin()->second.size() == 1 &&
               out.begin()->second.front().size() == 1 &&
               out.begin()->second.front().front() == std::vector<std::uint64_t>{7});
}

void per_value_state() {
    vector_cursor in(split_texts(manifest_events(), 1));
    model::manifest out;
    wire::typed_reader<model::manifest, counting_binding> reader(out);
    error_code ec;
    wire::drive(in, reader, ec);
    BOOST_TEST(!ec && reader.done());
    BOOST_TEST(out ==
               (model::manifest{.files = {{.name = "demo2", .size = 42}}, .tags = {{"k2", "v2"}}}));
}

void closed_records() {
    using enum wire::event_kind;
    auto const run = [](std::vector<wire::event> events, wire::project_options opt = {}) {
        vector_cursor in(std::move(events));
        model::file_entry out{.name = "keep", .size = 7};
        wire::typed_reader<model::file_entry, toy_binding> reader(out, opt);
        error_code ec;
        wire::drive(in, reader, ec);
        return std::pair{ec, out};
    };
    auto [missing, untouched] =
        run({begin(begin_map), wire::make_text("name"), wire::make_text("x"), end(end_map)});
    BOOST_TEST(missing == wire::errc::missing_field);
    // A record root is staged: the destination is unchanged after a failure.
    BOOST_TEST(untouched == (model::file_entry{"keep", 7}));
    auto const unknown =
        run({begin(begin_map), wire::make_text("other"), wire::make_unsigned(1), end(end_map)});
    BOOST_TEST(unknown.first == wire::errc::unknown_field);
    auto const dup = run({
        begin(begin_map),
        wire::make_text("name"),
        wire::make_text("a"),
        wire::make_text("name"),
        wire::make_text("b"),
        end(end_map),
    });
    BOOST_TEST(dup.first == wire::errc::duplicate_key);
    std::vector<wire::event> const extra{
        begin(begin_map),       wire::make_text("extra"),
        begin(begin_array),     wire::make_unsigned(1),
        end(end_array),         wire::make_text("name"),
        wire::make_text("a"),   wire::make_text("length"),
        wire::make_unsigned(3), end(end_map),
    };
    auto [ignored, value] = run(extra, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(!ignored);
    BOOST_TEST(value == (model::file_entry{"a", 3}));
    wire::event big{};
    big.kind = wire::event_kind::integer;
    big.negative = true;
    big.argument = 0;
    auto const negative = run({
        begin(begin_map),
        wire::make_text("name"),
        wire::make_text("a"),
        wire::make_text("length"),
        big,
        end(end_map),
    });
    BOOST_TEST(negative.first == wire::errc::integer_overflow);
    wire::event dec{};
    dec.kind = wire::event_kind::decimal;
    dec.data = wire::as_bytes("18446744073709551616");
    auto const overflow = run({
        begin(begin_map),
        wire::make_text("name"),
        wire::make_text("a"),
        wire::make_text("length"),
        dec,
        end(end_map),
    });
    BOOST_TEST(overflow.first == wire::errc::integer_overflow);
}

void pump_stop_and_resume() {
    auto events = manifest_events();
    vector_cursor in(events);
    std::vector<wire::event_kind> seen;
    std::size_t stops = 0;
    auto visitor = [&](wire::event const& e, error_code&) {
        seen.push_back(e.kind);
        return seen.size() % 3 == 0 ? wire::flow::stop : wire::flow::next;
    };
    error_code ec;
    wire::drive_status status{};
    while ((status = wire::drive(in, visitor, ec)) == wire::drive_status::stopped) {
        ++stops;
    }
    BOOST_TEST(status == wire::drive_status::completed);
    BOOST_TEST_EQ(stops, events.size() / 3);
    BOOST_TEST_EQ(seen.size(), events.size());
    for (std::size_t i = 0; i < events.size(); ++i) {
        BOOST_TEST(seen[i] == events[i].kind);
    }
}

void pump_skip_and_failure() {
    vector_cursor in(manifest_events());
    std::size_t delivered = 0;
    auto skipper = [&](wire::event const& e, error_code&) {
        ++delivered;
        return e.kind == wire::event_kind::begin_array ? wire::flow::skip : wire::flow::next;
    };
    error_code ec;
    BOOST_TEST(wire::drive(in, skipper, ec) == wire::drive_status::completed);
    // The array and its six inner events are consumed without delivery.
    BOOST_TEST_EQ(delivered, manifest_events().size() - 7);
    vector_cursor again(manifest_events());
    auto failing = [](wire::event const& e, error_code& ec) {
        if (e.kind == wire::event_kind::integer) {
            ec = wire::errc::stopped;
        }
        return wire::flow::next;
    };
    BOOST_TEST(wire::drive(again, failing, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == wire::errc::stopped);
    BOOST_TEST(again.current().kind == wire::event_kind::integer);
}

void positions() {
    wire::position_tracker track;
    std::vector<wire::position> where;
    for (auto e : manifest_events()) {
        track.annotate(e);
        where.push_back(e.where);
    }
    using enum wire::position;
    std::vector<wire::position> const want{
        root,    key,   value, element, key, value, key,   value,
        element, value, key,   value,   key, value, value, root,
    };
    BOOST_TEST(where == want);
}

/** A toy encoder without separators: [ ] arrays, { } maps, "s" strings, #n numbers. */
struct toy_encoder {
    wire::packet_sink sink;
    std::size_t open{};
    bool started{};

    [[nodiscard]] bool done() const { return started && open == 0; }

    [[nodiscard]] bool put(std::string_view s) const {
        error_code ec;
        sink.write(wire::as_bytes(s), ec);
        return !ec;
    }

    [[nodiscard]] bool borrow(std::string_view s) const {
        error_code ec;
        sink.write_borrowed(wire::as_bytes(s), ec);
        return !ec;
    }
};

struct toy_writer {
    toy_encoder& e;

    bool begin(char c) {
        e.started = true;
        ++e.open;
        return e.put(std::string_view(&c, 1));
    }

    bool end(char c) {
        --e.open;
        return e.put(std::string_view(&c, 1));
    }

    bool begin_record(std::size_t /*count*/) { return begin('{'); }

    [[nodiscard]] bool field(std::string_view k) const {
        return e.put("\"") && e.borrow(k) && e.put("\":");
    }

    bool end_record() { return end('}'); }

    bool begin_sequence(std::optional<std::size_t> /*size*/) { return begin('['); }

    bool end_sequence() { return end(']'); }

    bool begin_map(std::optional<std::size_t> /*size*/) { return begin('{'); }

    bool end_map() { return end('}'); }

    [[nodiscard]] bool map_key(std::string const& k) const { return field(k); }

    template <class T>
    bool leaf(T const& v) {
        e.started = true;
        if constexpr (std::same_as<T, std::string>) {
            return e.put("\"") && e.borrow(v) && e.put("\"");
        } else {
            return e.put("#" + std::to_string(v));
        }
    }
};

struct toy_format {
    using binding = toy_binding;

    struct options_type {};

    using pull_encoder = toy_encoder;

    static toy_encoder make_encoder(wire::packet& p, options_type /*options*/) {
        return {.sink = {&p}};
    }

    template <class E>
    using writer = toy_writer;

    static error_code error_of(bool /*result*/) { return wire::errc::invalid_state; }
};

std::string drain(wire::basic_serializer<toy_format>& sr, std::size_t chunk) {
    std::string out;
    std::vector<char> buffer(chunk);
    error_code ec;
    while (!sr.done()) {
        auto const part = sr.read(buffer.data(), buffer.size(), ec);
        BOOST_TEST(!ec);
        if (ec) {
            break;
        }
        out.append(part);
    }
    return out;
}

void serializer_engine() {
    wire::basic_serializer<toy_format> sr;
    error_code ec;
    std::array<char, 1> none{};
    BOOST_TEST(sr.read(none.data(), 1, ec).empty());
    BOOST_TEST(ec == wire::errc::invalid_state);
    auto const expected = expected_manifest();
    sr.reset(&expected);
    BOOST_TEST(sr.read(none.data(), 0, ec).empty());
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    auto const whole = drain(sr, 4096);
    BOOST_TEST_EQ(whole, R"({"files":[{"name":"demo""length":#42}]"tags":{"k":"v"}})");
    for (std::size_t const chunk : {1u, 2u, 3u, 7u}) {
        sr.reset(&expected);
        BOOST_TEST_EQ(drain(sr, chunk), whole);
    }
    // Reuse for a different object; reads after completion return nothing.
    model::file_entry const other{.name = "x", .size = 1};
    wire::basic_serializer<toy_format> sr2;
    sr2.reset(&other);
    BOOST_TEST_EQ(drain(sr2, 1), R"({"name":"x""length":#1})");
    BOOST_TEST(sr2.read(none.data(), 1, ec).empty());
    BOOST_TEST(!ec);
}

struct strict_writer {
    std::vector<std::string> log;

    bool begin_array(std::optional<std::uint64_t> n) {
        if (!n) {
            return false;
        }
        log.push_back("[" + std::to_string(*n));
        return true;
    }

    bool end_array() {
        log.emplace_back("]");
        return true;
    }

    bool integer(bool negative, std::uint64_t a) {
        log.push_back(negative ? "-" + std::to_string(a) : std::to_string(a));
        return true;
    }

    [[nodiscard]] static error_code error_of(bool /*result*/) {
        return wire::errc::unsupported_shape;
    }
};

void bridge() {
    strict_writer w;
    error_code ec;
    wire::encoder_visitor<strict_writer> v{w};
    v(begin(wire::event_kind::begin_array, 1), ec);
    v(wire::make_integer(-5), ec);
    v(end(wire::event_kind::end_array), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(w.log == (std::vector<std::string>{"[1", "-4", "]"}));
    v(wire::make_text("lossy"), ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    ec.clear();
    v(begin(wire::event_kind::begin_array), ec);
    BOOST_TEST(ec == wire::errc::unsupported_shape);
}

}  // namespace

int main() {
    typed_input_at_every_split();
    record_key_storage();
    invalid_key_blocks_publication();
    allocator_first_construction();
    stage_nested_vectors();
    publish_requires_an_element<false>();
    publish_requires_an_element<true>();
    interrupted_sequence();
    insertion_only_elements();
    per_value_state();
    closed_records();
    pump_stop_and_resume();
    pump_skip_and_failure();
    positions();
    serializer_engine();
    bridge();
    return boost::report_errors();
}
