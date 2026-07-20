# Supported environment

The only supported build and runtime environment is openSUSE Leap 16.0 on x86-64. Other systems may work, but they are not accepted as supported combinations and CMake rejects configurations outside the versions below.

| Component | Supported version |
| --- | --- |
| Operating system | openSUSE Leap 16.0 |
| C and C++ compiler | GCC 15.x from Leap 16 |
| C++ language level | C++17 |
| LLVM and Clang | 19.1.x from Leap 16 |
| JsonCpp | 1.9.6 from Leap 16 |
| SQLite | 3.35 or newer from Leap 16, built with FTS5 |
| CMake | 3.20 or newer |

CMake checks the operating-system identity, GCC major version, LLVM and Clang minor version, JsonCpp version, SQLite version, FTS5 availability, and the presence of Clang's builtin headers. A failed check names the unsupported or missing component.

The LLVM and Clang 19.1 coupling is intentional and temporary. scalps links to Clang's C++ interface and uses its builtin headers, so a new LLVM or Clang minor version is not treated as an automatic compatible upgrade.

## Version upgrade process

An environment-version change requires all of the following in one change:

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
