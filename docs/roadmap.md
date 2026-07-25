# Roadmap

## Trusted compiler configuration discovery

Compilation databases record the compiler command selected by the build system, but compiler wrappers may add arguments only when they execute. Nix compiler wrappers commonly inject glibc, C++ standard-library, GCC internal-header, target, sysroot, and toolchain paths that therefore do not appear in `compile_commands.json`.

Scalps currently passes the recorded arguments directly to an in-process Clang frontend. It does not execute the named compiler, so it cannot observe those wrapper additions. The robust solution is an opt-in, GCC-compatible compiler query facility similar to clangd's `--query-driver`.

The implementation should remain generic rather than parse Nix-specific wrapper files:

```text
compile_commands.json
        ↓ load and validate
RecordedCompilationCommand
        ↓ resolve and optionally query an authorized driver
EffectiveCompilationCommand
        ↓ hash, freshness planning, and extraction
ClangTool
```

Compilation-database loading should remain free of process execution. A separate preparation stage should decorate commands before extraction, command hashing, or freshness planning.

### User interface and trust boundary

`index` and `status` should accept a repeatable query-driver allowlist:

```text
scalps index --query-driver '/nix/store/**-gcc-wrapper-*/bin/g++'
scalps status --query-driver '/nix/store/**-gcc-wrapper-*/bin/g++'
```

Compiler querying must be disabled by default. Allowlist patterns must be absolute and should match the resolved, normalized compiler path. Bare compiler names in compilation commands should be resolved through `PATH` before matching. `*` should match within a path component, while `**` may cross path separators.

No executable named by a compilation database may run unless its resolved path matches the explicit allowlist. An allowlist supplied by the user that matches no compilation commands should be an error so the command does not falsely appear to have enabled discovery.

The driver must be invoked directly without a shell, with empty standard input, a bounded runtime, and a captured-output limit. It must run in the compilation command's working directory and inherit the current environment because compiler wrappers can depend on that environment. Exit failures, timeouts, and malformed output need distinct diagnostics.

### Query contract

Each distinct compiler-query key should run the GCC-compatible discovery commands once per scalps invocation:

```text
<driver> -E -v -x <language> -
<driver> -print-file-name=include
```

The key should contain the resolved driver, working directory, effective language, standard-include suppression flags, explicit target and sysroot options, standard-library selection, and a reviewed set of multilib-selection options.

Only an audited set of discovery-related arguments may be forwarded. Arbitrary project arguments such as compiler plugins, `-Xclang -load`, specifications files, or project-controlled program search paths could turn execution of an authorized compiler into execution of untrusted code.

The parser should extract and validate:

- the effective target reported by the driver;
- the ordered directories between the GCC-compatible system-include markers;
- the compiler builtin-header directory reported by `-print-file-name=include`.

Include directories must be absolute and normalized. Their reported order is semantically significant and must be preserved. The queried compiler's builtin-header directory should be removed from the discovered include list because scalps must continue using the builtin headers coupled to its embedded Clang frontend.

This contract recovers the target and system-header configuration needed by the frontend. It does not claim to reproduce arbitrary flags injected by every possible wrapper. Drivers that do not provide GCC-compatible discovery output remain unsupported unless a future query backend defines another explicit, testable protocol.

### Effective Clang commands

One component should construct the deterministic arguments passed to Clang:

1. Recorded arguments after response-file expansion.
2. The queried target when the recorded command has no explicit target.
3. Queried include directories as ordered `-isystem` pairs.
4. Scalps' configured Clang resource directory.

Derived arguments must be inserted before a `--` terminator. Explicit targets retain precedence. The existing resource-directory behavior remains independent from compiler querying.

### Hashing, persistence, and freshness

Derived arguments must participate in compilation-command identity rather than being appended only during extraction. The input-manifest and storage schema should be extended to record, for every translation unit:

- the recorded-command hash;
- the effective-command hash;
- the resolved queried-driver path, when present;
- the compiler-query protocol version;
- a hash of the derived target and ordered include list.

The effective-command hash should identify reusable translation-unit artifacts. A change in wrapper environment, resolved compiler, target, or discovered include list must therefore invalidate the affected translation units.

Compiler queries should be cached only within one invocation. Later `index` and `status` runs must query again so current wrapper behavior is compared with the stored configuration.

Freshness behavior should follow these rules:

- An unchanged recorded command and unchanged derived configuration are fresh.
- A changed query result makes only the affected translation units stale.
- If an index used compiler querying but `status` lacks current authorization to repeat it, freshness is unknown and the driver is not executed implicitly.
- A failed authorized query makes `status` unknown and makes `index` fail before staging or replacing an index.
- A prior queried index should not silently be replaced by an unqueried generation. Disabling discovery should require an explicit clean-rebuild decision.

### Sessions and commits

#### Session 1: contract and secure query core

1. `Stage trusted compiler configuration discovery`
   - Add the roadmap phase, supported GCC-compatible contract, trust boundary, and explicit non-goals.
2. `Add query-driver authorization and resolution`
   - Implement absolute glob validation, compiler resolution, canonical matching, query-key construction, and diagnostics.
3. `Query GCC-compatible compiler configuration`
   - Add bounded shell-free execution, output parsing, target validation, builtin-directory removal, per-run caching, and fake-driver tests proving that untrusted drivers are never executed.

#### Session 2: effective commands and extraction

1. `Prepare effective compilation commands`
   - Introduce an explicit prepared-command representation, centralize response-file expansion, and construct the final argument vector in one place.
2. `Apply queried toolchains during extraction`
   - Pass prepared arguments into the one-command Clang database while preserving resource-directory handling and explicit-target precedence.
3. `Extract through a hidden-include compiler wrapper`
   - Add an integration fixture whose header is available only through queried wrapper configuration, covering include order, target propagation, standard-include suppression, malformed output, process failure, timeout, and caching.

#### Session 3: persistence and incremental correctness

1. `Persist effective command provenance`
   - Bump the storage schema and input-manifest version, store recorded and effective hashes plus query fingerprints, and extend storage validation and corruption tests.
2. `Include queried configuration in freshness`
   - Add query-specific invalidation reasons and ensure a changed query result selectively re-extracts the commands that share it.
3. `Cover queried incremental index lifecycle`
   - Verify no-op reuse, changed query output, missing authorization, failed probes, multiple commands for one source, and preservation of the prior complete index after failures.

#### Session 4: command-line behavior and documentation

1. `Expose trusted query-driver options`
   - Add the repeatable option to `index`, `status`, help, diagnostics, and verbose summaries of resolved drivers and derived configuration.
2. `Cover query-driver CLI security and status`
   - Test unmatched patterns, bare compiler resolution, quoting, shell metacharacters, mixed queried and unqueried commands, freshness diagnostics, and exit statuses.
3. `Document compiler configuration discovery`
   - Update the README, indexing, installation, support, and security guidance, including the risks of broad allowlist globs and the need to authorize queries again for `status`.

#### Session 5: Nix verification

1. `Run tests through compiler-wrapper discovery`
   - Supply the build's exact wrapper path to the relevant extraction and CLI tests, re-enable the test suite in the flake package, and remove the obsolete statement that Nix package tests cannot run.
2. `Verify wrapped and explicit commands agree`
   - Compare indexes produced from wrapper-dependent commands with equivalent commands containing explicit toolchain arguments and require the complete existing and new test suites to pass in both supported and Nix builds.

### Acceptance criteria

- Existing behavior is unchanged without `--query-driver`.
- No executable from `compile_commands.json` runs without an explicit match against its resolved path.
- Wrapper-dependent extraction and CLI tests pass through the real Nix compiler wrapper.
- Changes to derived targets or include paths make `status` stale and selectively invalidate affected artifacts.
- Query failures never replace the prior complete index.
- Scalps' configured Clang resource directory remains authoritative.
- Documentation states that the facility supports GCC-compatible target and include discovery, not arbitrary wrapper emulation.

## Potential future enhancements 

Current scalps roughly works like this:

`query words → literal/identifier/FTS candidates → structural ranker → results`

Future retrieval could add another candidate source while keeping the existing ranker’s strong preference for exact names, matching operations, and structural evidence.

### Fuzzy retrieval

Fuzzy retrieval tolerates small differences between the query and indexed terms. Techniques could include edit distance, prefix matching, token similarity, or broader synonym normalization.

Examples:

- `serialise response` could find `SerializeResponse`
- `initialze parser` could survive the typo and find `InitializeParser`
- `completion popup` might find code using `autocomplete list`
- `disconnect client` might find `CloseConnection`

This would offer better typo tolerance and help when the user remembers an approximate name. It is comparatively simple, local, and explainable. Its main risk is producing many superficially similar candidates, especially in a large codebase.

### Learned retrieval

Learned retrieval uses examples of successful searches to recognize relationships not encoded in fixed rules. The roadmap’s phrase “from observed workflows” suggests collecting data such as:

- the query someone entered;
- which result they opened or accepted;
- unsuccessful queries followed by a revised query;
- recurring query-to-definition associations.

That information could support several implementations:

- Learn project-specific aliases, such as `dialog` → `Window` or `buffer` → `Document`.
- Train or tune a candidate-scoring model.
- Use embeddings to retrieve definitions whose descriptions or implementations express a similar idea with different words.
- Learn which fields are useful for particular kinds of query.

For example, after observing that developers searching for `refresh syntax colors` consistently choose `StyleNeeded`, the system could retrieve that definition even though few query words appear literally in its name.

This would offer broader natural-language matching and adaptation to a project’s vocabulary. The costs are greater complexity, training data requirements, reduced explainability, model storage and runtime expense, and possible privacy concerns around recording searches.

### Why they should only add candidates

The roadmap explicitly says these methods should not override strong literal and structural evidence. A likely design is:

```text
literal candidates ─┐
fuzzy candidates   ─┼─ union/deduplicate → existing evidence-based ranking
learned candidates ─┘
```

Thus, an exact `SetWrapMode` query should still strongly favor `SetWrapMode`. Fuzzy or learned retrieval would mainly rescue definitions that never entered today’s candidate set; it would not promote a vague model guess above an exact structural match.

In short: fuzzy retrieval handles approximate spelling and wording, while learned retrieval handles conceptual and project-specific vocabulary gaps. Both would primarily improve recall—the chance that the correct definition is considered at all—while the current ranker protects result precision. The roadmap wisely leaves their exact form open until real search failures and performance costs can be measured.
