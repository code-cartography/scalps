# Roadmap staging

This document stages possible work that is not part of the current command-line contract. Ordering reflects dependencies and likely user value, but an item becomes committed work only when its requirements and acceptance checks are agreed.

## Stage 1: Distribution and project policy — complete

Stage 1 was completed in July 2026 with these decisions and checks:

- The project uses the [Blue Oak Model License 1.0.0](../LICENSE).
- Supported installation is either a user-local CMake prefix or an openSUSE RPM. The automated installation test indexes and searches a fixture with the temporary-prefix executable. Direct system-wide CMake installation is not supported; Zypper owns system files. See [Installation](installation.md).
- The only supported environment is openSUSE Leap 16.0 on x86-64 with GCC 15, LLVM and Clang 19.1.x, and SQLite with FTS5. CMake rejects unsupported configurations, and the RPM build supplies the reproducible package check. See [Supported environment](support.md).
- The project uses Semantic Versioning, reports its current version with `scalps --version`, and plans its first public GitHub release as 1.0.0 after Stages 2 and 3. Ordinary reports use GitHub Issues and security reports use GitHub private vulnerability reporting. See [Release policy](releases.md), [Contributing](../CONTRIBUTING.md), and [Security policy](../SECURITY.md).

## Stage 2: Machine-readable output

Machine-readable output should build on the current stable result and score records before editor integration or other automation depends on an accidental text format.

### Define a versioned result format

Choose JSON or JSON Lines and define a schema version independent of the SQLite schema. Include rank, qualified and unqualified names, definition kind, stable identity, project-relative path, exact line, column, and byte ranges, total score, named score contributions, and index identity.

Specify how empty results, warnings, incomplete indexes, incompatible versions, and fatal errors are represented. Keep diagnostics off the structured standard-output stream unless the schema explicitly includes them.

### Add the command-line interface

Add an explicit option such as `--format json` while retaining the current human format as the default. Decide whether indexing summaries also receive a structured form and whether JSON Lines is useful for streaming large result sets.

Acceptance: the schema is documented, output parses with a standard JSON parser, field order is not treated as a compatibility promise, strings and paths are escaped correctly, exit statuses remain documented, and golden or structural tests cover success and failure cases.

### Compatibility policy

Document which fields are required, how additive fields are introduced, when the output schema version changes, and how consumers should handle unknown fields. Provide fixtures that editor or automation integrations can use without opening the internal SQLite database.

## Stage 3: Incremental indexing

Incremental indexing must preserve the current guarantee that search sees one complete and internally consistent index. Updating only the translation unit named on the command line is insufficient because headers, compile options, generated inputs, and deleted definitions can affect many stored records.

### Record invalidation inputs — complete

This foundation was completed in July 2026. Complete indexes store normalized command identities and content hashes for each translation unit's source, included project, generated, builtin and system headers, and command response files. `scalps status` reports fresh, stale, or unknown and returns the affected translation units. Precompiled-header and module command modes return unknown until their complete input sets can be recorded.

### Re-extract affected translation units

Detect added, removed, and changed compile commands; changed project headers; changed source files; and extractor changes. Re-extract every affected translation unit while reusing records only from unaffected inputs.

### Merge and delete safely

Recompute merged definitions when one contributing translation unit changes or disappears. Remove stale definitions and relationship evidence, detect newly conflicting appearances, and preserve stable definition identity across updates.

### Commit one complete generation

Stage incremental results separately and publish them atomically only after every affected translation unit succeeds. A failure must leave the prior complete generation searchable. Provide an explicit full-rebuild fallback when invalidation data is missing, incompatible, or suspect.

Acceptance: automated tests cover source edits, header edits shared by multiple translation units, compile-command changes, new and deleted files, removed definitions, merge conflicts, interrupted updates, version changes, stale-row removal, and equivalence between incremental and clean full indexes.

## Stage 4: Integrations and broader retrieval

After machine-readable output and incremental indexing are stable, evaluate editor integration, additional definition kinds, performance work, interactive use, and learned retrieval from observed workflows. Learned or fuzzy retrieval should add candidates without overriding strong literal and structural evidence.

Acceptance criteria for this stage should be based on recorded user searches and measured indexing or query costs rather than assumed needs.
