// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The application schema of the cross-format conformance suite, described
// once: a file entry whose member `size` is written "length" by every format
// through webcpp::wire::field_name, and a manifest nesting a sequence of
// entries and an unordered map of tags. Also byte helpers shared by the
// programs. This header depends on Wire only, never on a format.

#ifndef WEBCPP_WIRE_TEST_CONFORMANCE_MODEL_HPP
#define WEBCPP_WIRE_TEST_CONFORMANCE_MODEL_HPP

#include <ranges>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/names.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace conformance {

/** One file of a manifest. */
struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

/** Entries in order and tags without order. */
struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace conformance

// The one rename every format applies: no format declares its own override here.
template <>
inline constexpr std::string_view webcpp::wire::field_name<&conformance::file_entry::size> =
    "length";

namespace conformance {

/** Owned encoded bytes. */
using bytes = std::vector<std::byte>;

/** The entry of every fixture. */
inline file_entry demo_entry() {
    return {.name = "demo", .size = 42};
}

/** The manifest of every fixture: one tag, so its bytes never depend on iteration. */
inline manifest demo_manifest() {
    return {
        .files = {{.name = "demo", .size = 42}, {.name = "x", .size = 7}},
        .tags = {{"k", "v"}},
    };
}

/** Three tags whose sorted order differs from any insertion order used below. */
inline constexpr std::array<std::pair<std::string_view, std::string_view>, 3> three_tags{
    {
        {"zz", "1"},
        {"b", "2"},
        {"a", "3"},
    },
};

/** Two maps with the same three tags built in opposite orders and bucket counts.

    Their iteration orders may differ; a format that sorts map keys must
    write both identically.
    @return The two maps.
*/
inline std::pair<std::unordered_map<std::string, std::string>,
                 std::unordered_map<std::string, std::string>>
same_tags_two_ways() {
    std::unordered_map<std::string, std::string> forward;
    std::unordered_map<std::string, std::string> backward;
    backward.rehash(97);
    for (auto const& [k, v] : three_tags) {
        forward.emplace(k, v);
    }
    for (const auto& three_tag : std::views::reverse(three_tags)) {
        backward.emplace(three_tag.first, three_tag.second);
    }
    return {std::move(forward), std::move(backward)};
}

/** Bytes from space-separated pairs of lower-case hexadecimal digits.
    @param text Pairs such as "a2 64".
    @return The bytes.
*/
inline bytes hex(std::string_view text) {
    auto const digit = [](char c) -> unsigned {
        return c >= '0' && c <= '9' ? static_cast<unsigned>(c - '0')
                                    : static_cast<unsigned>(c - 'a' + 10);
    };
    bytes out;
    for (std::size_t i = 0; i + 1 < text.size();) {
        if (text[i] == ' ') {
            ++i;
            continue;
        }
        out.push_back(static_cast<std::byte>((digit(text[i]) << 4U) | digit(text[i + 1])));
        i += 2;
    }
    return out;
}

/** Copy any contiguous range of octets or characters into owned bytes.
    @param r Range of std::byte, char or unsigned 8-bit integers.
    @return The same octets.
*/
template <class R>
bytes to_bytes(R const& r) {
    bytes out;
    for (auto const c : r) {
        out.push_back(static_cast<std::byte>(c));
    }
    return out;
}

/** Lower-case hexadecimal pairs separated by spaces, for readable failures.
    @param r Range of octets or characters.
    @return The spelling, as hex() reads it.
*/
template <class R>
std::string hex_of(R const& r) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (auto const c : r) {
        auto const b = static_cast<unsigned>(static_cast<std::uint8_t>(c));
        if (!out.empty()) {
            out += ' ';
        }
        out += digits[b >> 4U];
        out += digits[b & 0xfU];
    }
    return out;
}

/** Drain a pull serializer one byte per read.

    Every read before completion must yield exactly one byte; a read that
    yields none before done() is a failure of the contract.
    @tparam S A bound serializer with `read(char*, std::size_t, error_code&)` and `done()`.
    @param s Serializer bound with reset.
    @param ec Cleared on success, else the first failure.
    @param reads Set to the number of nonempty reads.
    @return The concatenated output.
*/
template <class S>
bytes one_byte_reads(S& s, boost::system::error_code& ec, std::size_t& reads) {
    bytes out;
    reads = 0;
    ec.clear();
    while (!s.done()) {
        char c{};
        auto const chunk = s.read(&c, 1, ec);
        if (ec) {
            return out;
        }
        if (chunk.size() != 1) {
            if (s.done()) {
                break;
            }
            ec = webcpp::wire::make_error_code(webcpp::wire::errc::invalid_state);
            return out;
        }
        out.push_back(static_cast<std::byte>(chunk[0]));
        ++reads;
    }
    return out;
}

}  // namespace conformance

#endif  // WEBCPP_WIRE_TEST_CONFORMANCE_MODEL_HPP
