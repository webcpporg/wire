// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_NAMES_HPP
#define WEBCPP_WIRE_NAMES_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/bytes.hpp>

#include <cstdint>
#include <string_view>

namespace webcpp::wire {

/** Override the key of one described data member for every format.

    Specialize this variable template before the first use of the enclosing
    type. The default null view selects the Boost.Describe identifier. A
    non-null view selects its exact bytes, including an empty name or
    embedded zeroes where the format admits them. A format can override the
    shared name again with its own specialization point, which wins.

    @code
    template <>
    inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";
    @endcode
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** The format-specific override of a member key, or a null view. */
template <class Binding, auto Member>
consteval std::string_view format_override() noexcept {
    if constexpr (requires { Binding::template override_name<Member>; }) {
        return Binding::template override_name<Member>;
    } else {
        return {};
    }
}

/** The key of a described member, in the precedence resolved_name documents. */
template <class Binding, class D>
consteval std::string_view resolve_name() noexcept {
    if (format_override<Binding, D::pointer>().data() != nullptr) {
        return format_override<Binding, D::pointer>();
    }
    if (field_name<D::pointer>.data() != nullptr) {
        return field_name<D::pointer>;
    }
    return std::string_view(D::name);
}

}  // namespace detail

/** The key a format writes and matches for a described member.

    The precedence is fixed: a non-null format override, then a non-null
    wire::field_name, then the described identifier. Resolution happens before
    ordering and before collision detection.
    @tparam Binding Format binding that may declare `override_name<Member>`.
    @tparam D Boost.Describe member descriptor.
*/
template <class Binding, class D>
inline constexpr std::string_view resolved_name = detail::resolve_name<Binding, D>();

/** The order of record keys on the wire, selectable at run time. */
enum class key_order : std::uint8_t {
    /** Keep the declaration order of the record. */
    declaration,
    /** Compare keys as unsigned octets (Bencode). */
    bytewise,
    /** Shorter keys first, then unsigned octets.

        For definite text keys in preferred serialization this equals both
        deterministic CBOR orders.
    */
    length_first,
};

/** Number of key_order values. */
inline constexpr std::size_t key_order_count = 3;

/** Strict weak order of two keys under a policy.
    @param order Selected policy; declaration compares nothing.
    @param a First key.
    @param b Second key.
    @return True if a precedes b.
*/
[[nodiscard]] constexpr bool key_less(key_order order, std::string_view a,
                                      std::string_view b) noexcept {
    switch (order) {
        case key_order::declaration: return false;
        case key_order::bytewise: return compare_bytes(a, b) < 0;
        case key_order::length_first:
            return a.size() != b.size() ? a.size() < b.size() : compare_bytes(a, b) < 0;
    }
    return false;
}

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_NAMES_HPP
