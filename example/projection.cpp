// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Project a view into application values through a projection binding: a
// nested manifest, the errors of a closed record, the policy that ignores
// unknown keys, and a destination that refuses an element.

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/project.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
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

// tag::view[]
// A toy view: a tree of decoded nodes. A format's view indexes its encoded input instead.
// NOLINTNEXTLINE(misc-no-recursion): a tree that owns its children copies them recursively
struct node {
    enum class kind : std::uint8_t { text, number, array, object };
    kind type{};
    std::string text{};
    std::uint64_t number{};
    std::vector<std::string> keys{};  // the keys of an object, one per item
    std::vector<node> items{};        // the elements of an array or the values of an object
};

// end::view[]

node text(std::string value) {
    return {.type = node::kind::text, .text = std::move(value)};
}

node number(std::uint64_t value) {
    return {.type = node::kind::number, .number = value};
}

node array(std::vector<node> items) {
    return {.type = node::kind::array, .items = std::move(items)};
}

node object(std::vector<std::pair<std::string, node>> entries) {
    node out{.type = node::kind::object};
    for (auto& [key, value] : entries) {
        out.keys.push_back(std::move(key));
        out.items.push_back(std::move(value));
    }
    return out;
}

// tag::binding[]
// A projection binding: the leaves and keys of the format, and how its view is navigated.
struct tree_binding {
    template <class T>
    static constexpr bool leaf = std::same_as<T, std::string> || std::same_as<T, std::uint64_t>;
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;

    // Visit the elements of an array until f returns false.
    template <class F>
    static void each_element(node const& v, F&& f, error_code& ec) {
        if (v.type != node::kind::array) {
            ec = wire::errc::type_mismatch;
            return;
        }
        for (node const& item : v.items) {
            if (!f(item)) {
                return;
            }
        }
    }

    // Visit the entries of an object until f returns false. A key is whatever
    // record_key and read_key accept: here the key's string.
    template <class F>
    static void each_entry(node const& v, F&& f, error_code& ec) {
        if (v.type != node::kind::object) {
            ec = wire::errc::type_mismatch;
            return;
        }
        for (std::size_t i = 0; i < v.keys.size(); ++i) {
            if (!f(v.keys[i], v.items[i])) {
                return;
            }
        }
    }

    // The text of a record key; nullopt would report a key that is not text.
    static std::optional<std::string_view> record_key(std::string const& key) { return key; }

    // Convert the key of a dynamic map.
    static void read_key(std::string const& key, std::string& out, error_code& /*ec*/) {
        out = key;
    }

    // Convert a leaf, reporting a kind the destination cannot hold.
    static void read_leaf(node const& v, std::string& out, error_code& ec) {
        if (v.type != node::kind::text) {
            ec = wire::errc::type_mismatch;
            return;
        }
        out = v.text;
    }

    static void read_leaf(node const& v, std::uint64_t& out, error_code& ec) {
        if (v.type != node::kind::number) {
            ec = wire::errc::type_mismatch;
            return;
        }
        out = v.number;
    }
};

// end::binding[]

// tag::unique[]
// A sequence destination that refuses a repeated element, as a unique index does.
class unique_names {
    std::vector<std::string> items_;

public:
    [[nodiscard]] auto begin() const { return items_.begin(); }

    [[nodiscard]] auto end() const { return items_.end(); }

    void clear() { items_.clear(); }

    // Report the insertion: false is a refusal, which projection turns into an error.
    bool push_back(std::string name) {
        if (std::ranges::find(items_, name) != items_.end()) {
            return false;
        }
        items_.push_back(std::move(name));
        return true;
    }
};

// end::unique[]

void print(char const* label, file_entry const& entry, error_code const& ec) {
    std::cout << label << ": " << (ec ? ec.message() : "ok") << ", entry " << entry.name << ' '
              << entry.size << '\n';
}

}  // namespace

int main() {
    // tag::project[]
    node const input = object({
        {"files", array({object({{"name", text("demo")}, {"length", number(42)}})})},
        {"tags", object({{"kind", text("archive")}})},
    });
    manifest out;
    error_code ec;
    wire::project<tree_binding>(input, out, ec);
    std::cout << "manifest: " << (ec ? ec.message() : "ok") << ", " << out.files.size() << " file "
              << out.files[0].name << ' ' << out.files[0].size << ", tag kind " << out.tags["kind"]
              << '\n';
    // end::project[]

    // tag::closed[]
    file_entry entry{.name = "kept", .size = 7};
    node const extra = object({{"name", text("x")}, {"length", number(1)}, {"mode", text("rw")}});
    wire::project<tree_binding>(extra, entry, ec);
    print("unknown key", entry, ec);
    wire::project<tree_binding>(extra, entry, ec, {.unknown = wire::unknown_keys::ignore});
    print("ignored", entry, ec);
    wire::project<tree_binding>(object({{"name", text("y")}}), entry, ec);
    print("missing key", entry, ec);
    wire::project<tree_binding>(object({{"name", number(3)}, {"length", number(1)}}), entry, ec);
    print("wrong kind", entry, ec);
    // end::closed[]

    // tag::refused[]
    unique_names names;
    wire::project<tree_binding>(array({text("a"), text("b"), text("a")}), names, ec);
    std::cout << "unique names: " << ec.message() << ", kept";
    for (std::string const& name : names) {
        std::cout << ' ' << name;
    }
    std::cout << '\n';
    // end::refused[]
}
