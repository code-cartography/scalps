---
name: scalps-code-search
description: Locate relevant C++ function and method definitions with scalps. Use at the start of unfamiliar C++ code discovery, when determining where behavior is implemented, or before broad text searches for an operation or concern in an indexed C++ project.
---

# Search C++ definitions

## Select the platform inputs

Read `/etc/os-release` before invoking scalps. When `ID=nixos`, use the NixOS commands in this skill. Otherwise, use the standard commands.

The checkout may be shared between openSUSE and NixOS, but their compilation databases contain different compiler and dependency paths. Keep their scalps indexes separate for the same reason that their CMake build trees are separate.

On openSUSE, use:

- compilation database: `build/compile_commands.json` (the scalps default)
- index: `.scalps/index.sqlite` (the scalps default)

On NixOS, always use:

- compilation database: `build-nixos/compile_commands.json`
- index: `.scalps/index-nixos.sqlite`
- the pinned environment: prefix `status` and `index` with `nix develop --command`

Current scalps versions automatically authorize the exact compiler wrappers from `/nix/store` when all compilation drivers resolve there. Do not add a broad query-driver allowlist or disable discovery to work around a missing compiler.

If the selected compilation database does not exist, report the matching configure command and fall back to ordinary repository search. Do not silently use the other platform's database.

- openSUSE: `cmake -S . -B build`
- NixOS: `nix develop --command cmake --preset nix`

## Check freshness

On openSUSE, start with:

```sh
scalps status
```

On NixOS, start with:

```sh
nix develop --command scalps status \
  --compile-commands build-nixos/compile_commands.json \
  --index .scalps/index-nixos.sqlite
```

Handle the result by category:

- Fresh: proceed to search.
- Stale or missing index: run the matching index command below.
- Indexing in progress: wait for that refresh and check status again.
- Freshness unknown or another failure: diagnose it before deciding whether indexing is safe. Do not run `scalps index` merely because status was unsuccessful.

If status or indexing reports that a recorded compiler does not exist, or reports compiler-query exit code 127 for an absolute compiler path, treat the selected platform build tree as stale. Report the matching configure command above and fall back to ordinary repository search. Do not substitute a host compiler, use the other platform's database, or pass `--query-driver none`.

## Refresh the index

If the index is stale or missing, run the matching command directly with the environment's command tool (for example `exec_command` / `run_terminal_command`). Do not wrap indexing in a helper script that can outlive the command session.

On openSUSE, run:

```sh
scalps index
```

On NixOS, run:

```sh
nix develop --command scalps index \
  --compile-commands build-nixos/compile_commands.json \
  --index .scalps/index-nixos.sqlite
```

## Wait for indexing

- Wait for the indexing command to finish.
- If the tool returns a `session_id` without an `exit_code`, retain that session handle and poll with `write_stdin` (or the environment's equivalent session poll) until the process exits. Do not use `functions.wait` for the underlying command.
- Only after indexing exits successfully, run the matching platform status command again.
- Proceed to `search` or `context` only when status reports the index is fresh.
- If another process is already indexing (`indexing already in progress`, or status prints `Indexing is in progress.`), do not launch a replacement `scalps index`. Wait for that refresh to finish, then re-check status.
- Never treat a yielded or backgrounded indexing invocation as completed work.

## Search

Run searches from the project root.

On openSUSE:

```sh
scalps search --limit 5 "<short operation and object>"
```

On NixOS, select its separate index; search does not need `nix develop`:

```sh
scalps search --index .scalps/index-nixos.sqlite --limit 5 \
  "<short operation and object>"
```

Retain the platform's index selection on every later `search` and `context` invocation, including refined and verbose searches.

Prefer behavior-oriented queries, such as:

- `format search result`
- `parse command arguments`
- `replace definition index`
- `find text in target`

After selecting a result, print its indexed definition with the qualified name reported by search.

On openSUSE:

```sh
scalps context "<qualified name>"
```

On NixOS:

```sh
scalps context --index .scalps/index-nixos.sqlite "<qualified name>"
```

Use `--before 1` or `--after 1` when whole neighboring definitions help explain the target. If an overloaded name is ambiguous, use the reported `--file` and `--line` selectors to choose the intended definition. If context reports stale source, reindex before retrying. If search or context reports that indexing is in progress, wait for that refresh instead of searching the previous generation.

If the first search is weak, refine it once by using a more precise operation, adding the affected object or concern, or trying a likely identifier-shaped term.

When choosing between nearby results, rerun the search with `-v` and read the score explanation. Prefer strong name, operation, and signature contributions over a result supported only by body text.

After finding the likely definition, use ordinary repository tools to locate its callers, references, declarations, tests, configuration, and related non-definition text.

Do not treat scalps output as a complete repository search. If the command or index cannot be used, briefly note that and fall back to the repository's normal search tools.
