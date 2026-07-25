#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "scalps/compilation_database.hxx"
#include "scalps/query_driver.hxx"

namespace scalps {

// One compilation command prepared for hashing, freshness planning, and
// extraction. Response files are expanded once. Optional query results are
// folded into clang_arguments together with scalps' resource directory.
struct PreparedCompilationCommand {
    // Recorded arguments after response-file expansion. The first entry is the
    // compiler driver from the compilation database.
    std::vector<std::string> expanded_arguments;

    // Deterministic arguments passed to the in-process Clang frontend:
    // expanded recorded arguments, then derived target and -isystem pairs from
    // a successful query when present, then -resource-dir. Insertions land
    // before a trailing `--` terminator when the recorded command has one.
    std::vector<std::string> clang_arguments;

    // Set when an authorized driver was queried for this command.
    std::optional<std::filesystem::path> resolved_driver;
    std::optional<CompilerQueryKey> query_key;
    std::optional<CompilerQueryResult> query_result;
};

// Expand @response files relative to command.directory. Throws
// std::runtime_error when expansion fails.
std::vector<std::string>
expand_response_files(const CompilationCommand &command);

// True when the argument vector names an explicit Clang/GCC target via
// -target or --target=.
bool has_explicit_target(const std::vector<std::string> &arguments);

// Build the final Clang argument vector. query may be nullopt when no driver
// was queried. resource_directory is always appended as -resource-dir=.
// Derived target and includes are inserted only when query is present; an
// explicit recorded target keeps precedence over the queried target.
std::vector<std::string> build_clang_arguments(
    const std::vector<std::string> &expanded_arguments,
    const CompilerQueryResult *query, std::string_view resource_directory);

// Expand the recorded command, optionally query an authorized driver, and
// construct clang_arguments. query_service may be null or have an empty
// allowlist, in which case no driver is executed. Authorized query failures
// throw QueryDriverError. Response-file expansion failures throw
// std::runtime_error.
PreparedCompilationCommand prepare_compilation_command(
    const CompilationCommand &command, CompilerQueryService *query_service,
    std::string_view resource_directory);

} // namespace scalps
