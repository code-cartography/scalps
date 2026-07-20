# Roadmap

## Incremental indexing — complete

Incremental indexing was completed in July 2026. `scalps index` now plans no-op, selective, or clean full updates automatically; rebuilds all derived searchable records from the complete retained and extracted appearance set; and atomically publishes only a validated generation. The automated acceptance matrix covers file and command invalidation, definition and relationship deletion, conflicts, interruptions, compatibility fallbacks, deterministic work counts, and structural equivalence with `--full` indexes.

Precompiled-header and module command modes remain a recorded limitation. Their complete input sets cannot yet be observed, so freshness is unknown and indexing uses the safe clean-rebuild fallback instead of reusing translation-unit artifacts.

Incremental indexing must preserve the current guarantee that search sees one complete and internally consistent index. Updating only the translation unit named on the command line is insufficient because headers, compile options, generated inputs, and deleted definitions can affect many stored records.

### Record invalidation inputs — complete

This foundation was completed in July 2026. Complete indexes store normalized command identities and content hashes for each translation unit's source, included project, generated, builtin and system headers, and command response files. `scalps status` reports fresh, stale, or unknown and returns the affected translation units. Precompiled-header and module command modes return unknown until their complete input sets can be recorded.

### Re-extract affected translation units — complete

Detect added, removed, and changed compile commands; changed project headers; changed source files; and extractor changes. Re-extract every affected translation unit while reusing records only from unaffected inputs.

### Merge and delete safely — complete

Recompute merged definitions when one contributing translation unit changes or disappears. Remove stale definitions and relationship evidence, detect newly conflicting appearances, and preserve stable definition identity across updates.

### Commit one complete generation — complete

Stage incremental results separately and publish them atomically only after every affected translation unit succeeds. A failure must leave the prior complete generation searchable. Provide an explicit full-rebuild fallback when invalidation data is missing, incompatible, or suspect.

### Implementation sessions

Each session below is intended to fit in one coding-agent context window and end with a passing test suite. The commits are ordered dependencies: later sessions may refine an interface introduced earlier, but should not combine unfinished work from multiple sessions into one commit.

#### Session 1: Make extraction translation-unit scoped

Goal: make one accepted compile command the unit of extraction and reuse without changing full-index behavior.

1. **Commit: Extract one translation unit independently.** Introduce a result type containing one command's appearances, dependencies, exclusions, diagnostics, and counters. Move the existing Clang invocation behind a single-translation-unit function, while retaining the current all-commands wrapper.
2. **Commit: Compose full extraction from unit results.** Aggregate unit results in compilation-database order, preserve progress and diagnostic ordering, and keep exclusion deduplication at the project level. Add tests showing that independently extracted unit results combine to the same `ExtractionResult` as the current full run.

Exit check: all existing extraction, merge, indexing, and CLI tests remain unchanged at the user-visible level.

#### Session 2: Store reusable translation-unit artifacts

Goal: retain enough unmerged input to remove or replace any translation unit later. The current database stores only merged definitions, which is insufficient because it loses which translation unit supplied definition content and relationship evidence.

1. **Commit: Add translation-unit artifact tables.** Advance the storage schema and store each raw definition appearance under the compound command identity of project-relative source path and command hash. Store all fields needed by `merge_definitions`, including each appearance's direct calls, referenced fields, and referenced types. Keep the existing merged definitions and FTS tables as the searchable result.
2. **Commit: Round-trip complete generation inputs.** Add storage operations that write and load unit artifacts and their input manifests deterministically. Validate ownership, ordinals, foreign keys, duplicate identities, and incomplete metadata. Cover an inline header definition contributed by multiple translation units and two distinct commands for the same source file.

Exit check: reopening an index recovers the same raw appearances, per-unit dependencies, and command identities that were written.

#### Session 3: Build full indexes through the reusable representation

Goal: make the full rebuild path produce the exact state that incremental work will later reuse.

1. **Commit: Write unit artifacts during a full rebuild.** Replace the definitions-only storage input with a complete-generation input containing unit artifacts, manifest, merged definitions, and index identity. Continue to validate and write the generation in one transaction.
2. **Commit: Derive merged output from stored-form appearances.** Before publication, load or otherwise pass appearances through the same representation used by storage, merge them, populate identifier tokens, and build FTS rows. Add a structural comparison test between the old in-memory result and a reopened full index.

Exit check: a clean `scalps index` remains behaviorally unchanged, while every new complete index contains reusable unit artifacts.

#### Session 4: Turn freshness results into an update plan

Goal: decide explicitly whether indexing is a no-op, an incremental update, or a clean full rebuild.

1. **Commit: Model an incremental update plan.** Match stored and current commands by project-relative source path plus normalized command hash. Classify commands as reusable, added, changed, removed, or requiring re-extraction because an input changed. Preserve separate entries for duplicate source paths with different commands.
2. **Commit: Define safe fallback decisions.** Require a full rebuild when the prior index is absent, its schema or artifact representation is incompatible, the manifest is unavailable or suspect, current inputs are incomplete, or precompiled-header or module inputs cannot be checked completely. Treat extractor changes as re-extracting every current command. Do not re-extract solely for a ranking-configuration change when the stored raw records remain compatible; rebuild only the derived searchable rows and identity metadata.
3. **Commit: Expose an explicit full-rebuild switch.** Add and document `scalps index --full`. A normal `scalps index` may choose incremental work when safe; `--full` must ignore reusable artifacts and provide the comparison and recovery path.

Exit check: focused planner tests cover fresh indexes, every invalidation reason, added and removed commands, changed commands, shared dependencies, duplicate source commands, version changes, and fallback decisions without invoking Clang.

#### Session 5: Assemble a candidate generation off to the side

Goal: construct the next complete index without modifying the searchable generation.

1. **Commit: Clone a compatible generation into staging.** Create a temporary database beside the destination and copy the prior complete generation with a SQLite-supported snapshot operation so journal mode or concurrent readers cannot produce an inconsistent copy. Validate the staged schema and identity before changing it.
2. **Commit: Apply translation-unit replacements to staging.** Remove artifacts for changed and removed command identities, insert successful results for added and affected current commands, and retain artifacts only for commands the update plan marked reusable. Rebuild the manifest from retained and newly captured dependencies rather than editing stale rows in place.

Exit check: storage tests show that replacing or deleting one unit removes only its raw appearances and dependency records, while the original database remains logically unchanged.

#### Session 6: Recompute merged definitions and stale evidence

Goal: derive all searchable records from the complete staged appearance set, including retained units.

1. **Commit: Re-merge the staged generation.** Run `merge_definitions` across every retained and new appearance, not only the changed subset. Recreate identifier tokens, relationship tables, and FTS rows from the merged result so evidence contributed only by a removed unit disappears.
2. **Commit: Preserve stable definition identity and reject conflicts.** Keep `DefinitionIdentity` stable for unchanged definitions regardless of insertion order or SQLite row number. Diagnose newly introduced disagreements using all contributing translation units and refuse publication when any conflict remains.
3. **Commit: Prove deletion behavior.** Add storage and merge tests for a removed source definition, a header appearance losing one contributor, relationship evidence losing one contributor, the last appearance disappearing, and a conflict appearing or resolving after a unit replacement.

Exit check: the staged searchable records are identical to a clean merge of the staged raw appearances, with no stale definition, relationship, token, or FTS rows.

#### Session 7: Orchestrate incremental indexing and atomic publication

Goal: connect loading, planning, selective extraction, staged merging, and publication while preserving the existing completeness guarantee.

1. **Commit: Add the incremental indexing pipeline.** Have `scalps index` load the prior identity and manifest, choose an update plan, extract only affected current commands, assemble the staged generation, and print summaries that distinguish reused, re-extracted, added, and removed translation units.
2. **Commit: Publish only a complete generation.** Check compilation-database validity, extraction failures, unexpected skipped definitions, and merge conflicts before replacing the destination with the staged database. Use an atomic same-directory install, keep the prior index readable until that point, and remove abandoned temporary files on handled failures.
3. **Commit: Preserve the previous index on interruption.** Add fault hooks at the boundaries after staging, after unit replacement, after derived-row rebuilding, and immediately before installation. Tests must show that every injected failure leaves the previous generation searchable and that the next invocation can proceed normally.

Exit check: CLI tests observe either the complete old generation or the complete new generation, never a mixture.

#### Session 8: Cover invalidation and lifecycle cases end to end

Goal: close the acceptance matrix using real fixture projects and both incremental and full rebuilds.

1. **Commit: Cover file and command changes.** Add CLI tests for source edits, a project header shared by multiple units, generated and external inputs, response files, compile-option changes, new commands, removed commands, new files, deleted files, and multiple commands for one source.
2. **Commit: Cover compatibility and recovery.** Test extractor changes, ranking-configuration changes, storage and manifest incompatibility, missing or unreadable dependencies, unsupported precompiled-header and module modes, corrupt reusable artifacts, `--full`, and an incremental failure followed by a successful retry.
3. **Commit: Compare incremental and clean indexes.** For every successful mutation fixture, build one index incrementally and another with `--full`; compare identity metadata, manifests, raw appearances, merged definitions, relationship evidence, FTS behavior, and representative search results without relying on SQLite row numbers.

Exit check: every item in the incremental-indexing acceptance statement has an automated end-to-end test.

#### Session 9: Document, measure, and declare completion

Goal: make the finished behavior operable and ensure reuse provides real value without weakening correctness.

1. **Commit: Document the incremental lifecycle.** Update the command help, README, and indexing documentation with automatic planning, `--full`, fallback reasons, summaries, exit statuses, failure guarantees, temporary-file handling, and the distinction between stable definition identity and internal row numbers.
2. **Commit: Add deterministic work metrics.** Test the reported counts of reused and extracted translation units. Add a fixture large enough to verify that a one-source edit invokes extraction for only the affected subset; record timing only as diagnostic information, not as a brittle pass threshold.
3. **Commit: Mark incremental indexing complete.** Run the full test suite and the repository's installation check, record any remaining precompiled-header or module limitation, and update this roadmap section only when the acceptance matrix and clean-versus-incremental equivalence checks pass.

Exit check: the documented behavior matches the CLI, a forced full rebuild remains available, and incremental indexing is not marked complete until all correctness checks pass.

Acceptance: automated tests cover source edits, header edits shared by multiple translation units, compile-command changes, new and deleted files, removed definitions, merge conflicts, interrupted updates, version changes, stale-row removal, and equivalence between incremental and clean full indexes.

## Machine-readable output

Machine-readable output should build on the current stable result and score records before editor integration or other automation depends on an accidental text format.

### Define a versioned result format

Choose JSON or JSON Lines and define a schema version independent of the SQLite schema. Include rank, qualified and unqualified names, definition kind, stable identity, project-relative path, exact line, column, and byte ranges, total score, named score contributions, and index identity.

Specify how empty results, warnings, incomplete indexes, incompatible versions, and fatal errors are represented. Keep diagnostics off the structured standard-output stream unless the schema explicitly includes them.

### Add the command-line interface

Add an explicit option such as `--format json` while retaining the current human format as the default. Decide whether indexing summaries also receive a structured form and whether JSON Lines is useful for streaming large result sets.

Acceptance: the schema is documented, output parses with a standard JSON parser, field order is not treated as a compatibility promise, strings and paths are escaped correctly, exit statuses remain documented, and golden or structural tests cover success and failure cases.

### Compatibility policy

Document which fields are required, how additive fields are introduced, when the output schema version changes, and how consumers should handle unknown fields. Provide fixtures that editor or automation integrations can use without opening the internal SQLite database.

## Integrations and broader retrieval

After machine-readable output and incremental indexing are stable, evaluate editor integration, additional definition kinds, performance work, interactive use, and learned retrieval from observed workflows. Learned or fuzzy retrieval should add candidates without overriding strong literal and structural evidence.

Acceptance criteria for this stage should be based on recorded user searches and measured indexing or query costs rather than assumed needs.
