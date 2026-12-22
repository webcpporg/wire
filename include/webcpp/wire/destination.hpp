// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_DESTINATION_HPP
#define WEBCPP_WIRE_DESTINATION_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <memory>
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
#include <memory_resource>
#endif
#include <optional>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::wire {

/** Translate a shared condition into the error domain of a binding.

    A binding that declares `static error_code error(errc)` keeps the codes
    its format already documents. Otherwise the webcpp.wire code is used.
    @tparam B Format binding.
    @param code Shared condition.
    @return The code to report.
*/
template <class B>
[[nodiscard]] boost::system::error_code failure(errc code) {
    if constexpr (requires {
                      { B::error(code) } -> std::convertible_to<boost::system::error_code>;
                  }) {
        return B::error(code);
    } else {
        return make_error_code(code);
    }
}

/** Prepare a root collection for input.

    A sequence or map is cleared when the document starts; records and
    scalars are left alone, since they are staged. Entries are committed one
    at a time, so a failure can leave a prefix of complete entries. Use
    staging and swap, or a transaction, when atomicity matters.
    @tparam B Format binding that classifies leaves, sequences and maps.
    @tparam T Destination type.
    @param out Destination owned by the application.
*/
template <class B, class T>
void start(T& out) {
    if constexpr (sequence_for<T, B> || map_for<T, B>) {
        out.clear();
    }
}

namespace detail {

/** An element that can start empty with the destination's allocator. */
template <class V, class A>
concept allocator_input =
    std::uses_allocator_v<V, A> && (std::constructible_from<V, std::allocator_arg_t, A const&> ||
                                    std::constructible_from<V, A const&>);

/** Construct an allocator-aware element using its selected protocol.
    @tparam V Element type.
    @tparam A Allocator selected by the destination.
    @param pending Storage for the element.
    @param allocator Destination allocator.
    @return The newly constructed element.
*/
template <class V, class A>
V& emplace_element(std::optional<V>& pending, A const& allocator) {
    return std::apply([&](auto const&... args) -> V& { return pending.emplace(args...); },
                      std::uses_allocator_construction_args<V>(allocator));
}

#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
/** Keep a refused iterator proxy in the caller's allocation error path.
    @tparam E Value type of the pending vector.
    @tparam U Value type of the destination allocator.
    @param pending Storage for the vector.
    @param allocator Destination allocator.
    @return The newly constructed vector.
*/
template <class E, class U>
std::pmr::vector<E>& emplace_element(std::optional<std::pmr::vector<E>>& pending,
                                     std::pmr::polymorphic_allocator<U> const& allocator) {
    // The allocator-only constructor allocates a proxy inside noexcept.
    // Probe first, then use the zero-count constructor when available so
    // the actual proxy allocation can also report a refusal.
    using proxy = std::_Container_proxy;
    auto* const resource = allocator.resource();
    auto* const block = resource->allocate(sizeof(proxy), alignof(proxy));
    resource->deallocate(block, sizeof(proxy), alignof(proxy));
    // A zero count still instantiates allocator-aware element construction.
    using cell_allocator = std::pmr::polymorphic_allocator<E>;
    if constexpr (std::default_initializable<E> && (!std::uses_allocator_v<E, cell_allocator> ||
                                                    allocator_input<E, cell_allocator>)) {
        return pending.emplace(std::size_t{}, allocator);
    } else {
        return pending.emplace(allocator);
    }
}
#endif

}  // namespace detail

/** Construct a pending key, value or sequence element in its destination's allocator.

    Use standard allocator-aware construction when the container supplies
    a compatible allocator. A checked sink without an allocator stages a
    default-constructed element.
    @tparam V Type of the pending element.
    @tparam T Destination container.
    @param pending Private storage until the element is complete.
    @param out Container that will receive the element.
    @return The newly constructed element.
*/
template <class V, class T>
V& stage_element(std::optional<V>& pending, T const& out) {
    if constexpr (requires {
                      requires detail::allocator_input<V, decltype(out.get_allocator())>;
                  }) {
        auto const allocator = out.get_allocator();
        return detail::emplace_element(pending, allocator);
    } else {
        return pending.emplace();
    }
}

/** Insert a complete map entry and report a refused insertion.

    A unique index that already holds an equivalent key refuses the entry.
    The refusal is an error even when the encoded keys differ, because the
    container's equivalence can be coarser than the wire's.
    @tparam B Format binding that selects the error domain.
    @tparam T Destination map type.
    @param out Destination map.
    @param key Decoded key.
    @param value Complete mapped value.
    @param ec Set to the sink_rejected condition on refusal.
    @return True if the entry was inserted.
*/
template <class B, fillable_map T>
bool insert_entry(T& out, typename T::key_type&& key, typename T::mapped_type&& value,
                  boost::system::error_code& ec) {
    if (out.emplace(std::move(key), std::move(value)).second) {
        return true;
    }
    ec = failure<B>(errc::sink_rejected);
    return false;
}

/** Store a complete value: assign a scalar or record, or append to a sequence.

    Some bounded sequences overwrite an element instead of growing. A full
    container, a false or failed insertion response, or an unchanged size is
    reported as sink_rejected, never as success.
    @tparam B Format binding that selects the error domain.
    @tparam T Destination type.
    @tparam V Type of the complete value, assignable to T or appendable to it.
    @param out Destination.
    @param v Complete value.
    @param ec Set on refusal.
    @return True on success.
*/
template <class B, class T, class V>
bool commit(T& out, V&& v, boost::system::error_code& ec) {
    if constexpr (!sequence_for<T, B>) {
        out = std::forward<V>(v);
        return true;
    } else {
        if constexpr (requires {
                          { out.full() } -> std::same_as<bool>;
                      }) {
            if (out.full()) {
                ec = failure<B>(errc::sink_rejected);
                return false;
            }
        }
        auto const append = [&] -> bool {
            using response = decltype(out.push_back(std::forward<V>(v)));
            if constexpr (std::is_void_v<response>) {
                out.push_back(std::forward<V>(v));
                return true;
            } else if constexpr (std::same_as<response, bool>) {
                return out.push_back(std::forward<V>(v));
            } else {
                return static_cast<bool>(out.push_back(std::forward<V>(v)).second);
            }
        };
        if constexpr (std::ranges::sized_range<T const>) {
            auto const before = std::ranges::size(std::as_const(out));
            if (append() && std::ranges::size(std::as_const(out)) > before) {
                return true;
            }
        } else if (append()) {
            return true;
        }
        ec = failure<B>(errc::sink_rejected);
        return false;
    }
}

/** Receive a sequence one element at a time.

    Each element of a checked sink is private until its insertion succeeds.
    In direct mode a standard vector can reuse existing elements, including
    their nested storage. Its unused suffix is removed on successful close.
    A failed direct read can leave a partially written element and old suffix.
    @tparam T Destination sequence.
    @tparam B Binding that selects insertion errors.
    @tparam Reuse Allow writes to existing vector elements.
*/
template <class T, class B, bool Reuse>
class sequence_input {
    using element = std::ranges::range_value_t<T const>;
    std::optional<element> staged_;

public:
    /** Discard any interrupted element and clear the sequence for a new value.
        @param out Destination receiving complete elements.
    */
    void begin(T& out) {
        staged_.reset();
        out.clear();
    }

    /** Check the staged element.
        @return True while an element still needs input.
    */
    [[nodiscard]] bool active() const noexcept { return staged_.has_value(); }

    /** Start or resume the next element.
        @param out Sequence supplying the allocator when available.
        @return The staged value, valid until publication.
    */
    element& current(T& out) {
        if (!staged_) {
            return wire::stage_element(staged_, out);
        }
        return *staged_;
    }

    /** Publish the completed element.
        @param out Sequence receiving the element.
        @param ec Set on a refused insertion or an invalid state.
        @return True if the sequence accepted the element.
    */
    bool publish(T& out, boost::system::error_code& ec) {
        if (!staged_) {
            ec = failure<B>(errc::invalid_state);
            return false;
        }
        bool const inserted = wire::commit<B>(out, std::move(*staged_), ec);
        staged_.reset();
        return inserted;
    }

    /** End the sequence after the last completed element. */
    static void finish(T& /*out*/) noexcept {}
};

/** Read directly into a vector with addressable elements and a caller-selected allocator.
    @tparam V Element type.
    @tparam A Allocator used for growth.
    @tparam B Format binding.
*/
template <class V, class A, class B>
    requires(!std::same_as<V, bool>)
class sequence_input<std::vector<V, A>, B, true> {
    using sequence = std::vector<V, A>;
    std::size_t count_{};
    bool active_{};
    std::optional<V> pending_;

public:
    /** Retain existing elements until their replacements have been read. */
    void begin(sequence& /*out*/) noexcept {
        count_ = 0;
        active_ = false;
        pending_.reset();
    }

    /** Check the current slot.
        @return True while the reader is partway through an element.
    */
    [[nodiscard]] bool active() const noexcept { return active_; }

    /** Reuse the current slot or stage a new element with the same allocator.

        A rejected first element must not grow the vector.
        @param out Vector supplying storage and the allocator.
        @return The retained slot or a staged element, valid until publication.
    */
    V& current(sequence& out) {
        if (count_ < out.size()) {
            active_ = true;
            return out[count_];
        }
        auto& element = pending_ ? *pending_ : wire::stage_element(pending_, out);
        active_ = true;
        return element;
    }

    /** Grow the sequence only when the new element is complete.
        @param out Vector receiving the element.
        @param ec Set on an inactive slot or a refused insertion.
        @return True after updating or appending the element.
    */
    bool publish(sequence& out, boost::system::error_code& ec) {
        if (!active_) {
            ec = failure<B>(errc::invalid_state);
            return false;
        }
        if (pending_) {
            if (!wire::commit<B>(out, std::move(*pending_), ec)) {
                return false;
            }
            pending_.reset();
        }
        ++count_;
        active_ = false;
        return true;
    }

    /** Remove stale elements without releasing reserved capacity.
        @param out Successfully decoded vector.
    */
    void finish(sequence& out) const {
        while (out.size() > count_) {
            out.pop_back();
        }
    }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_DESTINATION_HPP
