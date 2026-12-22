# Working on wire

Read the superproject's [AGENTS.md](../../AGENTS.md) and [CODING-GUIDELINES.md](../../CODING-GUIDELINES.md). This is an own, header-only C++23 library shared by WebCPP's data formats.

- Never include a concrete format, a document model, Boost.JSON, a transport or a runtime from the core; `meta/include-boundaries.json` lists them.
- Keep every grammar in its format: token recognition, framing, lengths, escaping, canonical rules, native views and native error categories.
- Prove a shared abstraction with two formats before stabilizing it, and keep the format's own optimized loop when sharing would add copies or weaken a guarantee.
- Report shared conditions through the binding's `error(errc)` so each format keeps its documented codes.
- Cross-format tests live in `test/conformance` and depend on the formats; the core tests do not.
