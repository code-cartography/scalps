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

## Machine-readable output — complete

Machine-readable search output was completed in July 2026. `scalps search --format json` now emits a documented version 1 document while human output remains the default. The standalone specification and representative consumer fixture are installed by CMake and included in the RPM. Automated checks cover the complete compact and verbose documents, string and numeric boundaries, clean output streams, existing human behavior and exit statuses, installed use, independent JSON parsing, and the JsonCpp runtime dependency.

The format is one JSON document produced by `scalps search --format json`. JsonCpp 1.9.6 from the supported openSUSE environment provides JSON values and serialization. JSON Lines is unnecessary for the current bounded result set, and structured `index` or `status` output remains outside this stage. The existing human-readable search format remains the default.

Version 1 uses a top-level object containing an output schema version, the query, and a `results` array. Compact results contain the one-based rank, qualified name, stable definition-kind name, normalized project-relative path, and exact one-based line and column for both ends of the source range. `--verbose` adds the complete index identity; an opaque stable result ID; the unqualified name; zero-based byte positions for the half-open source range; the total score; and every named structural and lexical score contribution, including zero values. Raw Clang identities remain internal. Numeric scores retain the stored `double` precision rather than the human format's two-decimal display rounding.

An empty search produces the same top-level object with an empty `results` array. `--verbose` requests the additional diagnostic fields in JSON and retains its existing human-output behavior. Warnings and fatal diagnostics remain on standard error. Argument errors, missing or incomplete indexes, incompatible versions, storage failures, and search failures retain exit status 2 and leave standard output empty rather than emitting a partial JSON document. Successful searches, including empty searches, retain exit status 0.

### Implementation sessions

Each session below is intended to fit in one coding-agent context window and end with a passing test suite. The commits establish the format before exposing it through the CLI, then close the compatibility and packaging work after the complete path can be exercised.

#### Session 1: Define the version 1 document and serializer

Goal: establish one testable serialization boundary without changing the command-line interface or human-readable output.

1. **Commit: Specify the version 1 search document.** Add machine-readable-output documentation that fixes the compact top-level envelope, required fields, field types, stable definition-kind spellings, range rules, verbose result ID, score contribution names, verbose index-identity fields, empty-result representation, and standard-output and standard-error contract. State that object field order is not part of the format and that consumers must ignore unknown fields.
2. **Commit: Add JsonCpp as a private build dependency.** Require the distribution-provided JsonCpp package in CMake, link it privately where the serializer is implemented, and add the openSUSE development and RPM build requirements. Keep JsonCpp types out of the public search, definition, and storage interfaces.
3. **Commit: Serialize complete search responses.** Introduce an output-format layer that converts a query and ranked `SearchResult` records into one compact JSON document followed by one newline, with an optional `IndexIdentity` for verbose output. Use explicit unsigned 64-bit JSON values for sizes and offsets, stable underscore-separated definition-kind names, and full `double` precision for verbose scores. Reject non-finite verbose scores rather than allowing a JSON writer fallback to change their meaning.

Exit check: focused serializer tests parse the document with JsonCpp and compare its structure and typed values; all existing CLI tests still observe byte-for-byte unchanged human output.

#### Session 2: Expose JSON through `scalps search`

Goal: add the format selection while preserving existing search behavior, diagnostics, and exit statuses.

1. **Commit: Parse the search output format.** Add `--format <human|json>` to search argument handling and help, default it to `human`, and reject missing or unknown format values. Let `--verbose` select additional diagnostic fields for JSON while retaining its existing human behavior. Keep `--format` unavailable to `index` and `status` until those commands have separately designed documents.
2. **Commit: Emit the JSON search envelope.** Load the complete index identity already validated for search, run the existing retrieval and ranking path unchanged, and send the results through the JSON serializer. Emit an empty `results` array instead of the human `No results.` message when no definition matches or the limit is zero.
3. **Commit: Preserve clean structured standard output.** Ensure every pre-search and search-operation failure is reported only on standard error and produces no JSON fragment. Add CLI coverage for missing queries, invalid format combinations, missing indexes, incomplete identity metadata, incompatible extractor and ranking versions, corrupt storage, successful results, and empty results in both formats.

Exit check: `scalps search --format json` always produces either one parseable document with exit status 0 or empty standard output with exit status 2, while all existing human-mode commands and tests remain unchanged.

#### Session 3: Cover the complete version 1 schema

Goal: prove that every promised field survives real CLI serialization with the correct type and value.

1. **Commit: Test compact and verbose result records end to end.** Extend the CLI fixture and structured assertions to cover a multi-line definition, a single-line definition, every stable definition kind, one-based lines and columns, one-based ranks, and the absence of diagnostic fields in compact output. Cover verbose opaque IDs, zero-based half-open byte ranges, present and absent source revisions, total scores, and all structural and lexical contributions including zero and negative values.
2. **Commit: Test JSON string and number boundaries.** Cover quotes, reverse slashes, control characters, non-ASCII names, and normalized project-relative paths without assuming their serialized escape spelling. Cover 64-bit offsets and sizes without narrowing and verify that locale settings cannot introduce non-JSON decimal formatting. Do not make object member order or insignificant whitespace part of any assertion.
3. **Commit: Add a reusable version 1 fixture.** Check in a representative JSON response for editor and automation development, validate it with the same structural test helper, and identify which values are illustrative rather than guaranteed for other indexes or ranking configurations.

Exit check: structural tests exercise every required version 1 field through the installed CLI-facing path, and the checked-in consumer fixture parses independently of object field order and whitespace.

#### Session 4: Document compatibility and declare completion

Goal: make the format safe for external consumers before integration work begins.

1. **Commit: Document machine-readable search output.** Update the README, command help, installation prerequisites, and dedicated format documentation with examples, stream separation, empty results, exit statuses, exact position conventions, score precision, `--verbose` interaction, index identity interpretation, and the scope decision that `index` and `status` remain human-readable.
2. **Commit: Define the output compatibility policy.** Mark every version 1 field as required, permit additive fields within version 1, require consumers to ignore unknown fields, and reserve a schema-version increase for removals, renames, type changes, meaning changes, or newly required consumer behavior. Keep the output schema version independent from storage, extractor, and ranking-configuration versions.
3. **Commit: Mark machine-readable search output complete.** Run the full test suite and installation check, verify the packaged executable links its JsonCpp runtime dependency, confirm the documented fixture matches the implemented schema, and update this roadmap section only when the complete acceptance statement passes.

Exit check: the installed executable and package expose the documented JSON search format, existing human output remains compatible, and integrations can consume the documented fixture without opening the SQLite index.

Acceptance: the schema is documented independently of the SQLite schema; output parses with JsonCpp and another standard JSON parser; field order and escape spelling are not compatibility promises; strings, paths, identities, ranges, 64-bit integers, scores, and empty results are represented correctly; warnings and errors cannot corrupt structured standard output; existing exit statuses and human output remain stable; and fixtures cover the complete required document.

## Integrations and broader retrieval

### Definition-aware source context — complete

Definition-aware context was completed in July 2026. `scalps context` resolves an exact qualified name, reports overload ambiguity, optionally selects by project-relative file and starting line, and prints whole neighboring definitions from the same file. Attached documentation ranges survive incremental artifacts and merged storage, while current source bytes must match the stored input hash before any output is written.

Automated coverage includes comment and no-comment extraction, storage round trips, exact-name and neighbor ordering, overload selection, source preservation, shared-header hashes, stale and missing files, invalid ranges, incompatible indexes, CLI failures without partial output, and the installed executable.

Future work can evaluate editor integration, additional definition kinds, performance work, interactive use, and learned retrieval from observed workflows. Learned or fuzzy retrieval should add candidates without overriding strong literal and structural evidence.

Acceptance criteria for this stage should be based on recorded user searches and measured indexing or query costs rather than assumed needs.
