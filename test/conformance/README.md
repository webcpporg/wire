# Cross-format conformance of Wire

One application schema, described once in `model.hpp`, goes through every
format. `file_entry` has `name` and `size`; `size` is written `length` by every
format through `webcpp::wire::field_name`. `manifest` nests a
`std::vector<file_entry>` and a `std::unordered_map<std::string, std::string>`.
Expected bytes are written by hand in each program, never produced by the
library under test. `model.hpp` depends on Wire only.

Every program is registered in `Jamfile` with the webcpp rules and runs on every
declared target in both exception modes. Each names the format targets it uses,
and the complete conversions use the optional Codecs adapters.

## One program per format

Each proves, for its format: the exact bytes of the complete output of the entry
and of the manifest; recovery through direct typed parsing, through views with
projection and through the cursor driving `wire::typed_reader`; the same typed
data from events and from views; the pull serializer read one byte at a time
equal to the complete output; the format's key order; and the format's own error
codes for a missing, an unknown and a repeated key and for integer overflow, the
same in every typed path unless the table says otherwise.

| Program | Format specifics |
|---|---|
| `bencode.cpp` | `d6:lengthi42e4:name4:demoe`: keys sorted as unsigned bytes of the renamed names, whatever the map iteration. A missing or unknown key is `conversion_failed`; a repeated key is malformed Bencode, `duplicate_dictionary_key` from the views and the cursor, `conversion_failed` from the direct parser, which leaves key order to the record. |
| `cbor.cpp` | Core deterministic, length-first and general profiles; typed parsing through `webcpp::codecs::decode_into`. Mixed integer keys 24 and -1: `a2 18 18 01 20 02` (core) and `a2 20 02 18 18 01` (length-first). Missing and unknown keys keep the `webcpp.wire` codes (CBOR has none); a repeated key is `duplicate_key`, overflow `number_out_of_range`. |
| `message_pack.cpp` | General profile (declaration order, map iteration) and deterministic profile (keys in the order of their minimal encodings). |
| `bson.cpp` | An explicit int64 width (`std::uint64_t`) and int32 width (`std::int32_t`); the hand-written bytes are cross-checked by a small builder that computes every length from BSON 1.1. Records keep declaration order and maps their iteration order (a descending `std::map` stays descending); `map_order::bytewise` is an explicit option. |
| `ubjson.cpp` | The library's minimal markers from Draft 12: counted containers and the smallest integer marker. No sorting profile: maps keep their iteration order and read back from any order. |
| `csv.cpp` | `name,length\r\ndemo,42\r\n`: a one-record table with a header and CRLF. The manifest has no CSV form (`!csv::table_source<manifest>`); its files are written as a table. Columns keep declaration order and are matched by name. A repeated column is `duplicate_header` from the dialect, or `duplicate_key` when the dialect allows it. The generic events of CSV are rows of text, so the cursor fills positional rows, compared with the view's. |
| `csv_nested.cpp` | Must not compile: `codecs::encode` with the CSV format refuses the nested manifest. |

## Generic algorithms and bridges

| Program | Proves |
|---|---|
| `cursors.cpp` | One key-printing visitor, driven by `wire::drive` only, over the cursors of Bencode, CBOR, MessagePack, UBJSON and BSON, with and without `flow::skip`; each format's key order shows in the transcript, and CBOR integer keys print as integers (2^64 - 1 and -2^64 included). Positions come from `wire::position_tracker`, and every cursor's own `where` and `depth` agree with it. One visitor template materializes the manifest with `wire::typed_reader` from each of the five cursors. A different, row-visiting visitor prints the CSV table from the CSV cursor and from the CSV push parser at every split. |
| `bridge.cpp` | `wire::encoder_visitor` over an event writer, pumped from another format's cursor: MessagePack to CBOR and CBOR to MessagePack are lossless with exact bytes, in declaration and in deterministic order; MessagePack to BSON takes the smallest width (int32). A CBOR tag into MessagePack and a MessagePack boolean into Bencode are refused with `unsupported_value`. |
| `milestone.cpp` | The first milestone: the renamed record in Bencode and deterministic CBOR, recovered from both views. |

`cursors.cpp` also checks sticky priming failures and 64-bit positions on
wasm32. CSV supplies an absolute field offset above 4 GiB. For MessagePack
the consumer supplies a 64-bit origin for a four-byte window. One window
crosses the 4 GiB boundary and another starts beyond it. The visitor checks
the absolute offsets and decodes all three integers.

`bridge.cpp` checks that a MessagePack writer taking only a count preserves
the values in optimized UBJSON arrays and objects. It also checks split
strings in CBOR and MessagePack, rejects fragments without a declared total
before writing any of their bytes, and refuses a non-preferred CBOR integer
head when forwarding to MessagePack.

## Dependency isolation

Each `isolation_<format>.cpp` links one native component and Wire. The six
components share a header directory. Each test rejects transitive inclusion
of a sibling configuration header and any Codecs include path. Each writes
the entry through a native serializer and projects it from a view.

`.clang-tidy` switches off `bugprone-exception-escape.CheckMain` only, as the
format test directories do: a failing case may end `main` with an uncaught
exception, which fails the test.

## Extending the contract suite

The shared fixtures live in Data Formats at `test/support/formats.hpp`.
Add a format there once to run `family_contracts` and `reuse`. Select a
value root, document root or table root. A table needs an explicit reason
to exclude nested records and maps. Supply literal bytes, including any
embedded zeroes, and a second input that fails after a valid prefix.

A format also supplies its own program here for exact bytes, typed recovery,
events and views, pull serialization, ordering and numeric limits. The
family checker verifies coverage against the headers and Codecs adapters.
`pause_at_every_event` in `cursors.cpp` compares a stopping visitor with
an independent cursor advanced by hand. It checks each operation and the
final call on an exhausted source, including the tabular CSV case.
