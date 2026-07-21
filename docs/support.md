# Supported environment

scalps releases are built and tested on openSUSE Leap 16.0 on x86-64. This is the only configuration the maintainers commit to supporting. Other compatible operating systems and toolchains may configure, build, and run scalps, but the project does not promise to test them or fix problems limited to them.

| Component | Release-tested version |
| --- | --- |
| Operating system | openSUSE Leap 16.0 |
| C and C++ compiler | GCC 15.x from Leap 16 |
| C++ language level | C++17 |
| LLVM and Clang | 19.1.x from Leap 16 |
| JsonCpp | 1.9.6 from Leap 16 |
| SQLite | 3.35 or newer from Leap 16, built with FTS5 |
| CMake | 3.20 or newer |

The normal CMake configuration does not reject an operating system or compiler merely because it differs from the release-tested configuration. It checks the actual build requirements: C++17, LLVM and Clang 19.1.x, JsonCpp 1.9.6, SQLite 3.35 or newer with FTS5, Clang's builtin headers, and linker support for position-independent executables. A missing requirement remains a configuration error.

The LLVM and Clang 19.1 coupling is intentional and temporary. scalps links to Clang's C++ interface and uses its builtin headers, so a new LLVM or Clang minor version is not treated as an automatic compatible upgrade.

Reports and portability changes from other configurations are welcome when they preserve the release-tested build, but acceptance does not add that configuration to the project's maintenance commitment.

## Tested-environment and dependency changes

A change to the release-tested environment or a required dependency requires all of the following in one change:

1. Update the CMake version checks and package diagnostics.
2. Update the openSUSE RPM build requirements and verify its generated runtime dependencies.
3. Configure and build with strict warnings in the new environment.
4. Run the complete test suite, including the installed-executable indexing test.
5. Build the RPM and run its `%check` section in a clean Leap 16 build environment.
6. Update this policy and installation documentation.

If an LLVM or Clang change alters extracted records, the extractor version must also be increased and existing indexes must be rebuilt. SQLite storage changes similarly require the schema version and compatibility checks to be reviewed.

The strict local check is:

```sh
cmake --preset warnings
cmake --build --preset warnings
ctest --preset warnings
```

The openSUSE RPM provides the reproducible system-package check. Its optimized production build invokes the same complete CTest suite before producing a package. Strict warnings remain a separate Debug check because GCC 15's optimized builds emit a `-Wnonnull` diagnostic from the Clang 19 headers; treating that external-header diagnostic as a release-build error would prevent packaging otherwise valid code.
