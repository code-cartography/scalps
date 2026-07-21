# Installation

The documented installation choices are a user-local CMake installation and an openSUSE RPM. Other compatible configurations may use the CMake installation, but the project does not maintain instructions for their system package managers. Direct system-wide installation with CMake is not recommended because those files are not owned by a system package manager.

## Build prerequisites

Install the release-tested build environment on openSUSE Leap 16:

```sh
sudo zypper install cmake gcc-c++ llvm19-devel clang19-devel jsoncpp-devel sqlite3-devel
```

`jsoncpp-devel` supplies the headers and link metadata used at build time. Installing scalps through Zypper records the matching JsonCpp runtime library dependency automatically; a user-local installation requires that runtime library to remain installed.

Configure, build, and test scalps before installing it:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## User-local installation

Install into the standard user-local prefix:

```sh
cmake --install build --prefix "$HOME/.local"
```

This installs the executable at `$HOME/.local/bin/scalps`, the README and machine-readable output specification below `$HOME/.local/share/doc/scalps`, the version 1 consumer fixture at `$HOME/.local/share/doc/scalps/fixtures/search-response-v1.json`, and the license. Add `$HOME/.local/bin` to `PATH` if the desktop or shell configuration has not already done so.

Repeat the install command to upgrade an existing user-local installation. Remove this installation with:

```sh
rm "$HOME/.local/bin/scalps"
rm "$HOME/.local/share/doc/scalps/LICENSE" "$HOME/.local/share/doc/scalps/README.md" "$HOME/.local/share/doc/scalps/machine-readable-output.md"
rm "$HOME/.local/share/doc/scalps/fixtures/search-response-v1.json"
rmdir --ignore-fail-on-non-empty "$HOME/.local/share/doc/scalps/fixtures"
rmdir --ignore-fail-on-non-empty "$HOME/.local/share/doc/scalps"
```

These commands remove only files owned by the current scalps install. Do not remove `$HOME/.local` itself because other applications may use it.

## openSUSE RPM

The RPM spec is maintained at `packaging/opensuse/scalps.spec`. It builds from a versioned source archive and uses the openSUSE CMake build, install, and test macros.

To build the current package from a committed checkout:

```sh
mkdir -p "$HOME/rpmbuild/SOURCES"
git archive --format=tar.gz --prefix=scalps-0.1.0/ \
    --output="$HOME/rpmbuild/SOURCES/scalps-0.1.0.tar.gz" HEAD
rpmbuild -ba packaging/opensuse/scalps.spec
```

Install the resulting local package through Zypper:

```sh
sudo zypper install "$HOME"/rpmbuild/RPMS/*/scalps-0.1.0-*.rpm
```

Zypper records the package's files and shared-library dependencies. Remove it, including `/usr/bin/scalps`, with:

```sh
sudo zypper remove scalps
```

The RPM includes the README, machine-readable output specification, and version 1 consumer fixture. It links to the openSUSE LLVM, Clang, JsonCpp, SQLite, and C++ runtime packages. It does not bundle copies of those libraries or Clang's builtin headers. The current `libclang-cpp19` package supplies both `libclang-cpp.so.19.1` and the builtin headers below `/usr/lib64/clang/19`.

There is no published openSUSE Build Service repository yet. Publishing and repository enrollment belong to the first public release.
