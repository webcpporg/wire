// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_SERIALIZER_HPP
#define WEBCPP_WIRE_SERIALIZER_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/destination.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/output.hpp>
#include <webcpp/wire/schema.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/compat/move_only_function.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace webcpp::wire {

/** The pieces a format supplies to the shared pull serializer.

    - `binding`: the format binding.
    - optional `template <class T> static constexpr bool source`: an
      additional restriction on the root type accepted by reset.
    - `options_type`: output options.
    - `pull_encoder`: the format's encoder over a packet.
    - `make_encoder(packet&, options_type)`: build that encoder.
    - `template <class E> writer`: the Wire structural writer over an encoder.
    - `error_of(result)`: the error code of a failed writer result.
    - optional `plan(source, encoder, ec)`: a checked sizing pass for formats
      whose lengths precede their content, run before the first byte.
    The encoder exposes `done()`, true once the root is complete. It is move
    constructible, since `make_encoder` returns it by value, and it holds
    whatever the plan records (the lengths a length-first format writes
    later): the serializer keeps no other per-format state.
    @tparam F Format description.
    @see "The pull serializer"
*/
template <class F>
concept pull_format = requires {
    typename F::binding;
    typename F::options_type;
    typename F::pull_encoder;
};

/** Incrementally write one borrowed application value into caller buffers.

    `reset(&source)` binds a stable source and restarts output without
    writing it. `read` fills a caller buffer with produced bytes only, may
    split a token across reads, and progresses with any nonempty buffer. The
    serializer never renders the whole document into hidden storage: it
    holds one encoder operation at a time, borrowing payload where the
    encoder lends it. A failure persists until reset and invalidates every
    byte produced so far. Keep the source alive and unchanged until done()
    or reset. Operations are synchronous and not reentrant.
    @tparam F Format description satisfying pull_format.
*/
template <pull_format F>
class basic_serializer {
    using code = boost::system::error_code;
    using encoder_type = F::pull_encoder;
    using operation = boost::compat::move_only_function<code(encoder_type&)>;

    std::unique_ptr<packet> packet_ = std::make_unique<packet>();
    std::optional<encoder_type> encoder_;
    operation step_;
    operation plan_;
    code failure_;
    bool done_{};

    // Planning and writing can both leave partial state in the encoder.
    // Unbind both operations before propagating an exception.
    code invoke(operation& action, encoder_type& e) {
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
        try {
#endif
            return action(e);
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
        } catch (...) {
            failure_ = failure<typename F::binding>(errc::invalid_state);
            step_ = nullptr;
            plan_ = nullptr;
            std::rethrow_exception(std::current_exception());
        }
#endif
    }

public:
    /** An unbound serializer. */
    basic_serializer() = default;

    /** Not copyable: the encoder writes into a packet the serializer owns. */
    basic_serializer(basic_serializer const&) = delete;

    /** Not copy assignable: the encoder writes into a packet the serializer owns. */
    basic_serializer& operator=(basic_serializer const&) = delete;

    /** Bind a stable source and abandon any previous output; nothing is written.

        A null pointer unbinds. If building the traversal throws, the previous
        binding is unchanged.
        @tparam T Source type accepted by the binding and, when present,
        the format's `source<T>` predicate.
        @param source Value kept alive and unchanged until completion or reset.
        @param options Output options of the format.
    */
    template <class T>
        requires source_for<T, typename F::binding> &&
                 (!requires { F::template source<T>; } || F::template source<T>)
    void reset(T const* source, F::options_type options = {}) {
        operation step;
        operation plan;
        if (source) {
            step = [t = output_traversal<T, typename F::binding>(*source)](
                       encoder_type& e) mutable -> code {
                typename F::template writer<encoder_type> w{e};
                auto const r = t(w);
                return r ? code{} : F::error_of(r);
            };
            if constexpr (requires(encoder_type& e, code& ec) { F::plan(*source, e, ec); }) {
                plan = [source](encoder_type& e) -> code {
                    code ec;
                    F::plan(*source, e, ec);
                    return ec;
                };
            }
        }
        packet_->recycle();
        encoder_.emplace(F::make_encoder(*packet_, options));
        step_ = std::move(step);
        plan_ = std::move(plan);
        failure_.clear();
        done_ = false;
    }

    /** Whether the bound root has been delivered completely.
        @return True after the final byte, until the next reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Produce bytes into a buffer.

        Zero capacity while output is pending reports insufficient_buffer
        without progress. After completion, reads succeed and return an
        empty span. If planning or writing raises an exception, it propagates
        and subsequent reads report the binding's invalid_state until reset.
        @param buffer Writable storage disjoint from the source.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix of the buffer.
    */
    std::span<std::byte> read(std::span<std::byte> buffer, code& ec) {
        ec = failure_;
        if (ec || done_) {
            return {};
        }
        // A bound step always has its encoder: reset builds the encoder before the step.
        if (!step_ || !encoder_) {
            ec = failure<typename F::binding>(errc::invalid_state);
            return {};
        }
        if (buffer.empty()) {
            ec = failure<typename F::binding>(errc::insufficient_buffer);
            return {};
        }
        auto& encoder = *encoder_;
        if (plan_) {
            failure_ = invoke(plan_, encoder);
            plan_ = nullptr;
            ec = failure_;
            if (ec) {
                return {};
            }
        }
        std::size_t count = 0;
        while (count < buffer.size()) {
            if (packet_->empty()) {
                if (encoder.done()) {
                    done_ = true;
                    step_ = nullptr;
                    break;
                }
                failure_ = invoke(step_, encoder);
                if (failure_) {
                    ec = failure_;
                    step_ = nullptr;
                    return {};
                }
                continue;
            }
            count += packet_->copy_into(buffer.subspan(count));
        }
        if (!done_ && packet_->empty() && encoder.done()) {
            done_ = true;
            step_ = nullptr;
        }
        return buffer.first(count);
    }

    /** Produce characters into a buffer.
        @param data Writable storage.
        @param n Capacity.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix.
    */
    std::string_view read(char* data, std::size_t n, code& ec) {
        auto const out =
            read(std::as_writable_bytes(std::span<char>(data, data != nullptr ? n : 0)), ec);
        if (data == nullptr && n != 0 && !ec) {
            ec = failure<typename F::binding>(errc::invalid_state);
        }
        return {data, out.size()};
    }

    /** Produce characters into an array.
        @tparam N Capacity of the array.
        @param buf Writable array.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload exists to take a caller's array
    std::string_view read(char (&buf)[N], code& ec) {
        return read(buf, N, ec);
    }

#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
    /** Produce characters, throwing on failure.

        A failure throws `boost::system::system_error` holding the sticky
        error code, through Boost.System's `throw_exception_from_error`.
        @param data Writable storage.
        @param n Capacity.
        @return The filled prefix, empty after completion.
    */
    std::string_view read(char* data, std::size_t n) {
        code ec;
        auto const chunk = read(data, n, ec);
        if (ec) {
            boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
        }
        return chunk;
    }

    /** Produce characters into an array, throwing on failure.

        A failure throws `boost::system::system_error` holding the sticky
        error code.
        @tparam N Capacity of the array.
        @param buf Writable array.
        @return The filled prefix, empty after completion.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload exists to take a caller's array
    std::string_view read(char (&buf)[N]) {
        return read(buf, N);
    }
#endif
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_SERIALIZER_HPP
