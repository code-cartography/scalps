# Changelog

User-visible changes to scalps. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html). See [Release policy](docs/releases.md) for how versions relate to the command-line interface, machine-readable output, and index rebuilds.

## [Unreleased]

### Upgrade notes

Indexes written by 1.0.0 use storage schema 6 and input-manifest version 1. This revision uses storage schema 7 and input-manifest version 2 so each translation unit can store recorded and effective compilation-command hashes plus optional compiler-query data. Search rejects the older index. Run `scalps index` with the new executable to rebuild.

Extractor version 5, ranking configuration 4, and JSON search `schema_version` 1 are unchanged.

Scripts that parse `scalps index` output should expect the quieter default: successful updates print only the refresh time and index path. Pass `-v` or `--verbose` for the work, generation, and compiler-query summaries that 1.0.0 printed by default.

A second `scalps index` on the same index path now exits immediately instead of racing to publish. While a refresh is active, `status`, `search`, and `context` report that indexing is in progress rather than treating the previous generation as current.

### Added

- `scalps index` and `scalps status` accept repeatable `--query-driver <pattern>` options for GCC-compatible compiler configuration discovery. Authorized wrappers can report the effective target and ordered system includes that never appear in `compile_commands.json` (common with Nix compiler wrappers).
- Project config file `<project-root>/.scalps/query-driver` (one entry per line; `#` starts a comment). `auto` authorizes the exact resolved compilers from the compilation database. `none` disables discovery, including the Nix store default.
- On Nix, when every compilation driver already resolves under `/nix/store/` and no patterns are configured, `index` and `status` authorize those exact paths automatically and print a short note.
- `-j` / `--jobs <count>` on `scalps index` limits concurrent translation-unit extraction. The default is the number of hardware threads. `--jobs 1` keeps extraction sequential when lower peak memory use matters more than speed.
- A persistent sidecar lock beside the index (for example `.scalps/index.sqlite.lock`) so only one process may refresh a given index path. A second indexer exits with “indexing already in progress” (status 2). `status` prints `Indexing is in progress.` and returns 1. `search` and `context` report the active refresh on stderr and return 2 (`search` leaves stdout empty). An unlocked leftover lock file is harmless.
- A pinned Nix flake package and development shell. `nix build` and `nix profile install .` install scalps without assembling dependencies by hand. `nix develop` plus the `nix` CMake preset writes `build-nixos/` so a shared checkout does not mix Nix store paths into the openSUSE `build` tree.
- CMake discovers Clang builtin headers from the matching Clang driver. Installations that provide the libraries without that driver can set `SCALPS_CLANG_RESOURCE_DIRECTORY`.
- A clear error when a recorded compiler is missing before a query is started, including the advice to regenerate that platform's compilation database.

Compiler querying stays off unless patterns come from `--query-driver`, `.scalps/query-driver`, or the Nix store default. Only a resolved driver path that matches the allowlist is executed, without a shell, with empty stdin, a timeout, and a captured-output limit. An allowlist that matches no compilation command is an error. Prefer `auto` or exact paths over broad globs such as `/nix/store/**`. See [SECURITY.md](SECURITY.md).

### Changed

- `scalps index` hides non-fatal command and extraction warnings unless `-v` or `--verbose` is passed. Errors and per-translation-unit progress stay visible. After the last unit, a successful update prints `Finalizing...`, then only the refresh time and index path. Incomplete runs still print the detailed report.
- Indexing extracts independent translation units in parallel by default. Peak memory grows with the smaller of the job count and the number of units selected for extraction. Progress lines are printed in compilation-command order immediately before each unit starts; completion order does not change stored records.
- CMake accepts a Clang package that provides matching `clang-cpp` and `LLVM` targets, and any JsonCpp release that provides the compiled APIs (pkg-config or `JsonCpp::JsonCpp`). The release-tested versions on openSUSE Leap 16 are unchanged; they are no longer treated as the only versions CMake will configure.
- The openSUSE spec no longer pins `pkgconfig(jsoncpp)` to 1.9.6.

## [1.0.0] - 2026-07-21

First public release: local C++ function and method search from a compilation database, with incremental indexing, atomic index replacement, definition context, explainable ranking, and version-1 JSON search output.

[Unreleased]: https://github.com/code-cartography/scalps/compare/1.0.0...HEAD
[1.0.0]: https://github.com/code-cartography/scalps/releases/tag/1.0.0
