// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_OUTPUT_HPP
#define WEBCPP_WIRE_OUTPUT_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/container/vector.hpp>
#include <boost/mp11.hpp>
#include <boost/variant2/variant.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <type_traits>
#include <utility>

namespace webcpp::wire {

namespace detail {

/** A fixed key order applies to all record traversals of this writer. */
template <class W>
concept fixed_order_writer =
    std::same_as<typename W::static_record_names,
                 std::integral_constant<key_order, W::static_record_names::value>>;

/** Direct writers can request a check of every announced range size. */
template <class W>
concept checks_extent = std::same_as<typename W::verify_source_extent, void>;

/** Direct writers can require strictly increasing map keys. */
template <class W>
concept checks_order = std::same_as<typename W::verify_source_order, void>;

}  // namespace detail

/** The record key order a writer selects, declaration order by default.
    @tparam W Structural writer type. A fixed `static_record_names` order takes precedence over
   `record_order()`.
    @param w Structural writer.
    @return The policy for the current output.
*/
template <class W>
[[nodiscard]] key_order record_order_of(W const& w) noexcept {
    if constexpr (detail::fixed_order_writer<W>) {
        return W::static_record_names::value;
    } else if constexpr (requires {
                             { w.record_order() } -> std::convertible_to<key_order>;
                         }) {
        return w.record_order();
    } else {
        return key_order::declaration;
    }
}

namespace detail {

/** A writer that orders dynamic map keys with its own comparator. */
template <class W, class K>
concept sorting_writer = requires(W const& w, K const& a, K const& b) {
    { w.map_key_less(a, b) } -> std::convertible_to<bool>;
};

/** Whether a writer sorts the keys of dynamic maps: it may declare when it does. */
template <class W, class K>
bool sorts_map_keys(W const& w) {
    if constexpr (!sorting_writer<W, K>) {
        return false;
    } else if constexpr (requires {
                             { w.sort_map_keys() } -> std::convertible_to<bool>;
                         }) {
        return w.sort_map_keys();
    } else {
        return true;
    }
}

/** The size of a sized range, nullopt for another. */
template <class R>
std::optional<std::size_t> size_hint(R const& r) {
    if constexpr (std::ranges::sized_range<R const>) {
        return static_cast<std::size_t>(std::ranges::size(r));
    } else {
        return std::nullopt;
    }
}

template <class T, class B>
struct output_state;

/** Hold the traversal state of the active member of a record only. */
template <class T, class B>
class member_state {
    template <class D>
    using state = output_state<std::remove_cvref_t<decltype(std::declval<T&>().*D::pointer)>, B>;
    using types = boost::mp11::mp_unique<boost::mp11::mp_transform<state, public_members<T>>>;
    boost::mp11::mp_rename<boost::mp11::mp_push_front<types, boost::variant2::monostate>,
                           boost::variant2::variant>
        active_;

public:
    /** The state of a member of type M, replacing the state of another member. */
    template <class M>
    output_state<M, B>& get() {
        if (auto* current = boost::variant2::get_if<output_state<M, B>>(&active_)) {
            return *current;
        }
        return active_.template emplace<output_state<M, B>>();
    }

    /** Drop the state of the member that completed. */
    void finish() { active_.template emplace<0>(); }
};

/** Submit an operation, run a continuation when the writer accepted it, and return its result.

    The operation is a callable so that its result is created in the storage of
    this function's own result: the compiler may elide the copy of the named local result.
    @param submit Callable that submits one operation and returns the writer's result,
        contextually convertible to bool.
    @param then Continuation run only when the result reports success.
    @return The writer's result.
*/
template <class Submit, class F>
std::invoke_result_t<Submit> on_success(Submit&& submit, F&& then) {
    // Class results may need a mutable conversion to bool or a move on return.
    using result_type = std::invoke_result_t<Submit>;
    using local_type =
        std::conditional_t<std::is_scalar_v<result_type>, result_type const, result_type>;
    local_type status = std::forward<Submit>(submit)();
    if (status) {
        std::forward<F>(then)();
    }
    return status;
}

/** A scalar leaf is submitted in a single step. */
template <class T, class B>
struct output_state {
    /** Whether a submitted leaf left work: never. */
    [[nodiscard]] bool active() const noexcept { return false; }

    /** Submit the leaf. */
    template <class W>
    auto operator()(T const& value, W& w) {
        return w.leaf(value);
    }
};

/** Keep one iterator and the state of the current element. */
template <class T, class B>
    requires sequence_for<T, B>
struct output_state<T, B> {
    /** The current element, engaged between the begin and the end operations. */
    std::optional<std::ranges::iterator_t<T const>> position;
    /** The state of the current element. */
    [[no_unique_address]] output_state<std::ranges::range_value_t<T const>, B> child;

    /** Whether the sequence is open. */
    [[nodiscard]] bool active() const noexcept { return position.has_value(); }

    /** Submit the next operation of the sequence. */
    template <class W>
    auto operator()(T const& items, W& w) {
        if (!position) {
            return on_success([&] { return w.begin_sequence(size_hint(items)); },
                              [&] { position.emplace(std::ranges::begin(items)); });
        }
        if (*position == std::ranges::end(items)) {
            return on_success([&] { return w.end_sequence(); }, [&] { position.reset(); });
        }
        return on_success([&] { return child(**position, w); },
                          [&] {
                              if (!child.active()) {
                                  ++*position;
                              }
                          });
    }
};

/** Use the same iterator customization points as stable_range even when
    member names would hide the range's free begin and end from range-for.
*/
template <class R>
auto source_elements(R const& source) {
    return std::ranges::subrange(std::ranges::begin(source), std::ranges::end(source));
}

/** Keep the order table empty whenever source iteration is sufficient. */
template <class T, class W>
void collect_entries(T const& items, W& w,
                     boost::container::vector<std::ranges::range_value_t<T const> const*>& order) {
    using key_type = T::key_type;
    order.clear();
    if constexpr (sorting_writer<W, key_type>) {
        if (!sorts_map_keys<W, key_type>(w)) {
            return;
        }
        auto const less = [&w](auto const& a, auto const& b) -> bool {
            return w.map_key_less(a.first, b.first);
        };
        if (std::ranges::is_sorted(items, less)) {
            return;
        }
        if constexpr (std::ranges::sized_range<T const>) {
            order.reserve(std::ranges::size(items));
        }
        for (auto const& item : detail::source_elements(items)) {
            order.push_back(std::addressof(item));
        }
        std::sort(order.begin(), order.end(),
                  [&](auto const* a, auto const* b) { return less(*a, *b); });
    }
}

/** A schema-aware writer may use the names before accepting the record. */
template <class Layout, class W>
auto open_record(W& w) {
    if constexpr (requires { w.begin_record(Layout::count, Layout::declared); }) {
        return w.begin_record(Layout::count, Layout::declared);
    } else {
        return w.begin_record(Layout::count);
    }
}

/** Borrow stable entries, ordering their addresses only when the writer asks. */
template <class T, class B>
    requires map_for<T, B>
struct output_state<T, B> {
    /** The entry type of the map. */
    using entry = std::ranges::range_value_t<T const>;
    /** Iterator for maps whose source order is sufficient. */
    std::optional<std::ranges::iterator_t<T const>> position;
    /** Borrowed entries in output order only when the keys need sorting. */
    boost::container::vector<entry const*> order;
    /** The position of the current entry in order. */
    std::size_t index{};
    /** What the map submits next. */
    enum class step {
        /** The begin operation. */
        start,
        /** The key of the current entry, or the end operation. */
        key,
        /** The value of the current entry. */
        value,
    };
    /** The current step. */
    step state{};
    /** The state of the current value. */
    [[no_unique_address]] output_state<typename T::mapped_type, B> child;

    /** Whether the map is open. */
    [[nodiscard]] bool active() const noexcept { return state != step::start; }

    /** Submit the next operation of the map. */
    template <class W>
    auto operator()(T const& items, W& w) {
        if (!active()) {
            return on_success([&] { return w.begin_map(size_hint(items)); },
                              [&] {
                                  detail::collect_entries(items, w, order);
                                  if (order.empty()) {
                                      position.emplace(std::ranges::begin(items));
                                  }
                                  index = 0;
                                  state = step::key;
                              });
        }
        if (position ? *position == std::ranges::end(items) : index == order.size()) {
            return on_success([&] { return w.end_map(); },
                              [&] {
                                  position.reset();
                                  order.clear();
                                  state = step::start;
                              });
        }
        auto const& item = position ? **position : *order[index];
        if (state == step::key) {
            return on_success([&] { return w.map_key(item.first); }, [&] { state = step::value; });
        }
        return on_success([&] { return child(item.second, w); },
                          [&] {
                              if (!child.active()) {
                                  if (position) {
                                      ++*position;
                                  } else {
                                      ++index;
                                  }
                                  state = step::key;
                              }
                          });
    }
};

/** Visit members in the selected precomputed order, holding one member state. */
template <class T, class B>
    requires record_for<T, B>
struct output_state<T, B> {
    /** The record's schema under the binding. */
    using layout = record_schema<T, B>;
    /** The state of the active member. */
    member_state<T, B> child;
    /** The permutation of the writer's key order. */
    std::array<std::size_t, layout::count> const* order{};
    /** The position of the current member in order. */
    std::size_t index{};
    /** What the record submits next. */
    enum class step {
        /** The begin operation. */
        start,
        /** The key of the current member, or the end operation. */
        key,
        /** The value of the current member. */
        value,
    };
    /** The current step. */
    step state{};

    /** Whether the record is open. */
    [[nodiscard]] bool active() const noexcept { return state != step::start; }

    /** Submit the next operation of the record. */
    template <class W>
    auto operator()(T const& item, W& w) {
        if (!active()) {
            return on_success([&] { return detail::open_record<layout>(w); },
                              [&] {
                                  order = &layout::permutation(record_order_of(w));
                                  index = 0;
                                  state = step::key;
                              });
        }
        if (index == layout::count) {
            return on_success([&] { return w.end_record(); }, [&] { state = step::start; });
        }
        if constexpr (layout::count == 0) {
            std::unreachable();  // index == count was handled above
        } else {
            auto const member = (*order)[index];
            if (state == step::key) {
                return on_success([&] { return w.field(layout::declared[member]); },
                                  [&] { state = step::value; });
            }
            return layout::visit(item, member, [&](auto const& field) {
                using field_type = std::remove_cvref_t<decltype(field)>;
                auto& cursor = child.template get<field_type>();
                return on_success([&] { return cursor(field, w); },
                                  [&] {
                                      if (!cursor.active()) {
                                          child.finish();
                                          ++index;
                                          state = step::key;
                                      }
                                  });
            });
        }
    }
};

/** A complete write follows the finite source schema with no suspension points. */
template <class B>
struct direct_output {
    /** Visit fields in declaration order directly, or use the selected static permutation. */
    template <class T, class W>
    static bool record(T const& item, W& w) {
        using item_schema = record_schema<T, B>;
        if (!static_cast<bool>(detail::open_record<item_schema>(w))) {
            return false;
        }
        if constexpr (item_schema::count == 0) {
            static_cast<void>(record_order_of(w));
        } else {
            if constexpr (fixed_order_writer<W> &&
                          requires { w.template static_field<item_schema, 0>(); }) {
                constexpr auto order = W::static_record_names::value;
                bool accepted = true;
                boost::mp11::mp_for_each<boost::mp11::mp_iota_c<item_schema::count>>(
                    [&](auto position) {
                        constexpr auto index =
                            item_schema::permutation(order)[decltype(position)::value];
                        using descriptor =
                            boost::mp11::mp_at_c<typename item_schema::members, index>;
                        accepted =
                            accepted &&
                            static_cast<bool>(w.template static_field<item_schema, index>()) &&
                            write(item.*descriptor::pointer, w);
                    });
                if (!accepted) {
                    return false;
                }
            } else if (auto const order = record_order_of(w); order == key_order::declaration) {
                std::size_t index = 0;
                bool accepted = true;
                boost::mp11::mp_for_each<typename item_schema::members>([&](auto descriptor) {
                    accepted = accepted &&
                               static_cast<bool>(w.field(item_schema::declared[index++])) &&
                               write(item.*descriptor.pointer, w);
                });
                if (!accepted) {
                    return false;
                }
            } else {
                for (auto const index : item_schema::permutation(order)) {
                    if (!static_cast<bool>(w.field(item_schema::declared[index])) ||
                        !item_schema::visit(item, index,
                                            [&](auto const& field) { return write(field, w); })) {
                        return false;
                    }
                }
            }
        }
        return static_cast<bool>(w.end_record());
    }

    /** Opted-in writers refuse excess input before writing the next element or key. */
    template <class W>
    static bool accept_next(std::optional<std::size_t> const& announced, std::size_t& seen) {
        if constexpr (checks_extent<W>) {
            if (announced && seen == *announced) {
                return false;
            }
            ++seen;
        }
        return true;
    }

    /** Compare adjacent keys only for writers that explicitly request strict order. */
    template <class W, class K>
    static bool accept_key(W& w, K const*& previous, K const& key) {
        if constexpr (sorting_writer<W, K> && checks_order<W>) {
            if (previous != nullptr && !static_cast<bool>(w.map_key_less(*previous, key))) {
                return false;
            }
            previous = std::addressof(key);
        }
        return true;
    }

    /** Submit the entries of a map in the order selected by the binding. */
    template <class T, class W>
    static bool map(T const& items, W& w) {
        auto const announced = size_hint(items);
        std::size_t seen = 0;
        if (!static_cast<bool>(w.begin_map(announced))) {
            return false;
        }
        boost::container::vector<std::ranges::range_value_t<T const> const*> order;
        detail::collect_entries(items, w, order);
        // Source entries remain stable for the duration of a direct write.
        typename T::key_type const* previous = nullptr;
        auto const submit = [&](auto const& item) {
            if (!accept_next<W>(announced, seen)) {
                return false;
            }
            if (!static_cast<bool>(w.map_key(item.first))) {
                return false;
            }
            return accept_key(w, previous, item.first) && write(item.second, w);
        };
        if (order.empty()) {
            for (auto const& item : detail::source_elements(items)) {
                if (!submit(item)) {
                    return false;
                }
            }
        } else {
            for (auto const* item : order) {
                if (!submit(*item)) {
                    return false;
                }
            }
        }
        if constexpr (checks_extent<W>) {
            if (announced && seen != *announced) {
                return false;
            }
        }
        return static_cast<bool>(w.end_map());
    }

    /** Select the structural operation statically for each source type. */
    template <class T, class W>
    static bool write(T const& item, W& w) {
        if constexpr (record_for<T, B>) {
            return record(item, w);
        } else if constexpr (map_for<T, B>) {
            return map(item, w);
        } else if constexpr (sequence_for<T, B>) {
            auto const announced = size_hint(item);
            std::size_t seen = 0;
            if (!static_cast<bool>(w.begin_sequence(announced))) {
                return false;
            }
            for (auto const& element : detail::source_elements(item)) {
                if (!accept_next<W>(announced, seen) || !write(element, w)) {
                    return false;
                }
            }
            if constexpr (checks_extent<W>) {
                if (announced && seen != *announced) {
                    return false;
                }
            }
            return static_cast<bool>(w.end_sequence());
        } else {
            return static_cast<bool>(w.leaf(item));
        }
    }
};

}  // namespace detail

/** Submit a complete source to a structural writer without saving a continuation.

    Operations and key order follow @ref output_traversal. The writer owns
    any diagnostic and retains the accepted prefix on failure. Allocation,
    iterator and writer exceptions propagate.

    A writer may opt into static fields by defining `static_record_names` as
    an integral constant of type key_order and accepting `static_field<Layout, Index>()`.
    This constant selects its fixed permutation. A writer with `using verify_source_extent = void`
    checks sized ranges against the number of submissions. A sorting writer with
    `using verify_source_order = void` requires strictly increasing keys, including after sorting.
    @tparam B Format binding.
    @tparam T Supported source type.
    @tparam W Structural writer type.
    @param source Root value, kept alive and unchanged during the call.
    @param writer Destination accepting the structural operations.
    @return True if every operation succeeded, false at the first refusal.
    @see "Output traversal"
*/
template <class B, class T, class W>
    requires source_for<T, B>
[[nodiscard]] bool write_direct(T const& source, W& writer) {
    return detail::direct_output<B>::write(source, writer);
}

/** A resumable output traversal of one borrowed application value.

    Each successful call submits exactly one operation to the writer: a
    container boundary, a record field key, a map key or a leaf. A failed
    call leaves the traversal where it was, so the caller can stop. Record
    keys follow the writer's precomputed order. Map entries follow source
    iteration, or the writer's comparator when it sorts keys. Only reordering
    needs O(n) borrowed pointers. No step builds a document or a textual intermediate.

    Keep the source and every referenced element alive and unchanged until
    the traversal finishes or is abandoned. Allocation and iterator
    exceptions propagate.

    A writer can accept `begin_record(count, keys)` to see the resolved names
    in declaration order, with static storage duration, before any fields.
    Otherwise the traversal uses `begin_record(count)`. The remaining operations
    `field(key)`, `end_record()`,
    `begin_sequence(size)`, `end_sequence()`, `begin_map(size)`, `end_map()`,
    `map_key(key)` and `leaf(value)` return one result type contextually
    convertible to bool. Optional `record_order()`, `map_key_less(a, b)` and
    `sort_map_keys()` select the order.
    @tparam T Supported source type.
    @tparam B Format binding.
    @see "Output traversal"
*/
template <class T, class B>
    requires source_for<T, B>
class output_traversal {
    T const* source_;
    detail::output_state<T, B> state_{};
    bool started_{};

public:
    /** Bind a stable source.
        @param source Root value, kept alive and unchanged during traversal.
    */
    explicit output_traversal(T const& source) noexcept : source_(std::addressof(source)) {}

    /** Submit the next operation.
        @tparam W Structural writer type.
        @param w Structural writer.
        @return The writer's result for the submitted operation.
    */
    template <class W>
    auto operator()(W& w) {
        return detail::on_success([&] { return state_(*source_, w); }, [&] { started_ = true; });
    }

    /** Whether the root has been delivered completely.
        @return True after the last operation of the root succeeded.
    */
    [[nodiscard]] bool done() const noexcept { return started_ && !state_.active(); }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_OUTPUT_HPP
