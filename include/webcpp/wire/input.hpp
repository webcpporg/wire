// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_INPUT_HPP
#define WEBCPP_WIRE_INPUT_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/destination.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/project.hpp>
#include <webcpp/wire/schema.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/charconv/from_chars.hpp>
#include <boost/config.hpp>
#include <boost/mp11.hpp>
#include <boost/system/error_code.hpp>
#include <boost/variant2/variant.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::wire {

/** The result of offering one event to a value under construction. */
enum class accept : std::uint8_t {
    /** The value needs more events. */
    pending,
    /** The value is complete. */
    complete,
    /** The error code is set. */
    failed,
    /** The value is incomplete and accepts a byte span in place of individual octets. */
    pending_bytes,
};

namespace detail {

/** Whether a binding reads bytes events into std::string, false by default. */
template <class B>
consteval bool strings_accept_bytes() {
    if constexpr (requires { B::strings_accept_bytes; }) {
        return B::strings_accept_bytes;
    } else {
        return false;
    }
}

/** Whether a binding reads text events into std::string, true by default. */
template <class B>
consteval bool strings_accept_text() {
    if constexpr (requires { B::strings_accept_text; }) {
        return B::strings_accept_text;
    } else {
        return true;
    }
}

/** The event kind of record keys in a binding's events, text by default. */
template <class B>
consteval event_kind record_key_kind() {
    if constexpr (requires { B::record_key_kind; }) {
        return B::record_key_kind;
    } else {
        return event_kind::text;
    }
}

/** Bounded storage for a decimal spelling of an integer. */
struct decimal_buffer {
    /** The characters received so far. */
    std::array<char, 48> digits{};
    /** The number of characters held in digits. */
    std::size_t size{};
    /** Whether the spelling did not fit in digits. */
    bool overflow{};

    /** Forget the spelling. */
    void clear() noexcept {
        size = 0;
        overflow = false;
    }

    /** Append one fragment, or record an overflow when it does not fit. */
    void append(byte_view part) noexcept {
        if (part.size() > digits.size() - size) {
            overflow = true;
            return;
        }
        std::memcpy(digits.data() + size, part.data(), part.size());
        size += part.size();
    }
};

/** Convert a complete leaf. A binding may replace the generic conversion. */
template <class B, class T, bool Reuse = false>
struct input_state {
    // No [[no_unique_address]]: Clang 18.1 on arm64 crashes in GlobalISel at -O0 with it.
    /** The decimal spelling of an integral leaf; nothing for another type. */
    std::conditional_t<std::integral<T>, decimal_buffer, std::monostate> decimal{};
    /** Whether a fragmented value is being assembled. */
    bool started{};

    /** Offer one event to the leaf, through the binding's accept_leaf when it has one. */
    accept operator()(T& out, event const& e, boost::system::error_code& ec,
                      project_options const& /*opt*/) {
        if constexpr (requires { B::accept_leaf(out, e, ec); }) {
            return B::accept_leaf(out, e, ec);
        } else if constexpr (std::same_as<T, bool>) {
            return read_boolean(out, e, ec);
        } else if constexpr (std::integral<T>) {
            return read_integer(out, e, ec);
        } else if constexpr (std::floating_point<T>) {
            return read_floating(out, e, ec);
        } else if constexpr (std::same_as<T, std::string>) {
            return read_string(out, e, ec);
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            return read_octets(out, e, ec);
        } else {
            static_assert(sizeof(T) == 0, "the binding admits a leaf it cannot read from events");
        }
    }

    /** Set the binding's code for a condition and report the failure. */
    static accept fail(boost::system::error_code& ec, errc why) {
        ec = failure<B>(why);
        return accept::failed;
    }

private:
    static accept read_boolean(T& out, event const& e, boost::system::error_code& ec) {
        if (e.kind != event_kind::boolean) {
            return fail(ec, errc::type_mismatch);
        }
        out = e.argument != 0;
        return accept::complete;
    }

    accept read_integer(T& out, event const& e, boost::system::error_code& ec) {
        if (e.kind == event_kind::integer) {
            auto value = to_integer<T>(e);
            if (!value) {
                return fail(ec, value.error() == errc::integer_overflow ? errc::integer_overflow
                                                                        : errc::type_mismatch);
            }
            out = *value;
            return accept::complete;
        }
        if (e.kind == event_kind::decimal) {
            return read_decimal(out, e, ec);
        }
        return fail(ec, errc::type_mismatch);
    }

    accept read_decimal(T& out, event const& e, boost::system::error_code& ec) {
        if (!started) {
            decimal.clear();
            started = true;
        }
        decimal.append(e.data);
        if (e.partial) {
            return accept::pending;
        }
        started = false;
        // A syntactically valid decimal that does not fit the target is
        // an overflow, never a type mismatch.
        if (decimal.overflow) {
            return fail(ec, errc::integer_overflow);
        }
        T value{};
        auto const* first = decimal.digits.data();
        auto const* last = first + decimal.size;
        if constexpr (std::is_unsigned_v<T>) {
            // A minus sign is an overflow unless every digit is zero ("-0" is zero).
            if (first != last && *first == '-') {
                bool const zero = std::all_of(first + 1, last, [](char c) { return c == '0'; });
                if (!zero || first + 1 == last) {
                    return fail(ec, errc::integer_overflow);
                }
                out = 0;
                return accept::complete;
            }
        }
        auto const r = boost::charconv::from_chars(first, last, value, 10);
        if (r.ec == std::errc::result_out_of_range) {
            return fail(ec, errc::integer_overflow);
        }
        if (r.ec != std::errc{} || r.ptr != last) {
            return fail(ec, errc::type_mismatch);
        }
        out = value;
        return accept::complete;
    }

    static accept read_floating(T& out, event const& e, boost::system::error_code& ec) {
        if (e.kind != event_kind::floating) {
            return fail(ec, errc::type_mismatch);
        }
        if constexpr (std::same_as<T, float>) {
            auto const f = static_cast<float>(e.number);
            // A NaN keeps its meaning in a float; any other value must convert exactly.
            bool const both_nan = std::isnan(f) && std::isnan(e.number);
            if (static_cast<double>(f) != e.number && !both_nan) {
                return fail(ec, errc::unsupported_value);
            }
            out = f;
        } else {
            out = static_cast<T>(e.number);
        }
        return accept::complete;
    }

    accept read_string(T& out, event const& e, boost::system::error_code& ec) {
        bool const ok = (e.kind == event_kind::text && strings_accept_text<B>()) ||
                        (e.kind == event_kind::bytes && strings_accept_bytes<B>());
        if (!ok) {
            return fail(ec, errc::type_mismatch);
        }
        if (!started) {
            out.clear();
            started = true;
        }
        out.append(as_text(e.data));
        if (e.partial) {
            return accept::pending;
        }
        started = false;
        return accept::complete;
    }

    accept read_octets(T& out, event const& e, boost::system::error_code& ec) {
        if (e.kind != event_kind::bytes) {
            return fail(ec, errc::type_mismatch);
        }
        if (!started) {
            out.clear();
            started = true;
        }
        out.insert(out.end(), e.data.begin(), e.data.end());
        if (e.partial) {
            return accept::pending;
        }
        started = false;
        return accept::complete;
    }
};

/** A binding can read a leaf or a compact sequence with its own state per value. */
template <class B, class T>
concept stateful_leaf = requires(B::template leaf_state<T>& state, T& out, event const& e,
                                 boost::system::error_code& ec) {
    { B::accept_leaf(state, out, e, ec) } -> std::same_as<accept>;
};

/** Hold a conversion across fragments until the enclosing value advances. */
template <class B, class T, bool Reuse>
    requires(leaf_for<T, B> || sequence_for<T, B>) && stateful_leaf<B, T>
struct input_state<B, T, Reuse> {
    /** State for this value only, including any fragments already received. */
    B::template leaf_state<T> state{};

    /** Convert the next event with the binding's state. */
    accept operator()(T& out, event const& e, boost::system::error_code& ec,
                      project_options const& /*opt*/) {
        return B::accept_leaf(state, out, e, ec);
    }
};

/** Set the binding's code for a condition and report the failure. */
template <class B>
accept fail_input(boost::system::error_code& ec, errc why) {
    ec = failure<B>(why);
    return accept::failed;
}

/** Fill a sequence one element at a time. */
template <class B, class T, bool Reuse>
    requires sequence_for<T, B> && (!stateful_leaf<B, T>)
struct input_state<B, T, Reuse> {
    /** The element type. */
    using value_type = std::ranges::range_value_t<T const>;
    /** Whether the begin event was seen. */
    bool open{};
    /** Checked insertion or direct use of the next vector element. */
    sequence_input<T, B, Reuse> element;
    /** The input state of the element under construction. */
    std::optional<input_state<B, value_type, Reuse>> child;

    /** Offer one event to the sequence. */
    accept operator()(T& out, event const& e, boost::system::error_code& ec,
                      project_options const& opt) {
        if (!open) {
            // Staged collections replace any default contents on the first event.
            // Direct input waits for the right opener before changing the destination.
            bool const array = e.kind == event_kind::begin_array;
            if (array || !Reuse) {
                element.begin(out);
            }
            if (!array) {
                return fail_input<B>(ec, errc::type_mismatch);
            }
            open = true;
            return accept::pending;
        }
        if (!child && e.kind == event_kind::end_array) {
            element.finish(out);
            open = false;
            return accept::complete;
        }
        auto& current = child ? *child : child.emplace();
        auto const r = current(element.current(out), e, ec, opt);
        if (r == accept::complete) {
            child.reset();
            if (!element.publish(out, ec)) {
                return accept::failed;
            }
            return accept::pending;
        }
        return r;
    }
};

/** Fill a dynamic map one complete entry at a time. */
template <class B, class T, bool Reuse>
    requires map_for<T, B>
struct input_state<B, T, Reuse> {
    /** The key type of the map. */
    using key_type = T::key_type;
    /** The mapped type of the map. */
    using mapped_type = T::mapped_type;
    /** Whether the begin event was seen. */
    bool open{};
    /** The key of the current entry, staged until the entry is complete. */
    std::optional<key_type> key;
    /** The value of the current entry, staged until it is complete. */
    std::optional<mapped_type> value;
    /** The input state of the key under construction. */
    input_state<B, key_type, Reuse> key_state{};
    /** The input state of the value under construction. */
    std::optional<input_state<B, mapped_type, Reuse>> value_state;

    /** Offer one event to the map. */
    accept operator()(T& out, event const& e, boost::system::error_code& ec,
                      project_options const& opt) {
        if (!open) {
            bool const map = e.kind == event_kind::begin_map;
            if (map || !Reuse) {
                wire::start<B>(out);
            }
            if (!map) {
                return fail_input<B>(ec, errc::type_mismatch);
            }
            open = true;
            return accept::pending;
        }
        if (!value_state) {
            if (!key && e.kind == event_kind::end_map) {
                open = false;
                return accept::complete;
            }
            auto& current = key ? *key : wire::stage_element(key, out);
            auto const r = key_state(current, e, ec, opt);
            if (r == accept::complete) {
                key_state = {};
                value_state.emplace();
                wire::stage_element(value, out);
                return accept::pending;
            }
            return r;
        }
        // Both are engaged here, unless constructing the value threw: that state is refused.
        if (!key || !value) {
            return fail_input<B>(ec, errc::invalid_state);
        }
        auto const r = (*value_state)(*value, e, ec, opt);
        if (r != accept::complete) {
            return r;
        }
        value_state.reset();
        bool const stored = wire::insert_entry<B>(out, std::move(*key), std::move(*value), ec);
        key.reset();
        value.reset();
        return stored ? accept::pending : accept::failed;
    }
};

/** Hold the input state of the active member of a record only. */
template <class B, class T, bool Reuse>
class input_members {
    template <class D>
    using state =
        input_state<B, std::remove_cvref_t<decltype(std::declval<T&>().*D::pointer)>, Reuse>;
    using types = boost::mp11::mp_unique<boost::mp11::mp_transform<state, public_members<T>>>;
    boost::mp11::mp_rename<boost::mp11::mp_push_front<types, boost::variant2::monostate>,
                           boost::variant2::variant>
        active_;

public:
    /** The state of a member of type M, replacing the state of another member. */
    template <class M>
    input_state<B, M, Reuse>& get() {
        if (auto* current = boost::variant2::get_if<input_state<B, M, Reuse>>(&active_)) {
            return *current;
        }
        return active_.template emplace<input_state<B, M, Reuse>>();
    }

    /** Drop the state of the member that completed. */
    void finish() { active_.template emplace<0>(); }
};

/** Storage for a binding that validates field names across fragments. */
template <class B>
struct key_validation {};

/** A validator lives for one name, including a discarded suffix. */
template <class B>
    requires requires { typename B::key_state; } && (!std::is_void_v<typename B::key_state>)
struct key_validation<B> {
    /** The binding's incremental field name validator. */
    B::key_state validator{};
};

/** Match record keys and skip unknown subtrees for both input strategies. */
template <class B, class T>
struct record_input : key_validation<B> {
    /** The record's schema under the binding. */
    using schema = record_schema<T, B>;
    /** The length of the longest described key, the size of the key storage. */
    static constexpr std::size_t longest = [] {
        std::size_t n = 0;
        for (auto const name : schema::declared) {
            n = (std::max)(n, name.size());
        }
        return n;
    }();

    /** What the reader expects next. */
    enum class phase : std::uint8_t {
        /** The begin event of the record. */
        open,
        /** A key, or the end of the record. */
        key,
        /** The value of the matched member. */
        value,
        /** The value of an ignored key, skipped whole. */
        skip,
    };
    /** The current phase. */
    phase state{};
    /** Prefix of a fragmented key, truncated after longest + 1 bytes. */
    std::array<char, longest + 1> key_bytes{};
    /** Length of the stored prefix, saturated one byte beyond the longest name. */
    std::size_t key_size{};
    /** Whether a fragmented key is being assembled. */
    bool key_started{};
    /** The declaration index of the matched member. */
    std::size_t member{};
    /** The depth of the ignored value being skipped. */
    std::size_t skip_depth{};
    /** The members already seen, to report repeated and missing keys. */
    std::bitset<schema::count == 0 ? 1 : schema::count> seen;

    /** Match one key fragment or finish the record. */
    BOOST_FORCEINLINE accept key(event const& e, boost::system::error_code& ec,
                                 project_options const& opt) {
        if (!key_started && e.kind == event_kind::end_map) {
            state = phase::open;
            if (seen.count() != schema::count) {
                return fail_input<B>(ec, errc::missing_field);
            }
            return accept::complete;
        }
        if (e.kind != record_key_kind<B>()) {
            return fail_input<B>(ec, errc::type_mismatch);
        }
        bool const fragmented = key_started || e.partial;
        if (!key_started) {
            // A rejected key must still prevent a premature end of the record.
            key_size = 0;
            key_started = true;
        }
        if constexpr (requires { this->validator; }) {
            if (!this->validator.feed(e.data) || (!e.partial && !this->validator.finish())) {
                return fail_input<B>(ec, errc::invalid_text);
            }
            if (!e.partial) {
                this->validator = {};
            }
        }
        // Borrow complete keys for the lookup. Buffer a split key across events.
        auto name = as_text(e.data);
        if (fragmented) {
            auto const n = (std::min)(key_bytes.size() - key_size, name.size());
            if (n) {
                std::memcpy(key_bytes.data() + key_size, e.data.data(), n);
            }
            key_size += n;
            if (e.partial) {
                return accept::pending;
            }
            name = {key_bytes.data(), key_size};
        }
        key_started = false;
        member = name.size() <= longest ? schema::find(name) : schema::npos;
        if (member == schema::npos) {
            if (opt.unknown == unknown_keys::reject) {
                return fail_input<B>(ec, errc::unknown_field);
            }
            state = phase::skip;
            skip_depth = 0;
            return accept::pending;
        }
        if (seen.test(member)) {
            return fail_input<B>(ec, errc::duplicate_key);
        }
        seen.set(member);
        state = phase::value;
        return accept::pending;
    }

    /** Consume one event of an ignored subtree. */
    accept skipping(event const& e) {
        if (e.kind == event_kind::begin_array || e.kind == event_kind::begin_map) {
            ++skip_depth;
            return accept::pending;
        }
        if (e.kind == event_kind::end_array || e.kind == event_kind::end_map) {
            --skip_depth;
        } else if (e.partial || e.kind == event_kind::tag) {
            return accept::pending;
        }
        if (skip_depth == 0) {
            state = phase::key;
        }
        return accept::pending;
    }
};

/** A resumable reader retains the active member between callbacks. */
template <class B, class T, bool Reuse>
    requires record_for<T, B>
struct input_state<B, T, Reuse> {
    /** Progress through the record. */
    record_input<B, T> record;
    /** The input state of the active member. */
    input_members<B, T, Reuse> child;

    /** Offer one event to the record. */
    accept operator()(T& out, event const& e, boost::system::error_code& ec,
                      project_options const& opt) {
        using fields = record_input<B, T>;
        using schema = fields::schema;
        using phase = fields::phase;
        switch (record.state) {
            case phase::open:
                if (e.kind != event_kind::begin_map) {
                    return fail_input<B>(ec, errc::type_mismatch);
                }
                record.state = phase::key;
                record.seen.reset();
                return accept::pending;
            case phase::key: return record.key(e, ec, opt);
            case phase::skip: return record.skipping(e);
            case phase::value:
                if constexpr (schema::count != 0) {
                    auto const result = schema::visit(out, record.member, [&](auto& field) {
                        using field_type = std::remove_cvref_t<decltype(field)>;
                        auto& current = child.template get<field_type>();
                        return current(field, e, ec, opt);
                    });
                    if (result == accept::complete) {
                        child.finish();
                        record.state = phase::key;
                        return accept::pending;
                    }
                    return result;
                }
        }
        return fail_input<B>(ec, errc::invalid_state);
    }
};

/** Consume one subtree while its parent remains at the current member or element. */
template <class B, class Source>
class value_reader {
    Source& next_;
    boost::system::error_code& ec_;
    project_options const& options_;

    template <class T>
    accept sequence(T& out, event const& first) {
        if (first.kind != event_kind::begin_array) {
            return fail_input<B>(ec_, errc::type_mismatch);
        }
        sequence_input<T, B, true> element;
        element.begin(out);
        for (;;) {
            auto const e = next_(false, ec_);
            if (ec_) {
                return accept::failed;
            }
            if (e.kind == event_kind::end_array) {
                element.finish(out);
                return accept::complete;
            }
            if (read(element.current(out), e) != accept::complete || !element.publish(out, ec_)) {
                return accept::failed;
            }
        }
    }

    template <class T>
    accept record(T& out, event const& first) {
        using fields = record_input<B, T>;
        using schema = fields::schema;
        if (first.kind != event_kind::begin_map) {
            return fail_input<B>(ec_, errc::type_mismatch);
        }
        fields keys;
        for (;;) {
            auto const key = next_(false, ec_);
            if (ec_) {
                return accept::failed;
            }
            auto const result = keys.key(key, ec_, options_);
            if (result != accept::pending) {
                return result;
            }
            if (keys.key_started) {
                continue;
            }
            if (keys.state == fields::phase::skip) {
                do {
                    auto const e = next_(false, ec_);
                    if (ec_) {
                        return accept::failed;
                    }
                    keys.skipping(e);
                } while (keys.state == fields::phase::skip);
            } else if constexpr (schema::count != 0) {
                auto const e = next_(false, ec_);
                if (ec_ || schema::visit(out, keys.member, [&](auto& field) {
                               return read(field, e);
                           }) != accept::complete) {
                    return accept::failed;
                }
            }
        }
    }

    template <class T>
    accept read(T& out, event const& first) {
        if constexpr (sequence_for<T, B> && !stateful_leaf<B, T>) {
            return sequence(out, first);
        } else if constexpr (record_for<T, B>) {
            return record(out, first);
        } else {
            // Keep the binding's scalar, compact sequence and map conversions.
            input_state<B, T, true> state{};
            auto result = state(out, first, ec_, options_);
            while ((result == accept::pending || result == accept::pending_bytes) && !ec_) {
                auto const e = next_(result == accept::pending_bytes, ec_);
                if (ec_) {
                    return accept::failed;
                }
                result = state(out, e, ec_, options_);
            }
            return result;
        }
    }

public:
    /** Bind the source and its error channel for this read. */
    value_reader(Source& next, boost::system::error_code& ec, project_options const& opt)
        : next_(next), ec_(ec), options_(opt) {}

    /** Read the root without advancing into a subsequent value. */
    template <class T>
    void operator()(T& out) {
        ec_.clear();
        auto const first = next_(false, ec_);
        if (ec_) {
            return;
        }
        auto const result = read(out, first);
        if (result != accept::complete && !ec_) {
            ec_ = failure<B>(errc::invalid_state);
        }
    }
};

}  // namespace detail

/** Fill a destination from one complete value supplied on demand.

    The source checks the format grammar and returns the next event from
    `next(accepts_bytes, ec)`, with matching container boundaries.
    Its payload remains valid until the next call. A true first argument
    permits a run of octets in place of individual elements. The source
    sets the error code if it cannot supply an event, including at an
    unexpected end. No event after the root is requested.

    Storage reuse and partial updates on failure follow the direct mode
    of typed_reader. A format that needs to suspend a read between events
    can use that visitor instead.

    @tparam B Binding for the destination and error codes.
    @tparam T Destination type.
    @tparam Source Callable supplying generic events.
    @param out Destination to update in place.
    @param next Source of events, advanced through one value.
    @param ec Cleared on entry and set on failure.
    @param options Policy for unknown record keys.
    @see "Typed input"
*/
template <class B, class T, class Source>
    requires destination_for<T, B> && requires(Source& next, boost::system::error_code& ec) {
        { next(false, ec) } -> std::same_as<event>;
    }
void read_value(T& out, Source& next, boost::system::error_code& ec,
                project_options const& options = {}) {
    detail::value_reader<B, Source> reader(next, ec, options);
    reader(out);
}

/** A visitor that fills an application destination from generic events.

    The same schema as output and projection applies. By default a root sequence
    or map is cleared at its first event and receives each entry as soon as it
    is complete, so a failure can leave a prefix of complete entries. A
    record or scalar root is staged and assigned only when complete.
    In reuse mode each field is read directly into the existing object.
    A failure can leave completed fields, a partial element or an old suffix. Record keys are
    matched against the described names in bounded storage, without
    allocating; dynamic keys and strings are built in their destinations.
    A binding can supply `leaf_state<U>` and
    `accept_leaf(state, out, event, ec)` for a leaf or compact sequence.
    The state belongs to one value and survives across fragments. A binding
    that returns `accept::pending_bytes` accepts a bytes event in place of
    individual octets, which remain valid for producers without that option.
    Errors use the binding's domain. No navigation index is built.
    @tparam T Destination type.
    @tparam B Format binding.
    @tparam Reuse Fill existing objects directly, preserving their allocators.
    @see "Typed input"
*/
template <class T, class B, bool Reuse = false>
    requires destination_for<T, B>
class typed_reader {
    static constexpr bool collection = sequence_for<T, B> || map_for<T, B>;

    static constexpr bool direct = collection || Reuse;

    T* out_;
    std::conditional_t<direct, std::monostate, std::optional<T>> staged_;
    detail::input_state<B, T, Reuse> state_{};
    project_options options_;
    bool started_{};
    bool done_{};
    bool accepts_bytes_{};

public:
    /** Bind a destination.
        @param out Destination kept alive while events are delivered.
        @param options Policy for unknown record keys.
    */
    explicit typed_reader(T& out, project_options options = {}) noexcept
        : out_(std::addressof(out)), options_(options) {}

    /** Offer one event.
        @param e Event.
        @param ec Set on failure.
        @return flow::next, or flow::stop after the root completes.
    */
    flow operator()(event const& e, boost::system::error_code& ec) {
        if (done_) {
            ec = failure<B>(errc::invalid_state);
            return flow::next;
        }
        if (!started_) {
            started_ = true;
            // A compact sequence handled as a leaf bypasses the sequence opener.
            if constexpr (collection && !Reuse && detail::stateful_leaf<B, T>) {
                wire::start<B>(*out_);
            } else if constexpr (!direct) {
                staged_.emplace();
            }
        }
        if constexpr (!direct) {
            // The staged root exists from the first event on, unless constructing it threw.
            if (!staged_) {
                ec = failure<B>(errc::invalid_state);
                return flow::next;
            }
        }
        auto& target = [&] -> T& {
            if constexpr (direct) {
                return *out_;
            } else {
                return *staged_;
            }
        }();
        auto const r = state_(target, e, ec, options_);
        accepts_bytes_ = r == accept::pending_bytes;
        if (r == accept::complete) {
            done_ = true;
            if constexpr (!direct) {
                wire::commit<B>(*out_, std::move(*staged_), ec);
                staged_.reset();
            }
            return flow::stop;
        }
        return flow::next;
    }

    /** Whether the root value is complete.
        @return True once the event that completes the root was accepted.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Whether the active conversion can consume a run of octets as one bytes event.
        @return True when the binding requested a block after the last event.
    */
    [[nodiscard]] bool accepts_bytes() const noexcept { return accepts_bytes_; }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_INPUT_HPP
