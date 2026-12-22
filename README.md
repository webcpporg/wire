# webcpp::wire

The shared layer of WebCPP's data formats. Describe an application type once with
Boost.Describe; every format writes it, reads it directly from events and projects it from
its views with the same keys, the same checks and its own key order.

Wire holds no grammar. Each format keeps its token recognizer, framing, native events, native
views and error codes, and supplies a small binding. Wire provides:

- `record_schema`: member discovery, name resolution (format override, `wire::field_name`,
  identifier), collision checks and precomputed key orders.
- `output_traversal`: one writer operation per step, for push and pull output.
- `project`: application values from any format's views, without reparsing.
- `event`, `event_cursor`, `drive`, `typed_reader`: generic events, pull cursors, a pump with
  stop and resume, and direct typed input.
- `basic_serializer`, sinks and `forward`: incremental output into caller buffers and
  loss-checked bridges between formats.

Bencode, CBOR, MessagePack, BSON, UBJSON and CSV are built on it. The guide (`doc/`) explains
each part with a compiled example from `example/`, lists the numbered guarantees, describes
how to add a format and records what each format needed from Wire.

## Build

Place this tree at `libs/wire` in the webcpp superproject, with Boost 1.93 or newer.

```bash
b2 exception-handling=on,off libs/wire/test libs/wire/example
b2 libs/wire/doc
```

`libs/wire/test/conformance` runs one schema through every format and needs them.
