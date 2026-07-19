# scalps: C++ definition search prototype

## Project description

This project (scalps, short for scalpel search) is a local C++ code-search experiment built to answer a narrow question: given a short developer description such as `set line wrap mode`, can a search tool rank the intended C++ definition above closely related definitions in the same concern?

Existing embedding search has been useful for finding a likely file, but it has not reliably selected the requested definition. Fixed text windows can omit or mix definitions, while language-aware chunks still leave a dense embedding model to distinguish sibling operations such as `SetWrapMode`, `SetWrapIndentMode`, and `SetWrapVisualFlags`. Larger comments and concern-focused files do not solve that ranking problem consistently.

The prototype will treat a C++ definition, not a text window, as the primary search result. It will use Clang and the project's compilation database to extract qualified definitions and their source ranges. It will rank those definitions first with identifier and field-aware lexical evidence. Learned retrieval may add candidates for paraphrased queries, but it will not replace strong structural or literal evidence.

The first implementation will be a standalone C++ command-line program with two operations: `scalps index` and `scalps search`. It will use Clang LibTooling for source analysis and SQLite FTS5 for storage and lexical search. The first useful version only needs to index C++ function and method definitions and return concise human-readable results.

scalpel-editor is the first real project used to develop the tool. Small fixtures will cover extraction edge cases, while searches over scalpel-editor will show whether the tool is useful in practice. Models, performance work, incremental indexing, and integration with another search tool can wait until the model-free version produces worthwhile results.

## Goals

- Rank the definition of `Editor::SetWrapMode` first for `set line wrap mode` without arranging source around search-tool behavior or adding search-oriented comments.
- Return one result per C++ function or method definition, with the qualified name and exact source range visible.
- Distinguish closely related definitions through identifier shape, documentation, signature, and selected body evidence.
- Make every score explainable enough to diagnose why a result won.
- Produce stable results from a fixed index and query: repeated searches must return the same order.

## Non-goals

- Supporting languages other than C++.
- Replacing `rg`, Clang tooling, or compiler checks for exact proof of definitions and references.
- Inferring program behavior from incomplete or uncompilable source.
- Building an editor integration, interactive user interface, remote service, or multi-user database.
- Supporting repositories without a usable compilation database in the first version.
- Adding a model before the model-free tool proves useful.
- Measuring or optimizing performance before search quality is useful.
- Adding incremental indexing before full indexing works correctly.
- Preserving compatibility with another search tool's storage format.

## User workflow

Given a configured C++ project, a user builds an index and searches it:

```sh
scalps index \
    --compile-commands ../scalpel-editor/build \
    --project-root ../scalpel-editor
scalps search "set line wrap mode"
```

Search returns at most 10 definitions by default. Use `--limit <count>` to
change the displayed result count.

`--compile-commands` accepts either `compile_commands.json` or the directory
that contains it. The project root defaults to the directory where `scalps` is
run. Set `--project-root` when indexing a different checkout. Translation-unit
paths are resolved from their compile-command working directories, and commands
whose source files are missing, invalid, or outside the project root are
reported instead of being silently accepted.

`index` returns 0 only after a complete replacement is committed. It returns 1
when missing or invalid project commands, failed translation units, skipped
project definitions, or merge conflicts make the run incomplete. An incomplete
run reports its counts and diagnostics but does not create or replace the
index. Commands for source files deliberately outside the project root are
reported but do not make the project index incomplete. Command-line, loading,
and storage failures return 2.

A successful run ends with a summary like:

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
Index written: /work/project/.scalps/index.sqlite
```

A result includes the qualified name, kind, file, definition range, score, and
score contributions:

```text
1. Editor::SetWrapMode  method  scintilla/src/EditorWrapping.cxx:48:1-55:2
   score 31.00: identifier coverage 8.00, operation agreement 3.00, signature 20.00
```

The initial interface is the command-line output. Machine-readable output can be added when a working search pipeline gives it a concrete shape.

## Design principles

### Search definitions, not accidental windows

Each function or method definition receives a stable record derived from its Clang identity and spelled source location. A definition is indexed as one unit. Other definition kinds and child records can be considered after functions and methods work well.

### Let C++ structure decide C++ boundaries

The indexer reads `compile_commands.json` and runs Clang over translation units
with their actual compile options. It records declarations spelled in project
files and excludes compiler, standard-library, and external dependency
declarations. Repeated appearances of a header definition are merged by Clang
USR and source location.

Compiler-generated declarations without a written definition and function or
member-template instantiations are outside the initial index scope. They are
ignored rather than attributed to the current translation unit when Clang does
not provide a written filename.

A function created entirely by a macro has no contiguous written C++
definition range. The indexer excludes it intentionally, reports a deduplicated
warning at the expansion, and includes it in the macro-exclusion summary.
Catch-style test cases are the main example. A normal written function that
contains macro uses is still indexed, including macro-expanded type or body
endpoints when Clang can map the definition to one contiguous project-file
range.

`skipped project definitions` is reserved for eligible ordinary definitions
that should have been indexed but unexpectedly failed source-range or identity
validation. These skips are errors and prevent index replacement, as do parse
failures and merge conflicts. Intentional compiler, template-instantiation,
and macro exclusions do not make a complete index incomplete.

### Preserve distinct evidence fields

Each definition record stores at least:

- Clang USR and declaration kind.
- Qualified and unqualified names.
- Identifier tokens split from qualified, CamelCase, snake_case, and operator
  names. Phase 1 leaves this field empty; Phase 2 defines and applies the
  shared identifier-splitting rules used by both indexed definitions and
  queries.
- Signature and template parameters.
- Leading documentation attached to the definition.
- File path and exact spelled source range.
- Body text for definitions that have one.
- Names of directly called functions and referenced fields or types when Clang resolves them.

Names, documentation, signatures, relationships, bodies, and paths remain separate search fields. Combining them into one text blob would lose the weighting needed to distinguish a direct operation from a related implementation detail.

### Make literal evidence strong and specific

Query processing lowercases and tokenizes plain words, splits identifier-shaped input, and applies a small documented normalization set such as `wrap` / `wrapping`. It recognizes common operation forms including `set`, `get`, `is`, `add`, `delete`, `show`, and `hide` without inventing a broad synonym system.

Name scoring rewards query coverage and token order in the unqualified symbol
name. It penalizes extra symbol-name tokens while treating namespace and class
matches as separate, weaker evidence. Thus `SetWrapMode` should beat
`SetWrapIndentMode` for `set wrap mode`: both cover the query terms, but only
the latter adds `indent`. Qualified definition matches rank above incidental
mentions in another body.

### Keep results reproducible and inspectable

The same index, settings, and query must produce the same order. Ties use documented stable keys, and displayed results expose their score components.

## Architecture

### Indexer

A C++ LibTooling executable reads the compilation database and visits project declarations with Clang AST matchers. It extracts definition records, merges duplicate header appearances, and writes them in one transaction. The initial implementation may rebuild the complete index; incremental invalidation belongs later.

### Storage

SQLite owns definition metadata and an FTS5 index. The database schema is versioned. Index identity includes the source revision when available, compilation-database hash, extractor version, schema version, and ranking configuration.

Model storage is not part of the initial design.

### Candidate generation

The baseline candidate set is the union of:

- Field-aware FTS results.
- Identifier-token coverage results.
- Exact qualified or unqualified name results.

Candidate generation fetches more records than the requested display limit so the final ranker can compare sibling definitions.

### Final ranking

The first ranker is a documented weighted formula over:

- Exact and prefix name matches.
- Identifier token coverage.
- Extra identifier tokens not supported by the query.
- Operation-form agreement, such as query `show` and symbol token `Show`.
- Documentation and signature BM25 scores.
- Selected called-symbol and referenced-name matches.
- Lower-weight body and path scores.

Each lexical field contribution is scaled by the fraction of distinct query
tokens matched in that field. A strong one-token BM25 match therefore supports
but does not overwhelm fuller structural name evidence.

Start with simple weights that make structural and literal matches decisive. Keep the formula small enough that a poor result can be understood from its printed score components.

### Output

Human output is concise and score-aware. Errors and incomplete-index warnings are explicit.

## Evaluation

Small C++ fixtures cover extraction cases such as namespaces, sibling methods, overloads, inline definitions, and definitions in headers. scalpel-editor supplies the first useful searches:

- `set line wrap mode` should return `Editor::SetWrapMode` first.
- `find text in target` should return `Editor::SearchInTarget` near the top.
- `show an autocomplete list` should return `ScintillaBase::AutoCShow` near the top.

These examples guide development; they are not a formal benchmark. When a result is poor, inspect the extracted fields and score contributions instead of changing scalpel-editor's source to accommodate the tool.

The full 111-entry scalpel-editor compilation database passes indexing: all
translation units succeed, no project definitions are skipped, no definitions
conflict during merging, and a complete index containing 4,434 definitions is
written. The run reports 346 unique macro-generated exclusions, primarily
Catch test definitions.

With extractor version 4 and ranking configuration version 3, the model-free
rankings from that full index are 1 for `Editor::SetWrapMode`, 2 for
`Editor::SearchInTarget`, and 5 for `ScintillaBase::AutoCShow`.

## Roadmap

### Phase 1 - Extract C++ definitions with Clang

Build the LibTooling indexer. Read the compilation database, extract function and method definitions spelled in project files, attach leading documentation, compute exact source ranges, and merge repeated header appearances. Add SQLite schema creation and transactional full-index replacement.

Deliverable: `index` creates a database whose records point to the correct definitions.

Verification: focused fixtures cover namespaces, sibling methods, overloads, inline header definitions, comments, parse failures, and duplicate translation-unit appearances. Selected scalpel-editor records agree with its source locations.

#### Phase 1 commit plan

1. `build: add Clang and SQLite dependencies` ✅ Done

   Find the Clang, LLVM, and SQLite development packages with clear configuration errors, put the command-line code behind a library boundary, and generate a compilation database containing the extraction fixture.

2. `index: define extracted definition records` ✅ Done

   Add the internal definition record, including identity, names, declaration kind, written signature, documentation, source range, body, and resolved relationship names. Document and test the source-location conventions and stable identity fields.

3. `storage: create the versioned SQLite index` ✅ Done

   Add checked SQLite resource wrappers, create versioned metadata and definition tables with distinct evidence fields, and test insertion, retrieval, and transaction rollback. FTS population remains part of Phase 2.

4. `index: load and validate the compilation database` ✅ Done

   Accept the JSON file or its directory, normalize translation-unit paths, reject missing or unusable databases, and report missing source files and invalid commands. Define an explicit project-root rule so external source can be excluded consistently.

5. `index: extract function and method definitions with Clang` ✅ Done

   Visit written definitions, generate Clang USRs, capture names, signatures, documentation, bodies, exact spelled ranges, direct calls, and referenced fields or types, and report definitions whose source locations cannot be represented accurately. Leave identifier tokens empty until Phase 2 defines the shared splitting rules. Cover namespace functions, methods, overloads, templates, inline definitions, operators, and exclusions with fixtures.

6. `index: merge repeated definitions and report conflicts` ✅ Done

   Merge identical header appearances by USR and normalized spelled location, combine relationship fields in a stable order, and diagnose conflicting records instead of choosing one silently.

7. `storage: replace the complete index atomically` ✅ Done

   Write definitions and index identity in one full replacement, remove stale records only on success, and preserve the previous usable index after an extraction or database failure. Store the schema and extractor versions, compilation-database hash, ranking configuration version, and source revision when available.

8. `cli: run indexing and report completeness` ✅ Done

   Connect `scalps index` to loading, extraction, merging, and storage. Print useful counts, send file-specific diagnostics to standard error, return documented statuses for incomplete or failed indexes, and verify the resulting database end to end.

### Phase 2 - Implement the model-free ranker

Add query tokenization, C++ identifier splitting, operation-form classification, FTS5 fields, identifier coverage, unmatched-qualifier penalties, stable tie-breaking, and human output. Keep the score formula small and print every component.

Deliverable: structural and lexical search over definition records.

Verification: unit tests cover tokenization and each score component, repeated
searches are identical, and the full scalpel-editor index completes. The
motivating search ranks are recorded in the Evaluation section; improving them
remains separate ranking work.

#### Phase 2 commit plan

1. `search: define shared query and identifier analysis` ✅ Done

   Add one text-analysis module used by indexing and search. Specify and test
   lowercasing, plain-word tokenization, C++ qualifier and operator handling,
   CamelCase, acronym, snake_case, and digit boundaries, the small normalization
   table, and operation-form classification. Preserve the original query beside
   its ordered normalized tokens so later diagnostics can show what was
   searched without giving indexing and querying different splitting rules.

2. `index: populate normalized identifier tokens` ✅ Done

   Apply the shared identifier analysis to every merged definition before it is
   stored, replacing the Phase 1 empty-token placeholder. Keep token order and
   repetition rules explicit, bump the extractor version because the stored
   records change, and extend indexing and storage round-trip tests with
   qualified, CamelCase, snake_case, acronym, and operator names.

3. `storage: add the field-aware FTS5 index` ✅ Done

   Bump the schema version and add an FTS5 table whose columns keep names,
   documentation, signatures, relationship names, bodies, and paths distinct.
   Populate it during the same full-replacement transaction as the definition
   and identifier-token tables, fail clearly when SQLite lacks FTS5, and test
   replacement, rollback, stale-row removal, and schema-version rejection.

4. `search: retrieve structural and lexical candidates` ✅ Done

   Add storage queries whose candidate set is the deterministic union of exact
   qualified or unqualified names, identifier-token coverage, and field-aware
   FTS matches. Build FTS expressions from normalized tokens instead of treating
   user input as FTS syntax, collect the per-field match values needed by the
   ranker, deduplicate by definition identity, and cap an over-fetched pool only
   after all candidate sources have contributed. Test every source, punctuation
   in queries, duplicate candidates, and the pool boundary.

5. `rank: score structural name evidence` ✅ Done

   Introduce the versioned score configuration and an inspectable score record.
   Score exact and prefix name matches, identifier coverage, unsupported extra
   identifier tokens, and operation-form agreement. Keep positive and negative
   contributions separate, and add focused tests for every component and for
   sibling names such as `SetWrapMode` and `SetWrapIndentMode`.

6. `rank: add weighted lexical field evidence` ✅ Done

   Convert the FTS match values into separately reported contributions for
   documentation, signatures, direct calls, referenced fields and types,
   bodies, and paths. Give names and structural evidence decisive weights and
   body and path evidence lower weights. Test each field in isolation, combined
   scores, absent fields, and the ranking-configuration version change.

7. `search: rank results reproducibly` ✅ Done

   Join query analysis, candidate retrieval, and scoring behind the search
   library interface. Sort by total score and then documented stable definition
   keys, apply the display limit only after final ranking, and reject an empty
   normalized query or an index with incompatible identity metadata. Add tests
   proving that insertion order and repeated searches cannot change result
   order or score explanations.

8. `cli: return explainable search results` ✅ Done

   Replace the search placeholder with index opening, query execution, and
   concise human output containing rank, qualified name, kind, exact source
   range, total score, and every nonzero score contribution. Report missing,
   incomplete, or incompatible indexes as failures and cover argument handling,
   no-result output, limits, and errors end to end. Extend the fixture with
   closely related definitions and verify the three motivating searches,
   including identical output across repeated runs; finally run the same
   searches against a scalpel-editor index and inspect any score differences.

### Phase 3 - Try it on real work

Use scalps during scalpel-editor development and inspect the searches that help or fail. Fix extraction and ranking problems that occur in ordinary use. Add tests for useful cases as they are found.

Deliverable: a model-free tool that is useful enough to keep using.

Verification: the example searches work, failures remain visible, and results explain why they were ranked.

### After the model-free tool is useful

Decide from experience whether to add more definition kinds, machine-readable output, learned retrieval, performance work, incremental indexing, or integration with another tool. None of these are commitments in the initial prototype.

## Completion criteria

The initial prototype is complete when it extracts C++ function and method definitions with Clang, indexes their distinct evidence fields, and returns useful, explainable results for searches over scalpel-editor.

Source code must remain organized for readers. No completion criterion permits padding files, moving definitions to influence a chunk boundary, duplicating documentation, or adding comments written for a benchmark query.
