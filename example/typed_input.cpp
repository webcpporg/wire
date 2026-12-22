// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Fill application values directly from events, without an index: a nested
// manifest whose strings arrive in fragments, then the errors of exact
// integer conversion and of a closed record.

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/project.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ios>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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

// A cursor over recorded events, primed at construction. A format's cursor reads bytes instead.
class recorded {
    std::vector<wire::event> events_;
    std::size_t at_{};

public:
    explicit recorded(std::vector<wire::event> events) : events_(std::move(events)) {}

    [[nodiscard]] bool done() const { return at_ == events_.size(); }

    [[nodiscard]] wire::event current() const { return events_[at_]; }

    void next(error_code& /*ec*/) { ++at_; }
};

wire::event container(wire::event_kind kind) {
    wire::event e{};
    e.kind = kind;
    return e;
}

// tag::fragments[]
// A text event split in two: the first fragment is partial, the second completes it.
std::pair<wire::event, wire::event> fragments(std::string_view text, std::size_t at) {
    auto first = wire::make_text(text.substr(0, at));
    auto const second = wire::make_text(text.substr(at));
    first.partial = true;
    return {first, second};
}

// end::fragments[]

// The events of {"files": [{"name": "demo", "length": 42}], "tags": {"kind": "archive"}},
// with the key "files" and the value "archive" in two fragments each.
std::vector<wire::event> manifest_events() {
    using enum wire::event_kind;
    auto const [files_1, files_2] = fragments("files", 2);
    auto const [archive_1, archive_2] = fragments("archive", 4);
    return {
        container(begin_map),
        files_1,
        files_2,
        container(begin_array),
        container(begin_map),
        wire::make_text("name"),
        wire::make_text("demo"),
        wire::make_text("length"),
        wire::make_unsigned(42),
        container(end_map),
        container(end_array),
        wire::make_text("tags"),
        container(begin_map),
        wire::make_text("kind"),
        archive_1,
        archive_2,
        container(end_map),
        container(end_map),
    };
}

// The events of one file entry whose length is the given event, plus a trailing key.
std::vector<wire::event> entry_events(wire::event length, bool extra_key) {
    using enum wire::event_kind;
    std::vector<wire::event> events{
        container(begin_map),
        wire::make_text("name"),
        wire::make_text("x"),
        wire::make_text("length"),
        length,
    };
    if (extra_key) {
        events.push_back(wire::make_text("mode"));
        events.push_back(wire::make_text("rw"));
    }
    events.push_back(container(end_map));
    return events;
}

// tag::entry[]
// Read one file entry and print the outcome; a record is assigned only when complete.
void read_entry(char const* label, std::vector<wire::event> events,
                wire::project_options options = {}) {
    recorded input(std::move(events));
    file_entry entry{.name = "kept", .size = 7};
    wire::typed_reader<file_entry, binding> reader(entry, options);
    error_code ec;
    wire::drive(input, reader, ec);
    std::cout << label << ": " << (ec ? ec.message() : "ok") << ", entry " << entry.name << ' '
              << entry.size << '\n';
}

// end::entry[]

}  // namespace

int main() {
    // tag::read[]
    recorded input(manifest_events());
    manifest out;
    wire::typed_reader<manifest, binding> reader(out);
    error_code ec;
    // The reader returns flow::stop once the root completes, so drive reports stopped.
    auto const status = wire::drive(input, reader, ec);
    std::cout << std::boolalpha << "manifest: " << (ec ? ec.message() : "ok") << ", done "
              << reader.done() << ", stopped " << (status == wire::drive_status::stopped)
              << ", file " << out.files.at(0).name << ' ' << out.files.at(0).size << ", tag kind "
              << out.tags.at("kind") << '\n';
    // end::read[]

    // tag::errors[]
    wire::event const negative = wire::make_integer(-1);
    wire::event huge{};
    huge.kind = wire::event_kind::decimal;
    huge.data = wire::as_bytes("18446744073709551616");  // 2^64, spelled in decimal
    read_entry("negative length", entry_events(negative, false));
    read_entry("2^64 length", entry_events(huge, false));
    read_entry("text length", entry_events(wire::make_text("42"), false));
    read_entry("unknown key", entry_events(wire::make_unsigned(1), true));
    read_entry("ignored", entry_events(wire::make_unsigned(1), true),
               {.unknown = wire::unknown_keys::ignore});
    // end::errors[]
}
