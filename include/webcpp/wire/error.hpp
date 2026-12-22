// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_ERROR_HPP
#define WEBCPP_WIRE_ERROR_HPP

#include <webcpp/wire/config.hpp>

#include <boost/system/error_category.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/is_error_code_enum.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>

namespace webcpp::wire {

/** Format-independent failures of the shared mapping and streaming algorithms.

    A format binding translates each value to its own error domain when the
    format already defines an observable code for the same condition, so
    existing contracts keep their codes. The values are stable.
*/
enum class errc {
    /** No failure. */
    success = 0,
    /** The encoded kind cannot initialize the destination type. */
    type_mismatch = 1,
    /** An integer is outside the range of the destination type. */
    integer_overflow = 2,
    /** A closed record lacks a required field. */
    missing_field = 3,
    /** A closed record contains a field it does not describe. */
    unknown_field = 4,
    /** A record or a map contains the same key twice. */
    duplicate_key = 5,
    /** The destination refused a complete element or entry. */
    sink_rejected = 6,
    /** A legal encoded value has no lossless representation in the target. */
    unsupported_value = 7,
    /** Text is not valid in the encoding the target requires. */
    invalid_text = 8,
    /** An operation is not valid in the current state of the object. */
    invalid_state = 9,
    /** The supplied output storage cannot hold the next step. */
    insufficient_buffer = 10,
    /** The output would exceed a configured or representable size. */
    output_limit_exceeded = 11,
    /** Map keys violate the order the selected profile requires. */
    unordered_keys = 12,
    /** The input ended before the current value was complete. */
    incomplete = 13,
    /** A consumer stopped the traversal on purpose. */
    stopped = 14,
    /** The source shape cannot be expressed by the selected format. */
    unsupported_shape = 15,
};

namespace detail {

/** Boost.System category for the shared Wire conditions. */
class wire_category final : public boost::system::error_category {
public:
    /** Binds the stable category identity. */
    constexpr wire_category() noexcept : error_category(0x7769726500000000ULL) {}

    /** Reports the fixed category name. */
    char const* name() const noexcept override { return "webcpp.wire"; }

    /** Returns the symbolic identifier of a code, or a fallback. */
    std::string message(int n) const override {
        static constexpr auto names = std::to_array<char const*>({
            "success",
            "type_mismatch",
            "integer_overflow",
            "missing_field",
            "unknown_field",
            "duplicate_key",
            "sink_rejected",
            "unsupported_value",
            "invalid_text",
            "invalid_state",
            "insufficient_buffer",
            "output_limit_exceeded",
            "unordered_keys",
            "incomplete",
            "stopped",
            "unsupported_shape",
        });
        if (n < 0 || std::cmp_greater_equal(n, names.size())) {
            return "unknown wire error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for every Wire condition. */
inline constexpr wire_category category_instance{};

}  // namespace detail

/** The category of every wire::errc value.
    @return A reference with static storage duration.
*/
[[nodiscard]] inline boost::system::error_category const& wire_category() noexcept {
    return detail::category_instance;
}

/** Convert a condition to a Boost.System error code.
    @param code Wire condition.
    @return The code in the webcpp.wire category.
*/
[[nodiscard]] inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

}  // namespace webcpp::wire

namespace boost::system {
/** Make wire::errc implicitly convertible to error_code. */
template <>
struct is_error_code_enum<webcpp::wire::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_WIRE_ERROR_HPP
