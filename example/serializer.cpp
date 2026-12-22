// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Build a pull serializer for a toy format with wire::basic_serializer: the
// format supplies an encoder over a packet, a structural writer and a format
// description, and the serializer fills caller buffers of any size.

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/serializer.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::map<std::string, std::string> tags;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace

template <>
inline constexpr std::string_view wire::field_name<&file_entry::size> = "length";

namespace {

struct binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
};

// tag::encoder[]
// The toy format is JSON without escapes. Its encoder writes into the
// serializer's packet: small pieces are copied, string payload is borrowed
// from the source. It holds every piece of state, since the serializer builds
// a new writer for each step.
struct toy_encoder {
    wire::packet_sink sink;
    std::size_t depth{};
    bool comma{};
    bool started{};

    // The root is complete.
    [[nodiscard]] bool done() const { return started && depth == 0; }

    [[nodiscard]] bool copy(std::string_view s) const {
        error_code ec;
        sink.write(wire::as_bytes(s), ec);
        return !ec;
    }

    [[nodiscard]] bool borrow(std::string_view s) const {
        error_code ec;
        sink.write_borrowed(wire::as_bytes(s), ec);
        return !ec;
    }

    // Write a separator before every item of a container but its first.
    bool separate() {
        bool const ok = !comma || copy(",");
        comma = false;
        return ok;
    }

    bool open(std::string_view bracket) {
        started = true;
        ++depth;
        return separate() && copy(bracket);
    }

    bool close(std::string_view bracket) {
        --depth;
        comma = true;
        return copy(bracket);
    }

    bool key(std::string_view k) { return separate() && copy("\"") && borrow(k) && copy("\":"); }

    bool string(std::string_view s) {
        started = true;
        bool const ok = separate() && copy("\"") && borrow(s) && copy("\"");
        comma = true;
        return ok;
    }

    bool number(std::uint64_t n) {
        started = true;
        bool const ok = separate() && copy(std::to_string(n));
        comma = true;
        return ok;
    }
};

// end::encoder[]

// tag::writer[]
// The structural writer of wire::output_traversal, over the encoder.
struct toy_writer {
    toy_encoder& e;

    [[nodiscard]] bool begin_record(std::size_t /*count*/) const { return e.open("{"); }

    [[nodiscard]] bool field(std::string_view k) const { return e.key(k); }

    [[nodiscard]] bool end_record() const { return e.close("}"); }

    [[nodiscard]] bool begin_sequence(std::optional<std::size_t> /*size*/) const {
        return e.open("[");
    }

    [[nodiscard]] bool end_sequence() const { return e.close("]"); }

    [[nodiscard]] bool begin_map(std::optional<std::size_t> /*size*/) const { return e.open("{"); }

    [[nodiscard]] bool map_key(std::string const& k) const { return e.key(k); }

    [[nodiscard]] bool end_map() const { return e.close("}"); }

    [[nodiscard]] bool leaf(std::string const& s) const { return e.string(s); }

    [[nodiscard]] bool leaf(std::uint64_t n) const { return e.number(n); }
};

// end::writer[]

// tag::format[]
// The format description: what basic_serializer needs from the format.
struct toy_format {
    using binding = ::binding;

    struct options_type {};

    using pull_encoder = toy_encoder;

    static toy_encoder make_encoder(wire::packet& p, options_type /*options*/) {
        return {.sink = {.target = &p}};
    }

    template <class E>
    using writer = toy_writer;

    // The error code of a failed writer result.
    static error_code error_of(bool /*result*/) { return wire::errc::invalid_state; }
};

using toy_serializer = wire::basic_serializer<toy_format>;
// end::format[]

}  // namespace

int main() {
    // tag::read[]
    manifest const value{
        .files = {{.name = "demo", .size = 42}},
        .tags = {{"kind", "archive"}},
    };
    toy_serializer serializer;
    serializer.reset(&value);
    std::array<char, 7> buffer{};
    error_code ec;
    std::string whole;
    while (!serializer.done()) {
        // Each read fills the buffer with produced bytes only; a token may be split.
        auto const part = serializer.read(buffer.data(), buffer.size(), ec);
        if (ec) {
            break;
        }
        std::cout << "read " << part.size() << ": " << part << '\n';
        whole += part;
    }
    std::cout << "whole: " << whole << '\n';
    // end::read[]

    // tag::reuse[]
    // After completion a read returns nothing; reset binds another source.
    std::cout << "after done: " << serializer.read(buffer.data(), buffer.size(), ec).size()
              << " bytes, " << (ec ? ec.message() : "ok") << '\n';
    file_entry const entry{.name = "x", .size = 1};
    serializer.reset(&entry);
    std::array<char, 64> large{};
    std::cout << "reused: " << serializer.read(large.data(), large.size(), ec) << '\n';
    serializer.reset(&entry);
    serializer.read(buffer.data(), 0, ec);
    std::cout << "zero capacity: " << ec.message() << '\n';
    // end::reuse[]
}
