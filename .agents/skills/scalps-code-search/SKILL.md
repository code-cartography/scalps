---
name: scalps-code-search
description: Locate relevant C++ function and method definitions with scalps. Use at the start of unfamiliar C++ code discovery, when determining where behavior is implemented, or before broad text searches for an operation or concern in an indexed C++ project.
---

# Search C++ definitions

Run searches from the project root:

```sh
scalps search --limit 5 "<short operation and object>"
```

Prefer behavior-oriented queries, such as:

- `format search result`
- `parse command arguments`
- `replace definition index`
- `find text in target`

Inspect the exact source ranges reported for the strongest candidates.

If the first search is weak, refine it once by using a more precise operation,
adding the affected object or concern, or trying a likely identifier-shaped
term.

When choosing between nearby results, rerun the search with `-v` and read the
score explanation. Prefer strong name, operation, and signature contributions
over a result supported only by body text.

After finding the likely definition, use ordinary repository tools to locate
its callers, references, declarations, tests, configuration, and related
non-definition text.

Do not treat scalps output as a complete repository search. If the command or
index cannot be used, briefly note that and fall back to the repository's normal
search tools.
