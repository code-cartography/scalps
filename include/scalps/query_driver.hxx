#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scalps {

// Protocol version stored with queried command provenance. Bump when the
// query key, forwarded discovery arguments, or result shape changes.
inline constexpr int compiler_query_protocol_version = 1;

class QueryDriverError : public std::runtime_error {
public:
    explicit QueryDriverError(const std::string &message);
};

// A validated absolute allowlist glob. '*' matches within one path component;
// '**' may cross path separators.
struct QueryDriverPattern {
    std::string pattern;
};

// Validate one --query-driver pattern. Patterns must be absolute and may use
// only '*' and '**' as wildcards.
QueryDriverPattern parse_query_driver_pattern(std::string_view pattern);

// Resolve a compiler name or path from a compilation command.
// Paths containing a directory separator are made absolute against
// working_directory. Bare names are resolved through PATH. Existing paths are
// normalized with weakly_canonical when possible.
std::filesystem::path resolve_compiler_path(
    const std::string &compiler,
    const std::filesystem::path &working_directory);

// True when resolved_driver matches any allowlist pattern. Matching uses the
// resolved path and a remove-dots form so redundant '.' / '..' components do
// not defeat an absolute allowlist entry.
bool matches_query_driver_allowlist(
    const std::filesystem::path &resolved_driver,
    const std::vector<QueryDriverPattern> &patterns);

// Identity of one GCC-compatible compiler configuration query. Distinct keys
// are queried once per scalps invocation and cached for that run only.
struct CompilerQueryKey {
    std::filesystem::path resolved_driver;
    std::filesystem::path working_directory;
    std::string language;
    bool standard_includes = true;
    bool standard_cxx_includes = true;
    std::string target;
    std::string sysroot;
    std::string isysroot;
    std::string stdlib;
    // Reviewed multilib-selection options in command order.
    std::vector<std::string> multilib_options;

    bool operator==(const CompilerQueryKey &other) const;
    bool operator!=(const CompilerQueryKey &other) const {
        return !(*this == other);
    }

    // Stable fingerprint for diagnostics and later persistence.
    std::string fingerprint() const;
};

// Build a query key from a compilation command's argument vector. The first
// argument is the driver. arguments should already include response-file
// expansion when the original command used @files. source_file supplies a
// language when -x is absent.
//
// Returns nullopt when the command has no usable driver or language. The
// returned key's resolved_driver is left empty; callers resolve and authorize
// the driver separately so unauthorized compilers are never executed.
std::optional<CompilerQueryKey> make_compiler_query_key(
    const std::vector<std::string> &arguments,
    const std::filesystem::path &working_directory,
    const std::filesystem::path &source_file);

// Audited discovery arguments forwarded to the driver for -E -v probing.
// Specs, plugins, -B paths, and other project-controlled execution hooks are
// intentionally omitted.
std::vector<std::string>
discovery_arguments_for_query(const CompilerQueryKey &key);

// Authorization decision for one compiler name from a compilation command.
enum class DriverAuthorization {
    authorized,
    unauthorized,
    unresolved,
};

struct DriverAuthorizationResult {
    DriverAuthorization status = DriverAuthorization::unauthorized;
    std::filesystem::path resolved_driver;
    std::string message;
};

// Resolve the driver and check the allowlist. Does not execute the driver.
DriverAuthorizationResult authorize_compiler_driver(
    const std::string &compiler,
    const std::filesystem::path &working_directory,
    const std::vector<QueryDriverPattern> &patterns);

} // namespace scalps
