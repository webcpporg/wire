// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_WIRE_SINK_HPP
#define WEBCPP_WIRE_SINK_HPP

#include <webcpp/wire/config.hpp>

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/error.hpp>

#include <boost/container/small_vector.hpp>
#include <boost/container/vector.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <type_traits>

namespace webcpp::wire {

/** A synchronous destination that accepts a whole span or reports an error.

    A failed write commits none of the span. The span is borrowed only
    during the call.
    @tparam S Sink type.
*/
template <class S>
concept byte_sink = requires(S& s, byte_view b, boost::system::error_code& ec) { s.write(b, ec); };

/** A sink that can retain a reference to stable payload instead of copying.

    The caller guarantees that a borrowed span stays alive and unchanged
    until the sink has delivered it.
    @tparam S Sink type.
*/
template <class S>
concept borrowing_sink =
    byte_sink<S> &&
    requires(S& s, byte_view b, boost::system::error_code& ec) { s.write_borrowed(b, ec); };

/** A sink that can overwrite bytes it already accepted (length backpatching).
    @tparam S Sink type.
*/
template <class S>
concept seekable_sink =
    byte_sink<S> && requires(S& s, std::size_t at, byte_view b, boost::system::error_code& ec) {
        { s.position() } -> std::convertible_to<std::size_t>;
        s.patch(at, b, ec);
    };

/** Fill caller-owned storage from the beginning. */
class span_sink {
    std::span<std::byte> target_;
    std::size_t written_{};

public:
    /** Bind storage that outlives every write.
        @param target Writable storage.
    */
    explicit span_sink(std::span<std::byte> target) noexcept : target_(target) {}

    /** Remaining writable storage.
        @return The number of bytes that still fit after the accepted prefix.
    */
    [[nodiscard]] std::size_t remaining() const noexcept { return target_.size() - written_; }

    /** Copy a whole span or report insufficient_buffer, leaving the target intact.
        @param input Bytes to append.
        @param ec Set to insufficient_buffer when the rest of the storage is too small.
    */
    void write(byte_view input, boost::system::error_code& ec) noexcept {
        if (input.size() > remaining()) {
            ec = make_error_code(errc::insufficient_buffer);
            return;
        }
        if (!input.empty()) {
            std::memcpy(target_.data() + written_, input.data(), input.size());
        }
        written_ += input.size();
    }

    /** Bytes accepted so far.
        @return The size of the filled prefix.
    */
    [[nodiscard]] std::size_t position() const noexcept { return written_; }

    /** Overwrite accepted bytes at an offset.
        @param at Offset of the first byte to overwrite.
        @param input Replacement bytes, all inside the filled prefix.
        @param ec Set to invalid_state when the range leaves the filled prefix.
    */
    void patch(std::size_t at, byte_view input, boost::system::error_code& ec) noexcept {
        if (at > written_ || input.size() > written_ - at) {
            ec = make_error_code(errc::invalid_state);
            return;
        }
        if (!input.empty()) {
            std::memcpy(target_.data() + at, input.data(), input.size());
        }
    }

    /** The filled prefix.
        @return The bytes written so far, at the start of the target.
    */
    [[nodiscard]] std::span<std::byte> written() const noexcept { return target_.first(written_); }
};

/** Count accepted bytes without reading them. */
class count_sink {
    std::size_t written_{};

public:
    /** Add a span length, reporting output_limit_exceeded on overflow.
        @param input Bytes to count; they are not read.
        @param ec Set to output_limit_exceeded when the count would overflow.
    */
    void write(byte_view input, boost::system::error_code& ec) noexcept {
        if (input.size() > std::numeric_limits<std::size_t>::max() - written_) {
            ec = make_error_code(errc::output_limit_exceeded);
            return;
        }
        written_ += input.size();
    }

    /** Bytes counted so far.
        @return The sum of the accepted span sizes.
    */
    [[nodiscard]] std::size_t position() const noexcept { return written_; }

    /** Patching a count changes nothing. */
    void patch(std::size_t /*at*/, byte_view /*input*/,
               boost::system::error_code& /*ec*/) noexcept {}
};

/** Check a group of writes against a bounded sink without advancing it.

    A span_sink reports insufficient_buffer if the group does not fit.
    A count_sink reports output_limit_exceeded on count overflow. Other
    destinations have no fixed Wire capacity and are left untouched.
    This check cannot guarantee that an external destination will accept
    later writes.
    @tparam Sink A byte sink.
    @param sink Destination whose current position is used.
    @param size Combined byte count of the proposed writes.
    @param ec Set on refusal and left unchanged otherwise.
*/
template <byte_sink Sink>
void check_capacity(Sink const& sink, std::size_t size, boost::system::error_code& ec) noexcept {
    if constexpr (std::same_as<std::remove_cvref_t<Sink>, span_sink>) {
        if (size > sink.remaining()) {
            ec = make_error_code(errc::insufficient_buffer);
        }
    } else if constexpr (std::same_as<std::remove_cvref_t<Sink>, count_sink>) {
        if (size > std::numeric_limits<std::size_t>::max() - sink.position()) {
            ec = make_error_code(errc::output_limit_exceeded);
        }
    }
}

/** Append to a growable container of bytes or characters.
    @tparam Container std::string, std::vector<std::byte> or a compatible type.
*/
template <class Container>
class append_sink {
    Container* out_;

public:
    /** Bind a container kept alive during writing.
        @param out Container that receives the bytes.
    */
    explicit append_sink(Container& out) noexcept : out_(std::addressof(out)) {}

    /** Append a whole span; allocation failures propagate as exceptions.
        @param input Bytes to append.
    */
    void write(byte_view input, boost::system::error_code& /*ec*/) {
        using value_type = Container::value_type;
        auto const* first = reinterpret_cast<value_type const*>(input.data());
        out_->insert(out_->end(), first, first + input.size());
    }

    /** Bytes in the container.
        @return The container's size.
    */
    [[nodiscard]] std::size_t position() const noexcept { return out_->size(); }

    /** Overwrite bytes already appended.
        @param at Offset of the first byte to overwrite.
        @param input Replacement bytes, all inside the container.
        @param ec Set to invalid_state when the range leaves the container.
    */
    void patch(std::size_t at, byte_view input, boost::system::error_code& ec) noexcept {
        if (at > out_->size() || input.size() > out_->size() - at) {
            ec = make_error_code(errc::invalid_state);
            return;
        }
        if (!input.empty()) {
            std::memcpy(std::data(*out_) + at, input.data(), input.size());
        }
    }
};

/** The output of one encoder operation, delivered across caller reads.

    Small writes are copied inline, larger ones into an overflow buffer that
    holds at most one operation, and borrowed writes are referenced. Copying
    resumes at any byte, so a token can be split across reads.
*/
class packet {
    enum class where : unsigned char { inline_bytes, overflow, borrowed };

    struct segment {
        where kind;
        std::size_t offset;
        std::size_t size;
        std::byte const* data;
    };

    static constexpr std::size_t inline_capacity = 64;

    std::array<std::byte, inline_capacity> inline_{};
    std::size_t inline_used_{};
    boost::container::vector<std::byte> overflow_;
    boost::container::small_vector<segment, 4> segments_;
    std::size_t current_{};
    std::size_t consumed_{};
    std::size_t total_{};

    [[nodiscard]] std::byte const* base(segment const& s) const noexcept {
        switch (s.kind) {
            case where::inline_bytes: return inline_.data() + s.offset;
            case where::overflow: return overflow_.data() + s.offset;
            case where::borrowed: return s.data;
        }
        return nullptr;
    }

public:
    /** Copy a span into the packet.
        @param input Bytes to copy; an empty span adds nothing.
    */
    void write(byte_view input, boost::system::error_code& /*ec*/) {
        if (input.empty()) {
            return;
        }
        if (input.size() <= inline_capacity - inline_used_) {
            std::memcpy(inline_.data() + inline_used_, input.data(), input.size());
            segments_.push_back({
                .kind = where::inline_bytes,
                .offset = inline_used_,
                .size = input.size(),
                .data = nullptr,
            });
            inline_used_ += input.size();
        } else {
            auto const at = overflow_.size();
            overflow_.insert(overflow_.end(), input.begin(), input.end());
            segments_.push_back(
                {.kind = where::overflow, .offset = at, .size = input.size(), .data = nullptr});
        }
        total_ += input.size();
    }

    /** Reference stable payload until it is delivered.
        @param input Bytes that stay alive and unchanged until copy_into delivered them.
    */
    void write_borrowed(byte_view input, boost::system::error_code& /*ec*/) {
        if (input.empty()) {
            return;
        }
        segments_.push_back(
            {.kind = where::borrowed, .offset = 0, .size = input.size(), .data = input.data()});
        total_ += input.size();
    }

    /** Whether every accepted byte was delivered.
        @return True when no byte is pending.
    */
    [[nodiscard]] bool empty() const noexcept { return current_ == segments_.size(); }

    /** Total bytes accepted since construction, for size accounting.
        @return The sum of every write since the packet was built.
    */
    [[nodiscard]] std::size_t position() const noexcept { return total_; }

    /** Deliver as many pending bytes as fit, then recycle storage when drained.
        @param out Destination.
        @return Bytes copied.
    */
    std::size_t copy_into(std::span<std::byte> out) noexcept {
        std::size_t copied = 0;
        while (current_ < segments_.size() && copied < out.size()) {
            auto const& s = segments_[current_];
            auto const n = (std::min)(s.size - consumed_, out.size() - copied);
            std::memcpy(out.data() + copied, base(s) + consumed_, n);
            copied += n;
            consumed_ += n;
            if (consumed_ == s.size) {
                ++current_;
                consumed_ = 0;
            }
        }
        if (empty()) {
            recycle();
        }
        return copied;
    }

    /** Drop pending bytes and recycle storage. */
    void recycle() noexcept {
        segments_.clear();
        overflow_.clear();
        inline_used_ = 0;
        current_ = 0;
        consumed_ = 0;
    }
};

/** A sink handle that forwards to a packet, copyable into an encoder. */
struct packet_sink {
    /** The packet owned by the serializer. */
    packet* target;

    /** Copy a span.
        @param input Bytes to copy.
        @param ec Passed to the packet, which reports no error.
    */
    void write(byte_view input, boost::system::error_code& ec) const { target->write(input, ec); }

    /** Borrow stable payload.
        @param input Bytes that stay alive and unchanged until the packet delivered them.
        @param ec Passed to the packet, which reports no error.
    */
    void write_borrowed(byte_view input, boost::system::error_code& ec) const {
        target->write_borrowed(input, ec);
    }

    /** Bytes accepted so far.
        @return The packet's position.
    */
    [[nodiscard]] std::size_t position() const noexcept { return target->position(); }
};

}  // namespace webcpp::wire

#endif  // WEBCPP_WIRE_SINK_HPP
