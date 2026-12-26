// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_SCHEMA_HPP
#define WEBCPP_WIRE_SCHEMA_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/names.hpp>
#include <webcpp/wire/shape.hpp>

#include <boost/describe.hpp>
#include <boost/mp11.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <string_view>
#include <type_traits>

namespace webcpp::wire {

/** Public data members of a described record in declaration order.
    @tparam T Described record.
*/
template <class T>
using public_members = boost::describe::describe_members<T, boost::describe::mod_public>;

/** The compile-time key layout of one described record under one binding.

    Field discovery, name resolution, collision detection and every
    supported key order are computed once. A run-time profile selects one
    of the precomputed permutations, so no traversal sorts record keys.
    @tparam T Described record.
    @tparam Binding Format binding supplying optional `override_name<Member>`.
    @see "Schema, names and orders"
*/
template <described T, class Binding>
struct record_schema {
    /** Member descriptors in declaration order. */
    using members = public_members<T>;

    /** Number of described public members. */
    static constexpr std::size_t count = boost::mp11::mp_size<members>::value;

    /** Index returned by find for an unknown key. */
    static constexpr std::size_t npos = count;

    /** Resolved keys in declaration order. */
    static constexpr std::array<std::string_view, count> declared = [] {
        std::array<std::string_view, count> result{};
        std::size_t i{};
        boost::mp11::mp_for_each<members>(
            [&](auto d) { result[i++] = resolved_name<Binding, decltype(d)>; });
        return result;
    }();

private:
    static constexpr std::array<std::size_t, count> sorted(key_order order) {
        std::array<std::size_t, count> p{};
        for (std::size_t i = 0; i < count; ++i) {
            p[i] = i;
        }
        // A stable insertion sort: std::stable_sort is not constexpr before C++26.
        for (std::size_t i = 1; i < count; ++i) {
            auto const item = p[i];
            auto j = i;
            for (; j > 0 && key_less(order, declared[item], declared[p[j - 1]]); --j) {
                p[j] = p[j - 1];
            }
            p[j] = item;
        }
        return p;
    }

    static constexpr std::array<std::array<std::size_t, count>, key_order_count> orders = [] {
        std::array<std::array<std::size_t, count>, key_order_count> all{};
        for (std::size_t o = 0; o < key_order_count; ++o) {
            all[o] = sorted(static_cast<key_order>(o));
        }
        return all;
    }();

public:
    /** True when no two members resolve to the same key. */
    static constexpr bool unique = [] {
        auto const& p = orders[static_cast<std::size_t>(key_order::bytewise)];
        for (std::size_t i = 1; i < count; ++i) {
            if (declared[p[i - 1]] == declared[p[i]]) {
                return false;
            }
        }
        return true;
    }();

    /** Declaration indices in wire order for a policy.
        @param order Selected key order.
        @return A permutation of 0..count-1 with static storage duration.
    */
    [[nodiscard]] static constexpr std::array<std::size_t, count> const& permutation(
        key_order order) noexcept {
        return orders[static_cast<std::size_t>(order)];
    }

    /** Find the declaration index of a key in O(log n) comparisons.
        @param key Exact key bytes.
        @return The member index, or npos.
    */
    [[nodiscard]] static constexpr std::size_t find(std::string_view key) noexcept {
        auto const& p = orders[static_cast<std::size_t>(key_order::bytewise)];
        // At most two candidates need only equality. Try the same midpoint
        // as binary search, including for schemas with colliding names.
        if constexpr (count == 1) {
            return key == declared[0] ? 0 : npos;
        } else if constexpr (count == 2) {
            if (key == declared[p[1]]) {
                return p[1];
            }
            return key == declared[p[0]] ? p[0] : npos;
        } else {
            std::size_t lo = 0;
            std::size_t hi = count;
            while (lo < hi) {
                auto const mid = lo + ((hi - lo) / 2);
                auto const c = compare_bytes(declared[p[mid]], key);
                if (c == 0) {
                    return p[mid];
                }
                if (c < 0) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return npos;
        }
    }

    /** Apply a callable to the member at a declaration index.

        Only records with at least one member can be visited; algorithms reach
        no member of an empty record.
        @tparam U T, possibly const.
        @tparam F Callable accepting a reference to every member type.
        @param record Object holding the member.
        @param index Declaration index below count.
        @param f Callable receiving the member by reference.
        @return What f returns for the member.
    */
    template <class U, class F>
        requires std::same_as<std::remove_cvref_t<U>, T> && (count > 0)
    static decltype(auto) visit(U& record, std::size_t index, F&& f) {
        return boost::mp11::mp_with_index<count>(index, [&](auto i) -> decltype(auto) {
            using descriptor = boost::mp11::mp_at<members, decltype(i)>;
            return f(record.*descriptor::pointer);
        });
    }
};

namespace detail {

/** Whether a binding admits records without members, true by default. */
template <class B>
consteval bool allows_empty_records() {
    if constexpr (requires { B::allow_empty_records; }) {
        return B::allow_empty_records;
    } else {
        return true;
    }
}

/** A counted binding needs a size for every non-leaf sequence and map. */
template <class T, class B>
concept range_size_allowed = !requires { B::sized_ranges_only; } || !B::sized_ranges_only ||
                             std::ranges::sized_range<T const>;

/** Whether a binding converts T directly. */
template <class B, class T>
consteval bool is_leaf() {
    return B::template leaf<T>;
}

/** Whether a binding admits K as the key of a dynamic map, false by default. */
template <class B, class K>
consteval bool is_map_key() {
    if constexpr (requires { B::template map_key<K>; }) {
        return B::template map_key<K>;
    } else {
        return false;
    }
}

template <class T, class B, bool Read, class Path>
consteval bool supported_shape();

}  // namespace detail

/** Check that a finite application schema maps to a format.

    Leaves are whatever the binding admits. A described record never falls
    back to its range interface. Records need public members only, no
    described bases, no unions and unique resolved keys. An optional
    `B::valid_name(std::string_view)` checks each resolved key at compile
    time. Maps need keys the binding admits. With `B::sized_ranges_only`
    true, every map and sequence must have a size when traversed as const.
    Type cycles are rejected. Input additionally requires default
    construction and the insertion operations it uses.
    @tparam T Candidate type.
    @tparam B Format binding.
    @tparam Read True for input, false for output.
    @tparam Path The enclosing types already being checked, empty for a root.
    @return True when T maps to the format in that direction.
*/
template <class T, class B, bool Read, class Path = boost::mp11::mp_list<>>
consteval bool supported() {
    if constexpr (!std::same_as<T, std::remove_cvref_t<T>> ||
                  boost::mp11::mp_contains<Path, T>::value) {
        return false;
    } else {
        return detail::supported_shape<T, B, Read, boost::mp11::mp_push_back<Path, T>>();
    }
}

namespace detail {

/** Whether a described record has the shape every binding requires.

    The same rules for output and input, as the Bencode reference had them,
    so adding Wire never changes which overloads a type selects: no described
    bases, no union, default construction, move construction and assignment,
    public members only and unique resolved keys.
    @tparam T Described record.
    @tparam B Format binding.
*/
template <class T, class B>
consteval bool record_shape() {
    namespace bd = boost::describe;
    namespace mp = boost::mp11;
    if constexpr (!bd::has_describe_bases<T>::value || std::is_union_v<T> ||
                  !std::default_initializable<T> || !std::is_move_assignable_v<T> ||
                  !std::is_move_constructible_v<T>) {
        return false;
    } else {
        using all = bd::describe_members<T, bd::mod_any_access | bd::mod_any_member>;
        using bases = bd::describe_bases<T, bd::mod_any_access>;
        using schema = record_schema<T, B>;
        if constexpr (requires(std::string_view name) { B::valid_name(name); }) {
            for (auto const name : schema::declared) {
                if (!B::valid_name(name)) {
                    return false;
                }
            }
        }
        return mp::mp_empty<bases>::value && mp::mp_size<all>::value == schema::count &&
               schema::unique && (schema::count != 0 || allows_empty_records<B>());
    }
}

/** Check a type that is neither cv-qualified nor on its own path of enclosing types.
    @tparam T Candidate type.
    @tparam B Format binding.
    @tparam Read True for input, false for output.
    @tparam Path The enclosing types, T last.
*/
template <class T, class B, bool Read, class Path>
consteval bool supported_shape() {
    if constexpr (is_leaf<B, T>()) {
        return !Read || (std::default_initializable<T> && std::is_move_assignable_v<T>);
    } else if constexpr (described<T>) {
        if constexpr (!record_shape<T, B>()) {
            return false;
        } else {
            bool ok = true;
            // Keep cv-qualification: const and volatile members are rejected.
            boost::mp11::mp_for_each<public_members<T>>([&](auto d) {
                using member_type =
                    std::remove_reference_t<decltype(std::declval<T&>().*d.pointer)>;
                ok = ok && supported<member_type, B, Read, Path>();
            });
            return ok;
        }
    } else if constexpr (dynamic_map<T>) {
        using key_type = T::key_type;
        using mapped_type = T::mapped_type;
        if constexpr (!range_size_allowed<T, B> || !unique_map<T> || !is_map_key<B, key_type>()) {
            return false;
        } else if constexpr (Read) {
            return std::default_initializable<key_type> && std::move_constructible<key_type> &&
                   std::default_initializable<mapped_type> &&
                   std::move_constructible<mapped_type> && supported<mapped_type, B, Read, Path>();
        } else {
            return supported<mapped_type, B, Read, Path>();
        }
    } else if constexpr (sequence_range<T>) {
        using value_type = std::ranges::range_value_t<T const>;
        if constexpr (!range_size_allowed<T, B> || (Read && !fillable_sequence<T>)) {
            return false;
        } else {
            return supported<value_type, B, Read, Path>();
        }
    } else {
        return false;
    }
}

}  // namespace detail

/** A value with a finite, unambiguous output mapping to the binding's format.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept source_for = supported<T, B, false>();

/** A value whose entire schema supports checked assignment and insertion.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept destination_for = supported<T, B, true>();

/** A described record eligible for a binding.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept record_for = described<T> && !detail::is_leaf<B, T>() && source_for<T, B>;

/** A dynamic map eligible for a binding.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept map_for = !detail::is_leaf<B, T>() && dynamic_map<T> && source_for<T, B>;

/** A sequence eligible for a binding, distinct from leaves, records and maps.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept sequence_for =
    !detail::is_leaf<B, T>() && !dynamic_map<T> && sequence_range<T> && source_for<T, B>;

/** A scalar the binding converts directly.
    @tparam T Candidate type.
    @tparam B Format binding.
*/
template <class T, class B>
concept leaf_for = detail::is_leaf<B, T>();

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_SCHEMA_HPP
