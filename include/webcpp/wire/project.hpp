// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_PROJECT_HPP
#define WEBCPP_WIRE_PROJECT_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/destination.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::wire {

/** Policy for keys a closed record does not describe. */
enum class unknown_keys : unsigned char {
    /** Report unknown_field.

        Nothing is dropped silently.
    */
    reject,
    /** Skip the entry after checking that its key is admissible. */
    ignore,
};

/** Options of a projection. */
struct project_options {
    /** What to do with keys a record does not describe. */
    unknown_keys unknown = unknown_keys::reject;
};

namespace detail {

/** The key order a binding's strict views guarantee for records, or nullopt. */
template <class B>
consteval std::optional<key_order> canonical_record_order() {
    if constexpr (requires { B::canonical_record_order; }) {
        return B::canonical_record_order;
    } else {
        return std::nullopt;
    }
}

/** Whether a binding checked its element counts against the input, false by default. */
template <class B>
consteval bool validated_counts() {
    if constexpr (requires { B::validated_counts; }) {
        return B::validated_counts;
    } else {
        return false;
    }
}

template <class B, class Node, class T>
void project_node(Node const& v, T& out, project_options const& opt, boost::system::error_code& ec);

/** Ask the binding for a name, preserving a failure from a lazy key accessor. */
template <class B, class Key>
auto record_key(Key const& key, boost::system::error_code& ec) {
    if constexpr (requires { B::record_key(key, ec); }) {
        return B::record_key(key, ec);
    } else {
        return B::record_key(key);
    }
}

/** Read an empty record: an empty map matches, and any key is unknown. */
template <class B, class Node>
void project_empty_record(Node const& v, project_options const& opt,
                          boost::system::error_code& ec) {
    B::each_entry(
        v,
        [&](auto const& key, Node const&) {
            if constexpr (requires { B::record_key(key, ec); }) {
                auto const name = B::record_key(key, ec);
                if (ec) {
                    return false;
                }
                if (!name) {
                    ec = failure<B>(errc::type_mismatch);
                    return false;
                }
            }
            if (opt.unknown == unknown_keys::ignore) {
                return true;
            }
            ec = failure<B>(errc::unknown_field);
            return false;
        },
        ec);
}

/** Read a closed record from a strict view position by position, with no lookups.

    A strict view guarantees unique keys in the canonical order, so each key
    must be the next member of that order.
*/
template <class B, class Node, class T>
void project_in_order(Node const& v, T& out, key_order canonical, project_options const& opt,
                      boost::system::error_code& ec) {
    using schema = record_schema<T, B>;
    auto const size = B::entry_count(v);
    if (!size) {
        ec = failure<B>(errc::type_mismatch);
        return;
    }
    if (*size != schema::count) {
        ec = failure<B>(*size < schema::count ? errc::missing_field : errc::unknown_field);
        return;
    }
    auto const& order = schema::permutation(canonical);
    std::size_t i{};
    B::each_entry(
        v,
        [&](auto const& key, Node const& field) {
            auto const member = order[i++];
            auto const name = detail::record_key<B>(key, ec);
            if (ec) {
                return false;
            }
            if (!name || *name != schema::declared[member]) {
                ec = failure<B>(errc::unknown_field);
                return false;
            }
            schema::visit(out, member,
                          [&](auto& m) { detail::project_node<B>(field, m, opt, ec); });
            return !ec;
        },
        ec);
}

/** Read a record whose keys are matched by name, in any order. */
template <class B, class Node, class T>
void project_by_name(Node const& v, T& out, project_options const& opt,
                     boost::system::error_code& ec) {
    using schema = record_schema<T, B>;
    std::bitset<schema::count> seen;
    std::size_t matched{};
    B::each_entry(
        v,
        [&](auto const& key, Node const& field) {
            auto const name = detail::record_key<B>(key, ec);
            if (ec) {
                return false;
            }
            if (!name) {
                ec = failure<B>(errc::type_mismatch);
                return false;
            }
            auto const member = schema::find(*name);
            if (member == schema::npos) {
                if (opt.unknown == unknown_keys::ignore) {
                    return true;
                }
                ec = failure<B>(errc::unknown_field);
                return false;
            }
            if (seen.test(member)) {
                ec = failure<B>(errc::duplicate_key);
                return false;
            }
            seen.set(member);
            ++matched;
            schema::visit(out, member,
                          [&](auto& m) { detail::project_node<B>(field, m, opt, ec); });
            return !ec;
        },
        ec);
    if (!ec && matched != schema::count) {
        ec = failure<B>(errc::missing_field);
    }
}

/** Read one record from a map node, matching keys by name or by position. */
template <class B, class Node, class T>
void project_record(Node const& v, T& out, project_options const& opt,
                    boost::system::error_code& ec) {
    if constexpr (record_schema<T, B>::count == 0) {
        detail::project_empty_record<B>(v, opt, ec);
    } else {
        constexpr auto canonical = canonical_record_order<B>();
        if constexpr (canonical.has_value()) {
            if (opt.unknown == unknown_keys::reject) {
                detail::project_in_order<B>(v, out, *canonical, opt, ec);
                return;
            }
        }
        detail::project_by_name<B>(v, out, opt, ec);
    }
}

/** Fill a staged value or append complete entries to a collection. */
template <class B, class Node, class T>
void project_node(Node const& v, T& out, project_options const& opt,
                  boost::system::error_code& ec) {
    wire::start<B>(out);
    if constexpr (leaf_for<T, B>) {
        B::read_leaf(v, out, ec);
    } else if constexpr (sequence_for<T, B>) {
        if constexpr (requires {
                          B::element_count(v);
                          out.reserve(std::size_t{});
                          out.max_size();
                      }) {
            if (auto n = B::element_count(v)) {
                // A count read from the input is only a hint unless the binding
                // validated it against the input; cap it like Serde's size hints.
                if constexpr (!validated_counts<B>()) {
                    using value_type = std::ranges::range_value_t<T const>;
                    constexpr std::size_t cap =
                        (std::max)(std::size_t{1}, (std::size_t{1} << 20U) / sizeof(value_type));
                    *n = (std::min)(*n, cap);
                }
                if (*n <= out.max_size()) {
                    out.reserve(*n);
                }
            }
        }
        B::each_element(
            v,
            [&](Node const& item) {
                std::ranges::range_value_t<T const> element{};
                detail::project_node<B>(item, element, opt, ec);
                return !ec && wire::commit<B>(out, std::move(element), ec);
            },
            ec);
    } else if constexpr (map_for<T, B>) {
        B::each_entry(
            v,
            [&](auto const& key, Node const& field) {
                typename T::key_type k{};
                B::read_key(key, k, ec);
                if (ec) {
                    return false;
                }
                typename T::mapped_type value{};
                detail::project_node<B>(field, value, opt, ec);
                return !ec && wire::insert_entry<B>(out, std::move(k), std::move(value), ec);
            },
            ec);
    } else {
        static_assert(record_for<T, B>);
        detail::project_record<B>(v, out, opt, ec);
    }
}

}  // namespace detail

/** Project a borrowed view node into an application destination.

    The algorithm only navigates the view, so it never reparses or
    re-encodes. A binding supplies, for its node type,
    `each_element(node, f, ec)` and `each_entry(node, f, ec)` (which set ec for
    a kind mismatch or a lazily detected malformation, and stop when f returns
    false), `record_key(key, ec)` or `record_key(key)`, `read_key(key, out, ec)` and
    `read_leaf(node, out, ec)`.
    It may declare `canonical_record_order` with `entry_count(node)` when its
    strict views guarantee unique keys in that order, and `element_count`,
    which reserves at most 1 MiB of elements unless the binding declares
    `validated_counts` because its counts were checked against the input. A
    sequence or map destination is cleared and receives complete entries one
    at a time, so a failure can leave a prefix. A record or scalar is assigned
    only after the whole value converted.
    @tparam B Format binding.
    @tparam Node View node type the binding navigates.
    @tparam T Destination type.
    @param v Node of a live view, kept stable and disjoint from out.
    @param out Destination.
    @param ec Cleared on success, otherwise the first failure.
    @param opt Projection policy.
    @see "Projection"
*/
template <class B, class Node, class T>
    requires destination_for<T, B>
void project(Node const& v, T& out, boost::system::error_code& ec, project_options opt = {}) {
    ec.clear();
    if constexpr (sequence_for<T, B> || map_for<T, B>) {
        detail::project_node<B>(v, out, opt, ec);
    } else {
        T value{};
        detail::project_node<B>(v, value, opt, ec);
        if (!ec) {
            wire::commit<B>(out, std::move(value), ec);
        }
    }
}

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_PROJECT_HPP
