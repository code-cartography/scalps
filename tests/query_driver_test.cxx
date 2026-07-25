#include "scalps/query_driver.hxx"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "query driver test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_executable(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    {
        std::ofstream stream(path);
        stream << contents;
        expect(stream.good(), "test executable is written");
    }
    expect(chmod(path.c_str(), 0755) == 0, "test executable is chmod +x");
}

void test_pattern_validation() {
    expect(scalps::parse_query_driver_pattern(
               "/nix/store/**-gcc-wrapper-*/bin/g++")
                   .pattern == "/nix/store/**-gcc-wrapper-*/bin/g++",
           "absolute globs with ** and * are accepted");
    expect(scalps::parse_query_driver_pattern("/usr/bin/g++").pattern ==
               "/usr/bin/g++",
           "absolute literal paths are accepted");

    auto rejects = [](std::string_view pattern, std::string_view text) {
        try {
            (void)scalps::parse_query_driver_pattern(pattern);
            return false;
        } catch (const scalps::QueryDriverError &error) {
            return std::string_view(error.what()).find(text) !=
                   std::string_view::npos;
        }
    };

    expect(rejects("g++", "absolute"), "relative patterns are rejected");
    expect(rejects("bin/g++", "absolute"),
           "relative multi-component patterns are rejected");
    expect(rejects("", "empty"), "empty patterns are rejected");
    expect(rejects("/usr/bin/g++?", "wildcards"),
           "unsupported glob metacharacters are rejected");
    expect(rejects("/usr/bin/[a-z]++", "wildcards"),
           "character classes are rejected");
}

void test_allowlist_matching(const fs::path &root) {
    const auto nested =
        root / "store" / "deep" / "abc-gcc-wrapper-1" / "bin" / "g++";
    fs::create_directories(nested.parent_path());
    std::ofstream(nested) << "driver\n";

    const auto double_star = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "store" / "**-gcc-wrapper-*" / "bin" / "g++")
                .generic_string()),
    };
    expect(scalps::matches_query_driver_allowlist(nested, double_star),
           "resolved driver matches absolute ** allowlist across directories");

    const auto dotted =
        root / "store" / "deep" / "abc-gcc-wrapper-1" / "bin" / "." / "g++";
    expect(scalps::matches_query_driver_allowlist(dotted, double_star),
           "remove-dots form still matches the allowlist");

    const auto other = root / "store" / "evil" / "bin" / "g++";
    expect(!scalps::matches_query_driver_allowlist(other, double_star),
           "non-matching drivers are rejected");

    const auto single_star = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "store" / "*-gcc-wrapper-*" / "bin" / "g++")
                .generic_string()),
    };
    expect(!scalps::matches_query_driver_allowlist(nested, single_star),
           "single * does not cross path separators");

    const auto shallow =
        root / "store" / "abc-gcc-wrapper-1" / "bin" / "g++";
    fs::create_directories(shallow.parent_path());
    std::ofstream(shallow) << "driver\n";
    expect(scalps::matches_query_driver_allowlist(shallow, single_star),
           "single * matches within one path component");
}

void test_compiler_resolution(const fs::path &root) {
    const auto bin = root / "path-bin";
    const auto driver = bin / "fake-cc";
    write_executable(driver, "#!/bin/sh\nexit 0\n");

    const auto previous_path = getenv("PATH");
    const std::string path_value =
        bin.string() +
        (previous_path == nullptr ? "" : std::string(":") + previous_path);
    expect(setenv("PATH", path_value.c_str(), 1) == 0, "PATH is updated");

    const auto resolved =
        scalps::resolve_compiler_path("fake-cc", root);
    expect(resolved == fs::weakly_canonical(driver),
           "bare compiler names resolve through PATH");

    const auto relative =
        scalps::resolve_compiler_path("./path-bin/fake-cc", root);
    expect(relative == fs::weakly_canonical(driver),
           "relative compiler paths resolve against the working directory");

    try {
        (void)scalps::resolve_compiler_path("missing-compiler-xyz", root);
        expect(false, "missing bare compilers should throw");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("PATH") !=
                   std::string_view::npos,
               "missing bare compilers report PATH failure");
    }

    if (previous_path == nullptr) {
        unsetenv("PATH");
    } else {
        setenv("PATH", previous_path, 1);
    }
}

void test_authorization(const fs::path &root) {
    const auto allowed = root / "allowed" / "bin" / "cc";
    write_executable(allowed, "#!/bin/sh\nexit 0\n");
    const auto denied = root / "denied" / "bin" / "cc";
    write_executable(denied, "#!/bin/sh\nexit 0\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "allowed" / "**").generic_string()),
    };

    const auto authorized = scalps::authorize_compiler_driver(
        allowed.string(), root, patterns);
    expect(authorized.status == scalps::DriverAuthorization::authorized,
           "allowlisted absolute drivers are authorized");
    expect(authorized.resolved_driver == fs::weakly_canonical(allowed),
           "authorization returns the resolved driver path");

    const auto unauthorized = scalps::authorize_compiler_driver(
        denied.string(), root, patterns);
    expect(unauthorized.status == scalps::DriverAuthorization::unauthorized,
           "non-allowlisted drivers are not authorized");
    expect(!unauthorized.resolved_driver.empty(),
           "unauthorized resolution still reports the resolved path");

    const auto disabled =
        scalps::authorize_compiler_driver(allowed.string(), root, {});
    expect(disabled.status == scalps::DriverAuthorization::unauthorized,
           "an empty allowlist disables querying");

    const auto unresolved = scalps::authorize_compiler_driver(
        "no-such-scalps-driver", root, patterns);
    expect(unresolved.status == scalps::DriverAuthorization::unresolved,
           "unresolvable drivers are reported distinctly");
}

void test_query_key_construction() {
    const fs::path directory = "/work/project";
    const fs::path source = "/work/project/src/main.cxx";

    const auto key = scalps::make_compiler_query_key(
        {"g++", "-c", "-m64", "-mabi=ms", "-nostdinc++", "--sysroot",
         "/sysroot", "-isysroot", "/isys", "--target=aarch64-linux",
         "--stdlib=libc++", "-plugin", "evil.so", "-specs=hack.specs",
         "-B", "/evil", "src/main.cxx"},
        directory, source);
    expect(key.has_value(), "a usable C++ command produces a query key");
    expect(key->language == "c++",
           "language is inferred from the source extension");
    expect(key->standard_includes, "standard includes remain enabled");
    expect(!key->standard_cxx_includes, "-nostdinc++ is recorded");
    expect(key->sysroot == "/sysroot", "--sysroot is recorded");
    expect(key->isysroot == "/isys", "-isysroot is recorded");
    expect(key->target == "aarch64-linux", "--target is recorded");
    expect(key->stdlib == "libc++", "--stdlib is recorded");
    expect(key->multilib_options ==
               std::vector<std::string>({"-m64", "-mabi=ms"}),
           "reviewed multilib options are recorded in order");
    expect(key->resolved_driver.empty(),
           "query-key construction does not resolve the driver");

    const auto explicit_language = scalps::make_compiler_query_key(
        {"clang", "-x", "c", "-c", "file.c"}, directory,
        "/work/project/file.c");
    expect(explicit_language.has_value() &&
               explicit_language->language == "c",
           "explicit -x overrides extension inference");

    const auto joined_language = scalps::make_compiler_query_key(
        {"clang", "-xc++-header", "-c", "file.h"}, directory,
        "/work/project/file.h");
    expect(joined_language.has_value() &&
               joined_language->language == "c++-header",
           "joined -x forms are accepted");

    const auto discovery = scalps::discovery_arguments_for_query(*key);
    expect(discovery.size() >= 2 && discovery[0] == "-x" &&
               discovery[1] == "c++",
           "discovery args begin with -x language");
    auto contains = [&](std::string_view item) {
        return std::find(discovery.begin(), discovery.end(), item) !=
               discovery.end();
    };
    expect(contains("-nostdinc++"),
           "discovery args forward standard-include suppression");
    expect(contains("--sysroot") && contains("/sysroot"),
           "discovery args forward sysroot");
    expect(contains("-m64") && contains("-mabi=ms"),
           "discovery args forward multilib options");
    expect(!contains("-plugin") && !contains("evil.so"),
           "discovery args never forward plugins");
    expect(!contains("-specs=hack.specs"),
           "discovery args never forward specs files");
    expect(!contains("-B") && !contains("/evil"),
           "discovery args never forward -B program paths");

    const auto empty = scalps::make_compiler_query_key(
        {}, directory, source);
    expect(!empty.has_value(), "empty commands produce no query key");

    const auto fingerprint_a = key->fingerprint();
    auto key_b = *key;
    key_b.multilib_options.push_back("-m32");
    expect(fingerprint_a != key_b.fingerprint(),
           "multilib changes alter the query-key fingerprint");
    expect(fingerprint_a == key->fingerprint(),
           "query-key fingerprints are stable");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <test-directory>\n";
        return 2;
    }

    const fs::path root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root);

    test_pattern_validation();
    test_allowlist_matching(root / "match");
    test_compiler_resolution(root / "resolve");
    test_authorization(root / "auth");
    test_query_key_construction();

    std::cout << "query driver authorization tests passed\n";
    return 0;
}
