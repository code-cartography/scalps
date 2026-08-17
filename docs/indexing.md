# Indexing and index lifecycle

This document describes how scalps chooses project definitions, builds a complete index, reports exclusions and failures, and decides whether an existing index is compatible with the current executable.

## Inputs and defaults

`scalps index` reads a compilation database, plans work against the prior complete generation, runs Clang only where required, merges repeated definitions across retained and newly extracted translation units, and replaces the SQLite index only when the complete run succeeds.

```text
scalps index [--compile-commands <path>] [--project-root <path>] [--index <path>] [--query-driver <pattern>]... [-j <count>|--jobs <count>] [--full] [-v|--verbose]
scalps status [--compile-commands <path>] [--project-root <path>] [--index <path>] [--query-driver <pattern>]...
```

The compilation database defaults to `build/compile_commands.json`. `--compile-commands` accepts either that JSON file or its containing directory. The project root defaults to the current working directory, and the output index defaults to `.scalps/index.sqlite` below that directory. Indexing uses the available hardware threads for extraction by default. `--jobs N` or `-j N` selects a positive job count explicitly; `--jobs 1` keeps extraction sequential.

`--full` explicitly selects a clean rebuild and does not reuse translation-unit artifacts from an existing index. It is the stable comparison and recovery path for automatic incremental indexing. `-v` or `--verbose` prints non-fatal indexing warnings; they are hidden by default. With verbose indexing and `--query-driver`, scalps also prints the allowlist, each distinct resolved driver, its derived target and system includes, and how many accepted commands were authorized.

`--query-driver` authorizes GCC-compatible compiler configuration discovery. It accepts absolute path globs, the keyword `auto` (exact compilers from the current compilation database), or `none` (disable discovery). Patterns are also read from `<project-root>/.scalps/query-driver`. When every compilation driver resolves under `/nix/store/` and no patterns are configured, scalps authorizes those exact drivers automatically. See [Compiler configuration discovery](#compiler-configuration-discovery) below.

Each compilation-database source path is resolved from its compile-command working directory. Missing files, invalid command entries, and project source files outside the selected project root are diagnosed rather than silently accepted.

## Automatic update planning

A normal indexing run matches current and stored commands by project-relative source path and normalized command hash. It then chooses one of three paths:

- If commands and recorded inputs are current, no extraction or replacement occurs and the command reports `Index unchanged`.
- If reuse is safe, unchanged translation-unit artifacts are retained; added commands and commands affected by source, header, response-file, or compile-command changes are extracted. Removed commands and their artifacts are dropped.
- If reuse cannot be proved safe, every accepted current command is extracted into a clean generation.

A clean rebuild is selected for `--full`, an absent or suspect prior index, incompatible storage or artifact data, unavailable or incompatible manifest data, incomplete current compilation commands, unreadable dependencies, or freshness results that cannot support safe reuse. Precompiled-header and module options also require a clean rebuild because their complete dependency inputs are not yet recorded. An extractor-version change re-extracts every current command. A ranking-configuration-only change retains compatible raw artifacts and rebuilds the derived searchable rows.

With `-v` or `--verbose`, the `Incremental work` summary reports counts for reusable, re-extracted, added, and removed translation units. Re-extracted counts cover matching commands whose command or recorded inputs changed; added commands are reported separately even though they also require extraction. When extraction runs, the summary reports its attempts and appearances. The final `Indexing summary` describes the complete candidate generation, including retained work, and its elapsed time is diagnostic rather than a performance guarantee. Without verbose, a successful update prints only `Refreshed in` and `Index written`.

## Parallel extraction

The default job count is the number of hardware threads reported by the system, with a minimum of one. The actual worker count is the smaller of the selected job count and the number of translation units that the update plan must extract. Empty and single-unit extraction sets do not start worker threads. An unchanged index performs no extraction and starts no workers.

Each worker owns an independent Clang frontend, compilation command, diagnostic collector, and dependency capture. Multiple frontends can therefore hold their ASTs in memory at the same time. Peak extraction memory grows with the smaller of the job count and the number of selected translation units; use `--jobs 1` when memory is constrained.

Progress is printed once for each selected compilation command, in compilation-command order, immediately before that unit begins extraction. A slow earlier unit may finish after a later unit, but completion order does not affect stored records or diagnostics. scalps composes all results in compilation-command order after every worker finishes.

Parallel extraction does not change update planning, completeness checks, refresh locking, or publication. The index lock remains held for the entire extraction. A failed or incomplete run does not reach publication, and a successful complete generation is still installed with the same atomic replacement described below.

## Project boundary

The project root is the ownership boundary for indexed source. Clang may parse compiler headers, standard-library headers, dependencies, and generated command-line inputs while processing a translation unit, but scalps records only eligible definitions written in project files.

A compile command whose source file is deliberately outside the project root is omitted. With verbose output, it is reported as an external command. External commands do not make an otherwise complete project index fail. Missing, invalid, or unusable commands for project files do make indexing incomplete.

## Indexed definitions

The current extractor indexes written C++ function and method definitions, including constructors, destructors, conversion functions, and function templates represented by their written templated declaration. A record contains:

- Clang USR and declaration kind.
- Qualified and unqualified names.
- Ordered normalized identifier tokens.
- Written signature and template parameters.
- Attached leading documentation.
- Project-relative file and exact half-open written source range.
- Written body when one exists.
- Names of directly called functions and referenced fields or types when Clang resolves them.

Source lines and columns are stored as one-based positions. Stored byte offsets
are zero-based and delimit a half-open range, so callers can use them directly
to slice the indexed file contents from the indexed revision. Human-readable
search results show only the inclusive first and last lines; columns and byte
offsets remain available in the index for tools that need an exact range.

## Repeated definitions and conflicts

The same inline or template definition may appear through many translation units. scalps merges repeated appearances by Clang USR, normalized project-relative path, and written begin offset. Relationship lists are combined, sorted, and deduplicated.

Appearances that claim the same identity but disagree on definition content are merge conflicts. scalps reports the conflicting translation units and refuses to replace the prior index rather than choosing one record silently.

Definition identity is stable across full and incremental rebuilds: it is based on the Clang USR, normalized project-relative file, and written begin byte offset. SQLite row numbers are storage details and can change when a generation is rebuilt. Consumers comparing definitions or search tie-breaks must use `DefinitionIdentity`, not internal row numbers.

## Intentional exclusions

Compiler-generated declarations without a written project definition and function or member-template instantiations are outside the current index scope. They are counted separately and do not make a complete index fail.

A function created entirely by a macro has no single contiguous written C++ definition range. scalps excludes it intentionally and includes it in the macro-exclusion count. Verbose output emits one deduplicated warning at the expansion. Catch-style test cases are a common example.

A normal written function that uses macros is still eligible. Macro-expanded type or body endpoints are accepted when Clang can map the complete definition to one contiguous project-file range.

`skipped project definitions` has a narrower meaning: an otherwise eligible ordinary definition unexpectedly failed identity or source-range validation. Such skips are errors and prevent index replacement.

## Staging and complete replacement

Full indexing collects and validates all records before starting replacement. Incremental indexing clones the prior complete database with SQLite's snapshot operation into a temporary database beside the destination, replaces affected translation-unit artifacts there, and derives all merged definitions, tokens, relationships, and FTS rows again from the complete staged appearance set. Stale rows are removed only in this staged generation.

The same transaction stores an input manifest for each accepted translation unit. Each entry contains the recorded compilation-command hash, the effective Clang-command hash (including any derived query configuration), optional compiler-query provenance (resolved driver, protocol version, and configuration hash), and content hashes for the main source, headers reported by Clang's preprocessor, system and generated headers, and response files named by the command. Project inputs use project-relative paths; inputs outside the project use normalized absolute paths.

Parse failures, invalid project commands, skipped eligible definitions, merge conflicts, storage errors, and handled interruptions do not leave a partial index visible. The staged database is installed with a same-directory atomic rename only after all accepted translation units and derived records pass validation. Until that rename, readers continue to see the prior complete generation. Temporary databases are removed when a handled failure unwinds; an abandoned temporary file after process termination is never used as the searchable index and a later invocation can proceed normally.

Staging and atomic rename protect database completeness. They do not prevent two `index` processes from racing to publish, and they do not tell a reader that a refresh is actively producing a replacement.

## Process coordination

Commands that target the same resolved index path share a persistent sidecar lock beside that index. For `.scalps/index.sqlite`, the lock file is `.scalps/index.sqlite.lock`. The sidecar remains on disk after use. The operating system releases the advisory exclusive lock when the holding process exits or crashes, so a crash cannot leave the index permanently locked. An unlocked leftover sidecar is free and harmless; removing and recreating it is unnecessary and must not be used as a cleanup protocol.

`scalps index` resolves and validates the index path, creates its parent directory, and acquires the exclusive lock before loading compilation commands or inspecting the prior generation. It holds the lock through planning, extraction, no-op completion, publication, and every failure path. A second indexer for the same path exits immediately with “indexing already in progress” (status 2) and does not extract or publish.

`status`, `search`, and `context` probe the sidecar before the existing-index check and before opening SQLite. That order matters for an initial build: while the first index holds the lock, readers report an active refresh rather than “index does not exist.” Distinct resolved index paths remain independent.

| Command | Behavior when indexing is active |
|---|---|
| `index` | Exit immediately with “indexing already in progress” (status 2) |
| `status` | Print `Indexing is in progress.` on stdout and return status 1 |
| `search` | Leave stdout empty, report the active refresh on stderr, return status 2 |
| `context` | Report the active refresh on stderr and return status 2 |

Machine-readable search keeps the rule that failures leave stdout empty. A reader that opened the prior complete generation immediately before an indexer acquired the lock still sees a complete database; atomic publication continues to protect that case.

## Exit statuses

- `0`: a complete index is available, either newly written or found unchanged.
- `1`: the run was incomplete because of invalid or missing project commands, translation-unit failures, skipped eligible definitions, or merge conflicts; no replacement index was committed.
- `2`: command-line parsing, compilation-database loading, index opening, schema validation, concurrent indexing already in progress, or another indexing operation failed.

Errors, verbose warnings, and progress go to standard error. Default completion lines, verbose work and generation summaries, the successful index path, and `Index unchanged` go to standard output. Elapsed time uses a monotonic clock and covers compilation-database loading through the completed index write. For an incomplete run, it covers work through extraction and merging before scalps decides not to write an index.

While extracting definitions, scalps writes each translation unit to standard error in compilation-command order and flushes the line immediately before its worker begins extraction. The one-based position and total command count show overall progress, while the path identifies a translation unit if Clang takes unusually long to process it. After every worker has finished, scalps reports that finalization has begun:

```text
Indexing 1/2: src/editor.cxx
Indexing 2/2: src/parser.cxx
Finalizing...
```

## Index identity and compatibility

The metadata stored with a complete index includes the schema version, extractor version, ranking-configuration version, compilation-database hash, and source revision when the project is in a readable Git checkout.

The current versions are schema 7, extractor 5, ranking configuration 4, and input-manifest version 2. A version change can make existing stored records or scores incompatible with the current executable. Search rejects an incompatible index with the found and expected versions; rerun indexing with the current executable to continue. Indexing chooses clean rebuilding or compatible artifact reuse according to which version changed.

The compilation-database hash and source revision describe what was indexed. Search does not run a freshness check automatically. Run `scalps status` after relevant source or compile-command changes, then rerun `scalps index` when it reports a stale index. Running `scalps index` directly performs the same freshness planning itself.

## Freshness status

`scalps status` loads the current compilation database and compares its normalized commands with the stored per-translation-unit input manifest. Commands or files that were added, removed, or changed make the index stale. Extractor or ranking-configuration changes also make the index stale because the current executable must rebuild it before search can use it. Changed shared headers identify every affected compile command, including distinct commands for the same source path. The check hashes file contents rather than treating unchanged modification times as proof that a file is unchanged. When the stored generation recorded compiler-query provenance, status re-queries authorized drivers and treats a changed target or include list as an effective-command change for the affected units only.

The command returns 0 when every command and recorded input matches, 1 when the index is definitely stale or another process is actively refreshing the index, and 2 when freshness is unknown or the check fails. An active refresh is reported as `Indexing is in progress.` before the existing-index or freshness checks. A definite stale finding takes priority over an unrelated input that cannot be checked.

Freshness is unknown when current compilation-database inputs are invalid or unreadable, or when the stored input-manifest version is missing or incompatible. It is also unknown for commands using precompiled-header or module options because the current Clang include callbacks do not provide a complete input list for those modes. When a stored unit was queried but the current invocation does not authorize that driver, or an authorized probe fails, freshness is unknown rather than silently treated as fresh or stale. A full rebuild remains the safe fallback when reuse cannot be proved; dropping discovery after a queried index requires an explicit `index --full` with discovery disabled (`--query-driver none` or config `none`).

The command is intentionally separate from search because hashing all recorded dependencies has a cost. Incremental indexing consumes the same affected-translation-unit result during its automatic plan.

## Compiler configuration discovery

Some build environments record a compiler wrapper in `compile_commands.json` but inject system-include, target, or sysroot arguments only when that wrapper executes. scalps indexes with an in-process Clang frontend and does not run those drivers unless discovery is authorized.

```text
# One-time project config (preferred)
echo auto > .scalps/query-driver

scalps index
scalps status

# Or pass patterns on the command line
scalps index --query-driver auto
scalps status --query-driver auto
```

On Nix, if every driver in `compile_commands.json` already resolves under `/nix/store/`, `index` and `status` authorize those exact paths without flags and print a short note. Prefer checking `.scalps/query-driver` into the project when the layout is stable. Package includes that only appear when the build environment is active still require indexing from that environment (`nix develop` or equivalent).

### Trust boundary

- Compiler querying is off unless patterns come from the CLI, `.scalps/query-driver`, or the Nix store default above. Use `--query-driver none` or a config line `none` to disable.
- `auto` expands to the exact resolved absolute path of each distinct compiler in the compilation database (no broad globs).
- Explicit patterns must be absolute path globs. `*` matches within one path component; `**` may cross separators.
- Bare compiler names from the compilation database resolve through `PATH` before allowlist matching.
- No executable named by a compilation database runs unless its resolved, normalized path matches the allowlist.
- An allowlist that matches no accepted compilation command is an error, so a mis-typed pattern cannot silently leave discovery disabled.
- Prefer `auto` or exact paths over broad globs. A pattern such as `/nix/store/**` or `/**` would authorize any later matching path that appears in a compilation database, including drivers you did not intend to run.
- Authorized drivers are invoked directly (no shell), with empty standard input, a bounded runtime, a captured-output limit, the compilation command's working directory, and the current environment.
- Only an audited set of discovery-related arguments is forwarded. Project plugins, specs files, and arbitrary program-search paths are not.

### Query contract

For each distinct compiler-query key, scalps runs the GCC-compatible probes once per invocation and caches the result for that run only:

```text
<driver> -E -v -x <language> -
<driver> -print-file-name=include
```

It extracts the reported target and the ordered directories between the GCC-compatible system-include markers, normalizes them to absolute paths, and removes the driver's builtin-header directory so scalps continues to use the Clang resource directory coupled to its embedded frontend. Derived target and `-isystem` pairs are inserted into the prepared Clang arguments before a trailing `--` terminator when present. An explicit recorded target keeps precedence.

This recovers the target and system-header configuration needed for extraction. It does not claim to reproduce every flag a wrapper might inject. Drivers without GCC-compatible discovery output remain unsupported.

### Persistence and freshness

Each accepted translation unit stores the recorded-command hash, the effective Clang-command hash (including derived query configuration), and optional query provenance: resolved driver path, protocol version, and configuration hash. A change in wrapper environment, resolved compiler, target, or discovered include list invalidates only the affected units.

Later `index` and `status` runs must authorize the same drivers again through the CLI, `.scalps/query-driver`, or the Nix store default. Without authorization, a previously queried index reports unknown freshness and does not execute the driver. A failed authorized query makes `status` unknown and makes `index` fail before staging or replacing an index, leaving the prior complete generation in place. To rebuild without discovery after a queried generation, pass `index --full` with discovery disabled (`--query-driver none` or config `none`).

## Example completion summary

By default, a successful write prints only the refresh time and index path:

```text
Refreshed in: 1.27 seconds
Index written: /work/project/.scalps/index.sqlite
```

Pass `-v` or `--verbose` for the detailed report. A full rebuild then prints:

```text
Indexing summary:
  compilation commands: 2 accepted of 2
  translation units: 2 successful, 0 failed of 2
  extracted appearances: 24
  repeated appearances: 3
  ignored compiler-generated project definitions: 0
  ignored project template instantiations: 0
  excluded macro-generated definitions: 0
  skipped project definitions: 0
  conflicting definitions: 0
  merged definitions: 21
  elapsed time: 1.27 seconds
Index written: /work/project/.scalps/index.sqlite
```

The counts distinguish repeated appearances and intentional exclusions from unexpected loss. A high repeated-appearance count is normal for definitions in commonly included headers.

An incremental run first reports its selected work under verbose mode:

```text
Incremental work:
  reused translation units: 7
  re-extracted translation units: 1
  added translation units: 0
  removed translation units: 0
  extraction attempts: 1 successful, 0 failed of 1
  appearances extracted this run: 5
  ignored compiler-generated project definitions this run: 0
  ignored project template instantiations this run: 0
  excluded macro-generated definitions this run: 0
  skipped project definitions this run: 0
```

The verbose `Indexing summary` printed after this block counts the full generation rather than only the extracted subset; it includes `translation units in complete generation` and the merged appearance and definition totals. A no-op reports `Index unchanged` by default; with verbose it also prints the four planning counts and does not print extraction attempts. Incomplete runs still print detailed summaries so the failure is diagnosable without requiring verbose mode.
