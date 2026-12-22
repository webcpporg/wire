// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_BYTES_HPP
#define WEBCPP_WIRE_BYTES_HPP

#include <webcpp/wire/config.hpp>

#include <algorithm>
#include <compare>
#include <cstddef>
#include <span>
#include <string_view>

namespace webcpp::wire {

/** Borrowed read-only octets. */
using byte_view = std::span<std::byte const>;

/** View the characters of a string as octets without copying.
    @param text Characters to reinterpret.
    @return The same storage as bytes.
*/
[[nodiscard]] inline byte_view as_bytes(std::string_view text) noexcept {
    return {reinterpret_cast<std::byte const*>(text.data()), text.size()};
}

/** View octets as characters without copying or validating them.
    @param bytes Octets to reinterpret.
    @return The same storage as characters.
*/
[[nodiscard]] inline std::string_view as_text(byte_view bytes) noexcept {
    return {reinterpret_cast<char const*>(bytes.data()), bytes.size()};
}

/** Compare two octet strings as unsigned bytes, then by length.

    This is the order of Bencode dictionary keys and of the byte-wise
    comparison used by deterministic encodings. It never depends on the
    signedness of char.
    @param a First string.
    @param b Second string.
    @return The order of a relative to b: the first differing byte decides,
        compared as unsigned, else the shorter string comes first.
*/
[[nodiscard]] constexpr std::strong_ordering compare_bytes(std::string_view a,
                                                           std::string_view b) noexcept {
    auto const n = (std::min)(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        auto const x = static_cast<unsigned char>(a[i]);
        auto const y = static_cast<unsigned char>(b[i]);
        if (x != y) {
            return x <=> y;
        }
    }
    return a.size() <=> b.size();
}

/** Strict weak order over unsigned octets. */
struct byte_less {
    /** Compare two character spans as unsigned octets.
        @param a First string.
        @param b Second string.
        @return True if a precedes b in the order of compare_bytes.
    */
    [[nodiscard]] constexpr bool operator()(std::string_view a, std::string_view b) const noexcept {
        return compare_bytes(a, b) < 0;
    }

    /** Compare two byte spans as unsigned octets.
        @param a First octets.
        @param b Second octets.
        @return True if a precedes b in the order of compare_bytes.
    */
    [[nodiscard]] bool operator()(byte_view a, byte_view b) const noexcept {
        return compare_bytes(as_text(a), as_text(b)) < 0;
    }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_BYTES_HPP
