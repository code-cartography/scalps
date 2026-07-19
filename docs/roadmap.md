# Roadmap staging

This document stages possible work that is not part of the current command-line contract. Ordering reflects dependencies and likely user value, but an item becomes committed work only when its requirements and acceptance checks are agreed.

## Stage 1: Distribution and project policy

These gaps should be resolved before presenting scalps as an installable or broadly supported tool.

### Choose and publish a license

Select a license with the repository owner, add the authoritative `LICENSE` file, and link it from the README. Do not infer a license from repository visibility or dependency licenses.

Acceptance: the repository contains an approved license, dependency and distribution choices are compatible with it, and user-facing documentation states the licensing terms without ambiguity.

### Add installation support

Add CMake install rules for the executable and any required runtime assets, choose standard installation destinations, and document local and packaged installation. Decide whether the initial supported path is a system install, a user-local prefix, distribution packages, or some combination.

Acceptance: `cmake --install` into a temporary prefix produces a runnable `scalps`, installation is covered by an automated test, and uninstall or package ownership expectations are documented.

### Define supported environments

State the supported operating systems, compiler range, LLVM/Clang compatibility policy, SQLite requirements, and whether exact LLVM 19.1 coupling is temporary. Add CI or another reproducible check for each environment claimed as supported.

Acceptance: the README links to a tested support policy, unsupported combinations fail with useful configuration diagnostics, and version upgrades have an explicit process.

### Establish release and support conventions

Choose versioning, release notes, issue location, security-reporting route, and the expected information for indexing or ranking reports. The current contribution guide provides a report checklist, but the repository still needs an official support destination and release process.

Acceptance: users can identify the running version, find release changes, report ordinary bugs, and report security issues through documented channels.

### Restore a reproducible warning-clean build

Define a checked warning configuration instead of relying on a local build directory, and fix or selectively annotate the intentionally macro-generated unused test function that currently prevents the existing warning-as-error build from completing.

Acceptance: a fresh documented warning build compiles every target without suppressing relevant warnings globally and runs the full test suite.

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

### Record invalidation inputs

Define per-translation-unit ownership and store the compile command, relevant file dependencies, extractor version, and content or modification identity needed to decide whether an existing extraction can be reused. Determine how Clang dependency discovery handles generated headers, response files, modules if supported, and compiler builtin inputs.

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
