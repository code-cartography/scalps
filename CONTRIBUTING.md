# Contributing

scalps is a C++ definition search tool. Contributions should preserve accurate source ranges, complete and recoverable index replacement, explainable ranking, and deterministic results.

## The Golden Rule of Contribution

A human should always build and manually test changes before submitting a PR.

## Build prerequisites

Release validation uses openSUSE Leap 16 with GCC 15, CMake 3.20 or newer, LLVM and Clang 19.1.x development files with builtin headers, JsonCpp 1.9.6, and SQLite 3.35 or newer with FTS5 support. These are tested versions rather than an allowlist. Contributions may be developed on other compatible configurations, but maintainers do not promise to test or fix those configurations. The [supported-environment policy](docs/support.md) defines the complete maintenance policy, and the main [README](README.md) contains the basic build commands.

## Configure, build, and test

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The configured build exports `build/compile_commands.json`, which is also used by extraction fixtures. Run the complete test suite after changes that affect shared analysis, storage, indexing, or ranking because those parts deliberately use the same record and token rules.

Before submitting a change, run the checked warning configuration from a fresh build directory:

```sh
cmake --preset warnings
cmake --build --preset warnings
ctest --preset warnings
```

This enables the project's warning set for every C++ target and treats warnings as errors. The preset keeps those settings out of a developer's ordinary build directory.

Format changed C++ files with the repository's `.clang-format` configuration:

```sh
clang-format -i path/to/changed-file.cxx
```

Documentation in this repository is intentionally not hard-wrapped. Keep each prose paragraph and Markdown list item on one source line.

## Commit messages

Commit-message subjects and every line of the extended message must be no more than 72 characters. After staging the intended changes, use the repository helper and pass each body paragraph as a separate argument:

```sh
tools/commit \
    "Add validated commit message helper" \
    "Describe what changed and why in a concise paragraph."
```

The helper wraps body paragraphs, validates the complete message with the repository's `commit-msg` hook, and supplies the validated file to `git commit -F`. Use `tools/commit --print` with the same arguments to inspect the resulting message without creating a commit.

## Ranking changes

Start with a concrete query, expected qualified definition, actual rank, and score explanations from a `--verbose` search for the leading results. Determine whether the defect is candidate retrieval, token analysis, operation classification, structural scoring, lexical weighting, or stable ordering before changing the score configuration.

Prefer structural corrections over vocabulary additions. If vocabulary is still required, keep the rule narrow and support it with a real search case. Add focused tests for the changed component and a compact ranking fixture when the defect depends on realistic competitors.

Ranking configuration changes require a ranking-version bump. Changes to stored identifier tokens or extracted records require an extractor-version bump. SQLite layout changes require a schema-version bump. Update [Ranking](docs/ranking.md) and [Evaluation](docs/evaluation.md) when their recorded behavior or results change.

## Indexing changes

Do not infer Clang or SQLite behavior from an assumed interface; inspect the relevant library source or documented API before adding a call. Preserve the distinction between intentional exclusions and unexpected skipped project definitions.

An incomplete extraction or failed database operation must not replace a prior usable index. Tests for indexing changes should cover success, failure, rollback, stable identity, repeated header appearances, and conflicting records as appropriate.

## Reporting a useful search problem

Open ordinary bug, indexing, and ranking reports in the [GitHub issue tracker](https://github.com/code-cartography/scalps/issues). Follow the [security policy](SECURITY.md) instead when a report could describe a vulnerability.

Include the following information when describing a ranking or indexing problem:

- scalps commit or release identifier.
- Schema, extractor, and ranking-configuration versions from the index or error.
- Operating system, compiler, LLVM/Clang, and SQLite versions.
- The exact indexing and search commands.
- The query and expected qualified definition.
- Actual leading results with score explanations.
- Whether a clean full reindex reproduces the problem.
- A small public reproducer or compact copied definition records when possible.

Do not include proprietary source, compilation commands, paths, or index contents unless you are authorized to share them.
