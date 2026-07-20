# Agent guidance

## Project context

Read `README.md` for the project's purpose, supported workflow, and current
limitations. Check `docs/roadmap.md` before planning or implementing work so it
fits the agreed staging and does not assume a planned feature already exists.

## C++ code discovery

When locating unfamiliar C++ behavior, use scalps before a broad text search:

```sh
scalps search --limit 5 "<operation> <object or concern>"
```

Run it from the project root. Describe the behavior you want, such as
`parse command arguments`, `write search result`, or
`load compilation database`.

Open the reported source ranges first. If the results are weak, try one refined
query using a likely identifier word or a more precise operation.

Use `rg` afterward for callers, references, declarations, macros, configuration,
exact strings, non-C++ files, and anything outside function or method
definitions.

If scalps or its index is unavailable, incompatible, or clearly stale, briefly
note that and fall back to the usual discovery tools.

## Creating plans

A roadmap phase should be broken down into sessions a coding agent will handle.

At the beginning of a session, a plan should be created as a sequence of commits. Those commits should be made at the appropriate points during implementation.

## Commits

The extended message should contain a concise description of what changed and why.

Commit messages should be hard-wrapped.

## Documentation

Do not hard-wrap documentation files (markdown).
