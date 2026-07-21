# Release policy

scalps uses [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html). Run `scalps --version` to identify the executable.

For the first and later releases:

1. Update the CMake project version and openSUSE spec version together.
2. Run the supported-environment warning build, complete tests, installation test, and RPM build.
3. Starting with 1.0.0, update `CHANGELOG.md` with user-visible changes and upgrade notes.
4. Tag the reviewed commit as `<version>` and create the matching GitHub release with its source archive.
5. Confirm that GitHub Issues and private vulnerability reporting are enabled for `code-cartography/scalps`.
6. Build the openSUSE package from that archive and verify installation and removal through Zypper.

Semantic Versioning applies to the public command-line and machine-readable interfaces beginning with 1.0.0. The SQLite schema, extractor, ranking configuration, and future output schema retain their own compatibility versions. A scalps release may require an index rebuild when one of those internal versions changes, and release notes must say so.
