# SPDX-License-Identifier: BlueOak-1.0.0

Name:           scalps
Version:        1.0.0
Release:        0
Summary:        Local C++ definition search tool
License:        BlueOak-1.0.0
URL:            https://github.com/code-cartography/scalps
Source0:        https://github.com/code-cartography/%{name}/archive/refs/tags/%{version}.tar.gz#/%{name}-%{version}.tar.gz
BuildRequires:  cmake >= 3.20
BuildRequires:  gcc-c++ >= 15
BuildRequires:  clang19-devel >= 19.1
BuildRequires:  llvm19-devel >= 19.1
BuildRequires:  pkgconfig(jsoncpp) = 1.9.6
BuildRequires:  sqlite3-devel >= 3.35

%description
scalps indexes C++ functions and methods with Clang and searches whole
definitions using deterministic structural and lexical ranking.

%prep
%autosetup

%build
%cmake
%cmake_build

%install
%cmake_install

%check
%ctest

%files
%license %{_docdir}/%{name}/LICENSE
%doc %{_docdir}/%{name}/README.md
%doc %{_docdir}/%{name}/context.md
%doc %{_docdir}/%{name}/machine-readable-output.md
%doc %{_docdir}/%{name}/fixtures/search-response-v1.json
%{_bindir}/scalps

%changelog
* Tue Jul 21 2026 code-cartography <code-cartography@users.noreply.github.com> - 1.0.0-0
- Initial package
