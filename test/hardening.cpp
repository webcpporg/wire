// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Eligibility rules kept from the Bencode reference, empty records, unknown
// keys on canonical views, hostile size hints and throwing serializer steps.

#include <webcpp/wire.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {
namespace model {
struct no_default {
    explicit no_default(int v) : value(v) {}

    int value;
};
BOOST_DESCRIBE_STRUCT(no_default, (), (value))

struct with_volatile {
    volatile int value{};
};
BOOST_DESCRIBE_STRUCT(with_volatile, (), (value))

struct with_const {
    int const value{};
};
BOOST_DESCRIBE_STRUCT(with_const, (), (value))

struct empty {
    bool operator==(empty const&) const = default;
};
BOOST_DESCRIBE_STRUCT(empty, (), ())

struct pair {
    int a{};
    int b{};
    bool operator==(pair const&) const = default;
};
BOOST_DESCRIBE_STRUCT(pair, (), (a, b))
}  // namespace model

/** A map that cannot be cleared. */
struct frozen_map : std::map<std::string, int> {
    void clear() = delete;
};

/** A sequence whose push_back reports success through an int, not a bool. */
struct proxy_sequence : std::vector<int> {
    struct response {
        int second;
    };

    response push_back(int v) {
        std::vector<int>::push_back(v);
        return {1};
    }
};

struct binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, int> || std::same_as<T, std::string>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
};

// Eligibility is the same for output and input, as in the Bencode reference.
static_assert(!wire::source_for<model::no_default, binding>);
static_assert(!wire::source_for<model::with_volatile, binding>);
static_assert(!wire::source_for<model::with_const, binding>);
static_assert(!wire::source_for<frozen_map, binding>);
static_assert(wire::source_for<proxy_sequence, binding>);
static_assert(!wire::destination_for<proxy_sequence, binding>);
static_assert(wire::source_for<model::empty, binding>);
static_assert(wire::destination_for<model::empty, binding>);

struct unrestricted_format {
    using binding = ::binding;

    struct options_type {};

    struct pull_encoder {};
};

struct restricted_format : unrestricted_format {
    template <class T>
    static constexpr bool source = !std::same_as<T, int>;
};

template <class F, class T>
concept resettable =
    requires(wire::basic_serializer<F>& writer, T const* value) { writer.reset(value); };

static_assert(resettable<unrestricted_format, int>);
static_assert(!resettable<restricted_format, int>);
static_assert(resettable<restricted_format, model::pair>);
// A format can narrow the binding's choices but cannot admit an unsupported leaf.
static_assert(!resettable<restricted_format, double>);

/** A view node over a recorded tree, with a configurable declared size. */
struct node {
    enum class kind { integer, map, array } type{};
    int value{};
    std::vector<std::string> keys;
    std::vector<node> values;
    std::vector<node> elements;
    std::optional<std::size_t> declared;
};

/** A binding over recorded nodes whose maps are strictly sorted (like Bencode). */
template <bool Canonical>
struct view_binding : binding {
    static constexpr std::optional<wire::key_order> canonical_record_order =
        Canonical ? std::optional<wire::key_order>(wire::key_order::bytewise) : std::nullopt;

    static std::optional<std::size_t> entry_count(node const& v) {
        return v.type == node::kind::map ? std::optional<std::size_t>(v.keys.size()) : std::nullopt;
    }

    static std::optional<std::size_t> element_count(node const& v) { return v.declared; }

    template <class F>
    static void each_entry(node const& v, F&& f, error_code& ec) {
        if (v.type != node::kind::map) {
            ec = wire::errc::type_mismatch;
            return;
        }
        for (std::size_t i = 0; i < v.keys.size(); ++i) {
            if (!f(v.keys[i], v.values[i])) {
                return;
            }
        }
    }

    template <class F>
    static void each_element(node const& v, F&& f, error_code& ec) {
        if (v.type != node::kind::array) {
            ec = wire::errc::type_mismatch;
            return;
        }
        for (auto const& x : v.elements) {
            if (!f(x)) {
                return;
            }
        }
    }

    static std::optional<std::string_view> record_key(std::string const& k) { return k; }

    static void read_key(std::string const& k, std::string& out, error_code& /*ec*/) { out = k; }

    template <class T>
    static void read_leaf(node const& v, T& out, error_code& ec) {
        if constexpr (std::same_as<T, int>) {
            if (v.type != node::kind::integer) {
                ec = wire::errc::type_mismatch;
            } else {
                out = v.value;
            }
        } else {
            ec = wire::errc::type_mismatch;
        }
    }
};

node integer(int v) {
    node n{};
    n.type = node::kind::integer;
    n.value = v;
    return n;
}

node map_of(std::initializer_list<std::pair<char const*, int>> items) {
    node n{};
    n.type = node::kind::map;
    for (auto const& [key, value] : items) {
        n.keys.emplace_back(key);
        n.values.push_back(integer(value));
    }
    return n;
}

void unknown_keys_on_canonical_views() {
    node const map = map_of({{"a", 1}, {"b", 2}, {"c", 3}});
    model::pair out{};
    error_code ec;
    wire::project<view_binding<true>>(map, out, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
    wire::project<view_binding<true>>(map, out, ec, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(!ec);
    BOOST_TEST(out == (model::pair{1, 2}));
    node const exact = map_of({{"a", 4}, {"b", 5}});
    wire::project<view_binding<true>>(exact, out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == (model::pair{4, 5}));
}

void empty_records() {
    node const none = map_of({});
    node const one = map_of({{"x", 1}});
    model::empty out{};
    error_code ec;
    wire::project<view_binding<false>>(none, out, ec);
    BOOST_TEST(!ec);
    wire::project<view_binding<false>>(one, out, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
    wire::project<view_binding<false>>(one, out, ec, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(!ec);
    // Typed input and output of an empty record.
    wire::event open{};
    wire::event close{};
    open.kind = wire::event_kind::begin_map;
    close.kind = wire::event_kind::end_map;
    wire::typed_reader<model::empty, binding> reader(out);
    reader(open, ec);
    reader(close, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(reader.done());
}

void hostile_size_hint() {
    // A declared count of 2^40 elements, 2^30 where std::size_t has 32 bits, must not be
    // reserved before the elements exist.
    node array{};
    array.type = node::kind::array;
    array.elements.push_back(integer(1));
    array.elements.push_back(integer(2));
    array.declared = std::size_t{1} << (sizeof(std::size_t) == 4 ? 30U : 40U);
    std::vector<int> out;
    error_code ec;
    wire::project<view_binding<false>>(array, out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == (std::vector<int>{1, 2}));
    BOOST_TEST_LE(out.capacity(), (std::size_t{1} << 20U) / sizeof(int));
}

#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
struct throwing_encoder {
    [[nodiscard]] static bool done() { return false; }
};

struct throwing_writer {
    throwing_encoder& e;

    template <class... A>
    bool begin_record(A&&... /*count*/) {
        throw std::runtime_error("application failure");
    }

    static bool field(std::string_view /*key*/) { return true; }

    static bool end_record() { return true; }

    static bool begin_sequence(std::optional<std::size_t> /*size*/) { return true; }

    static bool end_sequence() { return true; }

    static bool begin_map(std::optional<std::size_t> /*size*/) { return true; }

    static bool end_map() { return true; }

    static bool map_key(std::string const& /*key*/) { return true; }

    template <class T>
    bool leaf(T const& /*value*/) {
        return true;
    }
};

struct throwing_format {
    using binding = ::binding;

    struct options_type {};

    using pull_encoder = throwing_encoder;

    static throwing_encoder make_encoder(wire::packet& /*packet*/, options_type /*options*/) {
        return {};
    }

    template <class E>
    using writer = throwing_writer;

    static error_code error_of(bool /*result*/) { return wire::errc::invalid_state; }
};

void throwing_step_unbinds() {
    model::pair const value{.a = 1, .b = 2};
    wire::basic_serializer<throwing_format> sr;
    sr.reset(&value);
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload under test takes a caller's array
    char buffer[8];
    error_code ec;
    BOOST_TEST_THROWS(sr.read(buffer, ec), std::runtime_error);
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == wire::errc::invalid_state);
}
#endif

}  // namespace

int main() {
    unknown_keys_on_canonical_views();
    empty_records();
    hostile_size_hint();
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
    throwing_step_unbinds();
#endif
    return boost::report_errors();
}
