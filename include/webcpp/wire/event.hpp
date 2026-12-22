// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_EVENT_HPP
#define WEBCPP_WIRE_EVENT_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/error.hpp>

#include <boost/system/result.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::wire {

/** The kind of a generic event.

    Generic events are a projection of each format's native events, shared
    by cross-format algorithms. A format keeps its own native events with full
    fidelity. A value without a generic model is a `native` event that names
    the format's own type code and carries its encoded bytes.
*/
enum class event_kind : std::uint8_t {
    /** Open a sequence.

        `count` is the declared element count when known.
    */
    begin_array,
    /** Close the innermost sequence. */
    end_array,
    /** Open a map or record.

        `count` is the declared pair count when known.
    */
    begin_map,
    /** Close the innermost map or record. */
    end_map,
    /** A null value. */
    null,
    /** CBOR undefined, or another format's absent value. */
    undefined,
    /** A boolean in `argument` (0 or 1). */
    boolean,
    /** An exact integer: `negative` selects -1 - argument, else argument. */
    integer,
    /** An exact integer spelled in decimal in `data`, for values beyond 64 bits. */
    decimal,
    /** An IEEE value: `width` bits stored in `argument`, the value in `number`. */
    floating,
    /** Text in `data`, which may be one fragment. */
    text,
    /** Octets in `data`, which may be one fragment. */
    bytes,
    /** A CBOR tag number in `argument`, applying to the next value. */
    tag,
    /** An extension: type code in `subtype`, payload in `data`. */
    extension,
    /** A format-specific value: type code in `subtype`, encoding in `data`. */
    native,
};

/** Where an event occurs in its parent. */
enum class position : std::uint8_t {
    /** A top-level value. */
    root,
    /** An element of a sequence. */
    element,
    /** A map key. */
    key,
    /** A map value. */
    value,
};

/** One generic event, valid until the producing cursor or parser advances.

    The structure is small and trivially copyable; payload bytes are borrowed
    from the producer's input or from a callback argument, never owned.
*/
struct event {
    /** What the event denotes. */
    event_kind kind{};
    /** Where it occurs in its parent. */
    position where{};
    /** Text, bytes or decimal fragment: further fragments follow. */
    bool partial{};
    /** Integer sign: the value is -1 - argument when true. */
    bool negative{};
    /** The source head requires a representation this generic event cannot reproduce. */
    bool non_preferred{};
    /** IEEE width in bits (16, 32 or 64) of a floating event. */
    std::uint8_t width{};
    /** Container nesting depth of the event, zero for a root. */
    std::uint32_t depth{};
    /** Extension, native, integer, container or binary subtype, zero when unspecified. */
    std::int64_t subtype{};
    /** Integer argument, boolean, tag number or raw IEEE bits. */
    std::uint64_t argument{};
    /** Declared element or pair count, or the total payload length of a string. */
    std::optional<std::uint64_t> count{};
    /** Value of a floating event. */
    double number{};
    /** Borrowed payload. */
    byte_view data{};
    /** Absolute offset of the first byte of the token, when known. */
    std::uint64_t offset{};
};

/** Build a signed integer event.
    @param value Exact value.
    @return An integer event.
*/
[[nodiscard]] constexpr event make_integer(std::int64_t value) noexcept {
    event e{};
    e.kind = event_kind::integer;
    if (value < 0) {
        e.negative = true;
        e.argument = static_cast<std::uint64_t>(-(value + 1));
    } else {
        e.argument = static_cast<std::uint64_t>(value);
    }
    return e;
}

/** Build an unsigned integer event.
    @param value Exact value.
    @return An integer event.
*/
[[nodiscard]] constexpr event make_unsigned(std::uint64_t value) noexcept {
    event e{};
    e.kind = event_kind::integer;
    e.argument = value;
    return e;
}

/** Build a complete text event.
    @param text Borrowed characters.
    @return A text event.
*/
[[nodiscard]] inline event make_text(std::string_view text) noexcept {
    event e{};
    e.kind = event_kind::text;
    e.data = as_bytes(text);
    e.count = text.size();
    return e;
}

/** Build a complete octet string event.
    @param bytes Borrowed octets.
    @return A bytes event.
*/
[[nodiscard]] inline event make_bytes(byte_view bytes) noexcept {
    event e{};
    e.kind = event_kind::bytes;
    e.data = bytes;
    e.count = bytes.size();
    return e;
}

/** Convert an integer event to a machine type with an exact range check.
    @tparam T Integral destination type other than bool.
    @param e An integer event.
    @return The value, type_mismatch for another kind, or integer_overflow.
*/
template <class T>
    requires std::integral<T> && (!std::same_as<T, bool>)
[[nodiscard]] boost::system::result<T> to_integer(event const& e) noexcept {
    if (e.kind != event_kind::integer) {
        return make_error_code(errc::type_mismatch);
    }
    if (!e.negative) {
        if (!std::in_range<T>(e.argument)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(e.argument);
    }
    if constexpr (std::is_unsigned_v<T>) {
        return make_error_code(errc::integer_overflow);
    } else {
        // value = -1 - argument; representable iff argument <= -(min + 1).
        // The parentheses keep a windows.h min macro from expanding.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        auto const limit = static_cast<std::uint64_t>(-((std::numeric_limits<T>::min)() + 1));
        if (e.argument > limit) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(-static_cast<T>(e.argument) - 1);
    }
}

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_EVENT_HPP
