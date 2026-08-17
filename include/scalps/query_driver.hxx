#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <future>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace scalps {

// Protocol version stored with queried command provenance. Bump when the
// query key, forwarded discovery arguments, or result shape changes.
inline constexpr int compiler_query_protocol_version = 1;

// Bounds applied to every driver invocation.
inline constexpr unsigned compiler_query_timeout_seconds = 30;
inline constexpr std::size_t compiler_query_output_limit_bytes = 1 << 20;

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

// Result of a successful GCC-compatible configuration query.
struct CompilerQueryResult {
    std::string target;
    // Absolute, normalized include directories in reported order. The driver's
    // builtin-header directory reported by -print-file-name=include is removed
    // when present so scalps keeps using its embedded Clang resource dir.
    std::vector<std::filesystem::path> system_includes;
    std::filesystem::path builtin_include_directory;
};

// Parse the combined stdout/stderr of `<driver> -E -v -x <lang> -`.
// Throws QueryDriverError when markers are missing or include paths cannot be
// normalized. Target triples Clang does not understand are rejected.
CompilerQueryResult parse_compiler_query_output(
    std::string_view output, const std::filesystem::path &working_directory);

// Remove the driver's builtin include directory from system_includes when the
// path is absolute and present. Returns the builtin path when known.
std::filesystem::path remove_driver_builtin_includes(
    std::vector<std::filesystem::path> &system_includes,
    std::string_view print_file_name_include_output,
    const std::filesystem::path &working_directory);

// Per-invocation query service. Caches successful results and failures by key.
// Unauthorized drivers are not executed.
class CompilerQueryService {
public:
    explicit CompilerQueryService(std::vector<QueryDriverPattern> patterns);

    const std::vector<QueryDriverPattern> &patterns() const { return patterns_; }

    // Query configuration for key. key.resolved_driver must already be set to
    // an absolute authorized path. Throws QueryDriverError on execution,
    // timeout, output-limit, or parse failures. Returns nullopt when the
    // resolved driver is not authorized.
    std::optional<CompilerQueryResult> query(const CompilerQueryKey &key);

    // Number of compiler-query processes started. A successful key normally
    // starts two processes; an early failed probe may start only one.
    std::size_t execution_count() const;

private:
    CompilerQueryResult run_query(const CompilerQueryKey &key);

    std::vector<QueryDriverPattern> patterns_;
    std::unordered_map<std::string,
                       std::shared_future<CompilerQueryResult>> cache_;
    std::atomic<std::size_t> execution_count_ = 0;
    mutable std::mutex cache_mutex_;
};

// Low-level process helper used by CompilerQueryService and tests.
// Runs program with arguments in working_directory, empty stdin, inherited
// environment, bounded runtime, and a combined stdout/stderr capture limited
// to output_limit_bytes. arguments[0] should be the program path.
struct ProcessCapture {
    int exit_code = 0;
    bool timed_out = false;
    bool output_truncated = false;
    std::string output;
    std::string error_message;
};

ProcessCapture run_compiler_query_process(
    const std::filesystem::path &program,
    const std::vector<std::string> &arguments,
    const std::filesystem::path &working_directory,
    unsigned timeout_seconds = compiler_query_timeout_seconds,
    std::size_t output_limit_bytes = compiler_query_output_limit_bytes);

} // namespace scalps
