# Security policy

Report suspected vulnerabilities through [GitHub private vulnerability reporting](https://github.com/code-cartography/scalps/security/advisories/new). Do not open a public issue for a vulnerability or include sensitive details in an ordinary bug report.

Include the affected scalps version or commit, openSUSE Leap version, reproduction steps, expected impact, and any known workaround. Avoid attaching proprietary source code, compilation databases, indexes, credentials, or private paths unless the maintainers request them through the private report.

Before the first public release, only the current development revision is maintained. Beginning with 1.0.0, the latest released version will receive security fixes until a broader maintenance policy is published. Reports about unsupported environments are still useful when the same problem may affect the supported openSUSE Leap 16 environment.

Private vulnerability reporting must be enabled on the GitHub repository before its first public release.

## Compiler query allowlists

`scalps index` and `scalps status` accept an optional repeatable `--query-driver` allowlist so GCC-compatible compiler wrappers can report their effective target and system includes. This is a deliberate trust boundary:

- Querying is disabled unless the user passes `--query-driver`.
- Only the resolved, normalized path of a compilation-database driver is matched. Relative patterns are rejected.
- Authorized drivers run without a shell, with empty stdin, a timeout, and an output-size limit. Arbitrary project flags that could load plugins or redirect program search are not forwarded.
- An allowlist that matches no compilation command fails closed rather than appearing to enable discovery.
- Prefer the narrowest absolute glob that covers the intended wrappers. Broad patterns such as `/nix/store/**` or `/**` authorize any matching executable that later appears in a compilation database.
- `status` does not reuse stored query results from a previous run and does not re-run drivers unless the same class of allowlist is supplied again. Missing authorization yields unknown freshness instead of implicit execution.

Treat compilation databases and allowlist patterns as sensitive configuration: both influence which local executables scalps may run.
