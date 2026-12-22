// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_SHAPE_HPP
#define WEBCPP_WIRE_SHAPE_HPP

#include <webcpp/wire/config.hpp>

#include <boost/describe.hpp>

#include <concepts>
#include <cstddef>
#include <ranges>
#include <type_traits>
#include <utility>

namespace webcpp::wire {

/** A type whose public data members are listed with Boost.Describe.
    @tparam T Candidate type.
*/
template <class T>
concept described = boost::describe::has_describe_members<T>::value;

/** Read-only traversal exposing stable elements by const reference.

    The traversal of a source is repeatable and never yields proxies, so a
    writer can retain element addresses while the source stays unchanged.
    @tparam T Candidate range type.
*/
template <class T>
concept stable_range =
    std::ranges::forward_range<T const> && std::same_as<std::ranges::range_reference_t<T const>,
                                                        std::ranges::range_value_t<T const> const&>;

/** Insertion responses whose success convention the algorithms understand.

    void means success, a bool reports it, and a pair-like response reports
    it in its `second` member, as `std::set::insert` does.
    @tparam R Response type of an insertion.
*/
template <class R>
concept insertion_result = std::same_as<R, void> || std::same_as<R, bool> || requires(R&& r) {
    { r.second } -> std::same_as<bool&>;
};

/** An associative container whose entries expose a key and a mapped value.

    Output borrows `entry.first` and `entry.second`. Input inserts complete
    entries with `emplace` and checks the reported insertion, so a unique
    index never discards an equivalent key silently.
    @tparam T Candidate container type.
*/
template <class T>
concept dynamic_map = !described<T> && stable_range<T> && requires {
    typename T::key_type;
    typename T::mapped_type;
} && requires(std::ranges::range_reference_t<T const> entry) {
    { entry.first } -> std::same_as<typename T::key_type const&>;
    { entry.second } -> std::same_as<typename T::mapped_type const&>;
};

/** A dynamic map whose insertion reports equivalent keys, so keys are unique.

    The same requirements hold for output and input, so a type's eligibility
    never depends on the direction. Multimaps are excluded in both
    directions: their output could repeat a key, and their input could not
    report a duplicate.
    @tparam T Candidate container type.
*/
template <class T>
concept unique_map = dynamic_map<T> && requires(T& out, T::key_type k, T::mapped_type v) {
    { out.clear() } -> std::same_as<void>;
    { out.emplace(std::move(k), std::move(v)).second } -> std::convertible_to<bool>;
};

/** A dynamic map that input can fill: every unique map can.
    @tparam T Candidate container type.
*/
template <class T>
concept fillable_map = unique_map<T>;

/** A range denoting an encoded sequence, excluding records and maps.
    @tparam T Candidate range type.
*/
template <class T>
concept sequence_range = !described<T> && !requires { typename T::mapped_type; } && stable_range<T>;

/** A sequence that input can fill in traversal order.
    @tparam T Candidate container type.
*/
template <class T>
concept fillable_sequence =
    sequence_range<T> && std::default_initializable<std::ranges::range_value_t<T const>> &&
    std::move_constructible<std::ranges::range_value_t<T const>> &&
    requires(T& out, std::ranges::range_value_t<T const> value) {
        { out.clear() } -> std::same_as<void>;
        { out.push_back(std::move(value)) } -> insertion_result;
    };

/** A contiguous container of octets, usable as an encoded byte string.
    @tparam T Candidate container type.
*/
template <class T>
concept byte_container =
    std::ranges::contiguous_range<T const> && std::ranges::sized_range<T const> &&
    (std::same_as<std::ranges::range_value_t<T const>, std::byte> ||
     std::same_as<std::ranges::range_value_t<T const>, unsigned char>);

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_SHAPE_HPP
