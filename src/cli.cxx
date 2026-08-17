#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "scalps/cli.hxx"
#include "scalps/compilation_database.hxx"
#include "scalps/context.hxx"
#include "scalps/definition.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/extraction.hxx"
#include "scalps/index_lock.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/indexing.hxx"
#include "scalps/merge.hxx"
#include "scalps/output_format.hxx"
#include "scalps/query_driver.hxx"
#include "scalps/search.hxx"
#include "scalps/storage.hxx"

namespace scalps {
namespace {

constexpr std::string_view default_compile_commands =
    "build/compile_commands.json";
constexpr std::string_view default_index = ".scalps/index.sqlite";
constexpr std::size_t default_display_limit = 10;
constexpr int complete_status = 0;
constexpr int incomplete_status = 1;
constexpr int failure_status = 2;

enum class SearchOutputFormat { human, json };

void print_help(std::ostream &output) {
    output << "Usage:\n"
              "  scalps index [--compile-commands <path>] "
              "[--project-root <path>] [--index <path>] "
              "[--query-driver <pattern>]... [-j <count>|--jobs <count>] "
              "[--full] [-v|--verbose]\n"
              "  scalps status [--compile-commands <path>] "
              "[--project-root <path>] [--index <path>] "
              "[--query-driver <pattern>]...\n"
              "  scalps search [--index <path>] [--limit <count>] "
              "[--format <human|json>] [-v|--verbose] <query>\n"
              "  scalps context [--index <path>] [--project-root <path>] "
              "[--before <count>] [--after <count>] [--file <path>] "
              "[--line <line>] <qualified-name>\n"
              "  scalps --help\n"
              "  scalps --version\n"
              "\n"
              "Commands:\n"
              "  index   Index C++ definitions from a compilation database.\n"
              "  status  Check whether the index inputs have changed.\n"
              "  search  Search the indexed definitions.\n"
              "  context Print exact source for one definition and optional "
              "neighbors.\n"
              "\n"
              "Index and status options:\n"
              "  --query-driver <pattern>  Authorize GCC-compatible compiler "
              "configuration discovery. Repeatable.\n"
              "  <pattern> may be an absolute path glob ('*' one component, "
              "'**' across separators), the keyword 'auto' (exact compilers "
              "from the compilation database), or 'none' (disable discovery, "
              "including automatic Nix store authorization).\n"
              "  Patterns are also read from <project-root>/.scalps/"
              "query-driver (one entry per line; '#' starts a comment).\n"
              "  When every compilation driver resolves under /nix/store/ and "
              "no patterns are configured, scalps authorizes those exact "
              "drivers automatically and prints a note.\n"
              "  Bare compiler names resolve through PATH before matching. "
              "An allowlist that matches no compilation command is an "
              "error.\n"
              "  status reuses the same configuration sources as index. "
              "Disabling discovery after a queried index requires "
              "index --full without query authorization.\n"
              "\n"
              "Index options:\n"
              "  -j, --jobs <count>  Extract translation units with this "
              "many jobs (default: available hardware threads).\n"
              "  --full  Rebuild without reusing translation-unit "
              "artifacts.\n"
              "  -v, --verbose  Include non-fatal indexing warnings and "
              "detailed summaries.\n"
              "  Indexing automatically reuses unaffected translation units "
              "when safe.\n"
              "  A current index reports 'Index unchanged' without "
              "replacing it.\n"
              "  Missing or incompatible reuse data causes a clean rebuild.\n"
              "  Default completion reports refresh time and the index path; "
              "verbose adds work, generation, and query-configuration "
              "summaries.\n"
              "  Failed updates leave the previous complete index in place.\n"
              "  Only one index process may refresh a given index path; a "
              "second exits with 'indexing already in progress'.\n"
              "  status, search, and context report when a refresh is "
              "active instead of using the previous generation as current.\n"
              "  Coordination uses a persistent sidecar lock beside the "
              "index (index.sqlite.lock); an unlocked leftover file is "
              "harmless.\n"
              "\n"
              "Search options:\n"
              "  --format <human|json>  Select search output (default: "
              "human).\n"
              "  -v, --verbose  Include score explanations or JSON "
              "diagnostics.\n"
              "  JSON writes one complete document to stdout; diagnostics "
              "use stderr.\n"
              "  --format applies only to search; index and status remain "
              "human-readable.\n"
              "\n"
              "Context options:\n"
              "  --project-root <path>  Resolve indexed source paths from "
              "this directory.\n"
              "  --before <count>  Include preceding definitions in the "
              "same file.\n"
              "  --after <count>  Include following definitions in the same "
              "file.\n"
              "  --file <path>  Select an exact-name match by project-relative "
              "file.\n"
              "  --line <line>  Select an exact-name match by starting line.\n"
              "\n"
              "Defaults:\n"
              "  compilation database: "
           << default_compile_commands << "\n"
           << "  project root: working directory\n"
           << "  index: " << default_index << "\n"
           << "  search result limit: " << default_display_limit << "\n"
           << "\n"
           << "Index exit statuses:\n"
           << "  0  A complete index is available, newly written or "
              "unchanged.\n"
           << "  1  Indexing was incomplete; no index was written.\n"
           << "  2  The command or indexing operation failed, including "
              "when another index is already in progress.\n"
           << "\n"
           << "Status exit statuses:\n"
           << "  0  The index is fresh.\n"
           << "  1  The index is stale, or indexing is in progress.\n"
           << "  2  Freshness is unknown or the check failed.\n"
           << "\n"
           << "Search exit statuses:\n"
           << "  0  Results were printed or no definitions matched.\n"
           << "  2  Arguments, the index, an active refresh, or the search "
              "operation failed.\n"
           << "\n"
           << "Context exit statuses:\n"
           << "  0  Definition context was printed.\n"
           << "  2  Arguments, selection, source, an active refresh, or the "
              "operation failed.\n";
}

int report_error(std::ostream &error, std::string_view message) {
    error << "scalps: error: " << message << "\n"
          << "Try 'scalps --help' for usage.\n";
    return failure_status;
}

int report_failure(std::ostream &error, std::string_view message) {
    error << "scalps: error: " << message << '\n';
    return failure_status;
}

void report_compilation_command_diagnostics(
    std::ostream &error,
    const std::vector<CompilationCommandDiagnostic> &diagnostics,
    bool include_warnings = true) {
    for (const auto &diagnostic : diagnostics) {
        const auto is_warning =
            diagnostic.issue == CompilationCommandIssue::external_source;
        if (is_warning && !include_warnings) {
            continue;
        }
        const auto level = is_warning ? "warning" : "error";
        error << "scalps: " << level << ": compilation command "
              << diagnostic.command_index + 1 << " (" << diagnostic.file
              << "): " << diagnostic.message << '\n';
    }
}

void report_extraction_diagnostics(
    std::ostream &error, const std::vector<ExtractionDiagnostic> &diagnostics) {
    for (const auto &diagnostic : diagnostics) {
        error << "scalps: error: " << diagnostic.file;
        if (diagnostic.line != 0) {
            error << ':' << diagnostic.line;
            if (diagnostic.column != 0) {
                error << ':' << diagnostic.column;
            }
        }
        error << ": " << diagnostic.message;
        if (!diagnostic.translation_unit.empty() &&
            diagnostic.translation_unit != diagnostic.file) {
            error << " [translation unit " << diagnostic.translation_unit
                  << ']';
        }
        error << '\n';
    }
}

void report_extraction_exclusions(
    std::ostream &error, const std::vector<ExtractionExclusion> &exclusions) {
    for (const auto &exclusion : exclusions) {
        error << "scalps: warning: " << exclusion.file;
        if (exclusion.line != 0) {
            error << ':' << exclusion.line;
            if (exclusion.column != 0) {
                error << ':' << exclusion.column;
            }
        }
        switch (exclusion.reason) {
        case ExtractionExclusionReason::macro_generated_definition:
            error << ": excluded macro-generated definition '"
                  << exclusion.qualified_name
                  << "': no contiguous written C++ definition range\n";
            break;
        }
    }
}

void report_extraction_progress(std::ostream &error,
                                const ExtractionProgress &progress) {
    error << "Indexing " << progress.translation_unit << '/'
          << progress.translation_unit_count << ": " << progress.project_file
          << '\n'
          << std::flush;
}

void report_finalizing(std::ostream &error) {
    error << "Finalizing...\n" << std::flush;
}

void report_merge_diagnostics(std::ostream &error,
                              const std::vector<MergeDiagnostic> &diagnostics) {
    for (const auto &diagnostic : diagnostics) {
        error << "scalps: error: " << diagnostic.identity.file << '@'
              << diagnostic.identity.begin_byte_offset << " ("
              << diagnostic.identity.usr << "): " << diagnostic.message;
        if (!diagnostic.translation_units.empty()) {
            error << "; translation units:";
            for (const auto &translation_unit : diagnostic.translation_units) {
                error << ' ' << translation_unit;
            }
        }
        error << '\n';
    }
}

std::string format_index_duration(
    std::chrono::steady_clock::duration duration) {
    std::ostringstream formatted;
    formatted.imbue(std::locale::classic());
    formatted.setf(std::ios::fixed, std::ios::floatfield);
    formatted.precision(2);
    formatted << std::chrono::duration<double>(duration).count();
    return formatted.str();
}

void print_index_refreshed(std::ostream &output,
                           std::chrono::steady_clock::duration duration) {
    output << "Refreshed in: " << format_index_duration(duration)
           << " seconds\n";
}

void print_index_summary(std::ostream &output,
                         const LoadedCompilationDatabase &database,
                         const ExtractionResult &extraction,
                         const MergeResult &merge,
                         std::chrono::steady_clock::duration duration) {
    output << "Indexing summary:\n"
           << "  compilation commands: " << database.commands.size()
           << " accepted of " << database.total_command_count << "\n"
           << "  translation units: " << extraction.successful_translation_units
           << " successful, " << extraction.failed_translation_units
           << " failed of " << extraction.attempted_translation_units << "\n"
           << "  extracted appearances: " << merge.input_appearances << "\n"
           << "  repeated appearances: " << merge.repeated_appearances << "\n"
           << "  ignored compiler-generated project definitions: "
           << extraction.ignored_compiler_generated_definitions << "\n"
           << "  ignored project template instantiations: "
           << extraction.ignored_template_instantiations << "\n"
           << "  excluded macro-generated definitions: "
           << extraction.excluded_macro_generated_definitions << "\n"
           << "  skipped project definitions: "
           << extraction.skipped_definitions << "\n"
           << "  conflicting definitions: " << merge.conflicting_definitions
           << "\n"
           << "  merged definitions: " << merge.definitions.size() << "\n"
           << "  elapsed time: " << format_index_duration(duration)
           << " seconds\n";
}

void print_incremental_work_summary(
    std::ostream &output, const IncrementalUpdatePlan &plan,
    const ExtractionResult *extraction = nullptr) {
    output << "Incremental work:\n"
           << "  reused translation units: " << plan.reusable.size() << '\n'
           << "  re-extracted translation units: "
           << plan.reextract.size() + plan.changed.size() << '\n'
           << "  added translation units: " << plan.added.size() << '\n'
           << "  removed translation units: " << plan.removed.size() << '\n';
    if (extraction == nullptr) {
        return;
    }
    output << "  extraction attempts: "
           << extraction->successful_translation_units << " successful, "
           << extraction->failed_translation_units << " failed of "
           << extraction->attempted_translation_units << '\n'
           << "  appearances extracted this run: "
           << extraction->appearances.size() << '\n'
           << "  ignored compiler-generated project definitions this run: "
           << extraction->ignored_compiler_generated_definitions << '\n'
           << "  ignored project template instantiations this run: "
           << extraction->ignored_template_instantiations << '\n'
           << "  excluded macro-generated definitions this run: "
           << extraction->excluded_macro_generated_definitions << '\n'
           << "  skipped project definitions this run: "
           << extraction->skipped_definitions << '\n';
}

void print_incremental_generation_summary(
    std::ostream &output, const LoadedCompilationDatabase &database,
    const IndexInputManifest &manifest, const MergeResult &merge,
    std::chrono::steady_clock::duration duration) {
    output << "Indexing summary:\n"
           << "  compilation commands: " << database.commands.size()
           << " accepted of " << database.total_command_count << '\n'
           << "  translation units in complete generation: "
           << manifest.translation_units.size() << '\n'
           << "  extracted appearances: " << merge.input_appearances << '\n'
           << "  repeated appearances: " << merge.repeated_appearances << '\n'
           << "  conflicting definitions: " << merge.conflicting_definitions
           << '\n'
           << "  merged definitions: " << merge.definitions.size() << '\n'
           << "  elapsed time: " << format_index_duration(duration)
           << " seconds\n";
}

// True when at least one accepted command's resolved driver matches patterns.
// Does not execute drivers.
bool allowlist_matches_any_command(
    const LoadedCompilationDatabase &database,
    const std::vector<QueryDriverPattern> &patterns) {
    for (const auto &command : database.commands) {
        try {
            const auto expanded = expand_response_files(command);
            if (expanded.empty()) {
                continue;
            }
            const auto authorization = authorize_compiler_driver(
                expanded.front(), command.directory, patterns);
            if (authorization.status == DriverAuthorization::authorized) {
                return true;
            }
        } catch (const std::exception &) {
            // Response-file expansion failures are reported during preparation.
        }
    }
    return false;
}

bool is_nix_store_path(const std::filesystem::path &path) {
    const auto text = path.generic_string();
    return text.rfind("/nix/store/", 0) == 0;
}

// Exact absolute patterns for every distinct resolved driver in the database.
// Does not execute drivers.
std::vector<QueryDriverPattern> exact_driver_patterns_for_database(
    const LoadedCompilationDatabase &database) {
    std::set<std::string> seen;
    std::vector<QueryDriverPattern> patterns;
    for (const auto &command : database.commands) {
        try {
            const auto expanded = expand_response_files(command);
            if (expanded.empty()) {
                continue;
            }
            const auto resolved =
                resolve_compiler_path(expanded.front(), command.directory);
            const auto text = resolved.generic_string();
            if (!text.empty() && seen.insert(text).second) {
                patterns.push_back(parse_query_driver_pattern(text));
            }
        } catch (const std::exception &) {
            // Unresolvable compilers are skipped; unmatched allowlists fail
            // later if nothing remains.
        }
    }
    return patterns;
}

bool every_resolved_driver_is_nix_store(
    const LoadedCompilationDatabase &database) {
    bool saw_driver = false;
    for (const auto &command : database.commands) {
        try {
            const auto expanded = expand_response_files(command);
            if (expanded.empty()) {
                continue;
            }
            const auto resolved =
                resolve_compiler_path(expanded.front(), command.directory);
            saw_driver = true;
            if (!is_nix_store_path(resolved)) {
                return false;
            }
        } catch (const std::exception &) {
            return false;
        }
    }
    return saw_driver;
}

std::vector<std::string>
load_query_driver_config_entries(const std::filesystem::path &project_root) {
    const auto config_path = project_root / ".scalps" / "query-driver";
    std::error_code error;
    if (!std::filesystem::is_regular_file(config_path, error)) {
        return {};
    }
    std::ifstream input(config_path);
    if (!input) {
        throw std::runtime_error("cannot read query-driver config '" +
                                 config_path.string() + "'");
    }
    std::vector<std::string> entries;
    std::string line;
    while (std::getline(input, line)) {
        const auto comment = line.find('#');
        if (comment != std::string::npos) {
            line.resize(comment);
        }
        const auto begin = line.find_first_not_of(" \t\r");
        if (begin == std::string::npos) {
            continue;
        }
        const auto end = line.find_last_not_of(" \t\r");
        entries.push_back(line.substr(begin, end - begin + 1));
    }
    return entries;
}

// Merge CLI entries with optional project config, expand "auto", and apply the
// Nix store default when appropriate. "none" disables all discovery.
struct ResolvedQueryDrivers {
    std::vector<QueryDriverPattern> patterns;
    bool disabled = false;
    bool used_config = false;
    bool used_auto = false;
    bool used_nix_default = false;
};

ResolvedQueryDrivers resolve_query_driver_authorization(
    const std::vector<std::string> &cli_entries,
    const std::filesystem::path &project_root,
    const LoadedCompilationDatabase &database, std::ostream &error) {
    ResolvedQueryDrivers resolved;
    std::vector<std::string> entries = cli_entries;
    if (entries.empty()) {
        entries = load_query_driver_config_entries(project_root);
        resolved.used_config = !entries.empty();
    }

    bool want_auto = false;
    std::vector<QueryDriverPattern> explicit_patterns;
    for (const auto &entry : entries) {
        if (entry == "none") {
            if (entries.size() != 1) {
                throw QueryDriverError(
                    "query-driver 'none' cannot be combined with other "
                    "patterns");
            }
            resolved.disabled = true;
            return resolved;
        }
        if (entry == "auto") {
            want_auto = true;
            continue;
        }
        explicit_patterns.push_back(parse_query_driver_pattern(entry));
    }

    if (want_auto) {
        resolved.used_auto = true;
        auto exact = exact_driver_patterns_for_database(database);
        if (exact.empty()) {
            throw QueryDriverError(
                "query-driver 'auto' found no resolvable compilers in the "
                "compilation database");
        }
        resolved.patterns.insert(resolved.patterns.end(),
                                 std::make_move_iterator(exact.begin()),
                                 std::make_move_iterator(exact.end()));
    }
    resolved.patterns.insert(resolved.patterns.end(),
                             explicit_patterns.begin(),
                             explicit_patterns.end());

    if (resolved.patterns.empty() &&
        every_resolved_driver_is_nix_store(database)) {
        resolved.patterns = exact_driver_patterns_for_database(database);
        if (!resolved.patterns.empty()) {
            resolved.used_nix_default = true;
            error << "scalps: note: authorizing Nix store compilers for "
                     "configuration discovery:\n";
            for (const auto &pattern : resolved.patterns) {
                error << "  " << pattern.pattern << '\n';
            }
            error << "scalps: note: add patterns to .scalps/query-driver or "
                     "pass --query-driver to configure this explicitly; "
                     "use --query-driver none to disable.\n";
        }
    }

    // Drop duplicate patterns while preserving order.
    std::set<std::string> seen;
    std::vector<QueryDriverPattern> unique;
    unique.reserve(resolved.patterns.size());
    for (auto &pattern : resolved.patterns) {
        if (seen.insert(pattern.pattern).second) {
            unique.push_back(std::move(pattern));
        }
    }
    resolved.patterns = std::move(unique);
    return resolved;
}

void report_missing_query_driver_hint(
    std::ostream &error, const ExtractionResult &extraction,
    bool query_authorization_enabled) {
    if (query_authorization_enabled ||
        extraction.failed_translation_units == 0) {
        return;
    }
    const bool missing_header = std::any_of(
        extraction.diagnostics.begin(), extraction.diagnostics.end(),
        [](const auto &diagnostic) {
            return diagnostic.message.find("file not found") !=
                   std::string::npos;
        });
    if (!missing_header) {
        return;
    }
    error << "scalps: note: missing headers often mean compiler wrappers "
             "inject include paths that are absent from compile_commands."
             "\n"
             "  On Nix, re-run from the project build environment (for "
             "example `nix develop`) so package includes are visible, or "
             "write .scalps/query-driver with 'auto' or absolute driver "
             "paths.\n";
}

// Run every authorized query before indexing begins. This keeps driver-query
// failures distinct from translation-unit extraction failures while priming
// the per-invocation cache used by freshness and extraction.
void preflight_authorized_compiler_queries(
    const LoadedCompilationDatabase &database,
    CompilerQueryService &query_service) {
    for (const auto &command : database.commands) {
        try {
            const auto expanded = expand_response_files(command);
            if (expanded.empty()) {
                continue;
            }
            const auto authorization = authorize_compiler_driver(
                expanded.front(), command.directory, query_service.patterns());
            if (authorization.status != DriverAuthorization::authorized) {
                continue;
            }
            (void)prepare_compilation_command(
                command, &query_service, SCALPS_CLANG_RESOURCE_DIRECTORY);
        } catch (const QueryDriverError &) {
            throw;
        } catch (const std::exception &) {
            // Non-query preparation failures remain extraction diagnostics.
        }
    }
}

// Print resolved drivers and derived configuration once per unique query key.
// Preparation uses the per-invocation query cache.
void print_query_configuration_summary(
    std::ostream &output, const LoadedCompilationDatabase &database,
    CompilerQueryService &query_service) {
    output << "Compiler query configuration:\n";
    for (const auto &pattern : query_service.patterns()) {
        output << "  allowlist: " << pattern.pattern << '\n';
    }

    std::size_t authorized_commands = 0;
    std::set<std::string> reported_keys;
    for (const auto &command : database.commands) {
        try {
            const auto prepared = prepare_compilation_command(
                command, &query_service, SCALPS_CLANG_RESOURCE_DIRECTORY);
            if (!prepared.query_result || !prepared.resolved_driver ||
                !prepared.query_key) {
                continue;
            }
            ++authorized_commands;
            const auto key = prepared.query_key->fingerprint();
            if (!reported_keys.insert(key).second) {
                continue;
            }
            output << "  driver: " << prepared.resolved_driver->string()
                   << '\n'
                   << "    target: " << prepared.query_result->target << '\n'
                   << "    system includes:";
            for (const auto &include :
                 prepared.query_result->system_includes) {
                output << ' ' << include.string();
            }
            output << '\n';
        } catch (const QueryDriverError &) {
            // Failures surface when freshness or extraction re-runs the query.
        }
    }
    output << "  authorized commands: " << authorized_commands << " of "
           << database.commands.size() << '\n';
}

bool plan_has_full_rebuild_reason(const IndexUpdatePlan &plan,
                                  FullRebuildReason reason) {
    return std::find(plan.full_rebuild_reasons.begin(),
                     plan.full_rebuild_reasons.end(),
                     reason) != plan.full_rebuild_reasons.end();
}

PriorIndexPlanningInput load_prior_index_planning_input(
    const std::filesystem::path &index) {
    std::error_code error;
    if (!std::filesystem::exists(index, error)) {
        if (error) {
            throw std::runtime_error("cannot inspect prior index '" +
                                     index.string() + "': " +
                                     error.message());
        }
        return {};
    }

    PriorIndexPlanningInput prior;
    try {
        DefinitionStorage storage(index, StorageOpenMode::read_only);
        const auto identity = storage.index_identity();
        if (!identity) {
            prior.state = PriorIndexState::suspect;
            return prior;
        }
        prior.identity = *identity;
        prior.manifest = storage.input_manifest();
        try {
            (void)storage.translation_unit_artifacts();
        } catch (const StorageError &) {
            prior.state = PriorIndexState::artifacts_incompatible;
            return prior;
        }
        prior.state = PriorIndexState::ready;
        return prior;
    } catch (const UnsupportedStorageSchemaError &) {
        prior.state = PriorIndexState::schema_incompatible;
        return prior;
    } catch (const StorageError &) {
        prior.state = PriorIndexState::suspect;
        return prior;
    }
}

std::vector<TranslationUnitIdentity> current_translation_unit_order(
    const LoadedCompilationDatabase &database) {
    std::vector<TranslationUnitIdentity> order;
    std::set<std::pair<std::string, std::string>> seen;
    for (const auto &command : database.commands) {
        TranslationUnitIdentity identity{command.project_file,
                                         compilation_command_hash(command)};
        if (seen.emplace(identity.project_file, identity.command_hash).second) {
            order.push_back(std::move(identity));
        }
    }
    return order;
}

struct IncrementalExtraction {
    LoadedCompilationDatabase database;
    ExtractionResult result;
    std::vector<TranslationUnitReplacement> replacements;
};

IncrementalExtraction extract_incremental_replacements(
    const LoadedCompilationDatabase &database,
    const IncrementalUpdatePlan &plan, std::ostream &error,
    CompilerQueryService *query_service, std::size_t job_count) {
    using CommandIdentity = std::pair<std::string, std::string>;
    std::set<CommandIdentity> requested;
    for (const auto &identity : plan.reextract) {
        requested.emplace(identity.project_file, identity.command_hash);
    }
    for (const auto &changed : plan.changed) {
        requested.emplace(changed.current.project_file,
                          changed.current.command_hash);
    }
    for (const auto &identity : plan.added) {
        requested.emplace(identity.project_file, identity.command_hash);
    }

    IncrementalExtraction extracted;
    extracted.database.database_file = database.database_file;
    extracted.database.project_root = database.project_root;
    std::set<CommandIdentity> selected;
    for (const auto &command : database.commands) {
        const CommandIdentity identity{command.project_file,
                                       compilation_command_hash(command)};
        if (requested.count(identity) != 0 && selected.insert(identity).second) {
            extracted.database.commands.push_back(command);
        }
    }
    extracted.database.total_command_count = extracted.database.commands.size();

    extracted.result = extract_definitions(
        extracted.database,
        [&error](const auto &progress) {
            report_extraction_progress(error, progress);
        },
        query_service, job_count);
    const auto manifest = make_input_manifest(extracted.database,
                                              extracted.result, query_service);
    const auto artifacts = make_translation_unit_artifacts(
        extracted.database, extracted.result, manifest);
    for (std::size_t position = 0; position < artifacts.size(); ++position) {
        extracted.replacements.push_back(
            {manifest.translation_units[position], artifacts[position]});
    }
    return extracted;
}

std::filesystem::path resolve_index_path(
    const std::filesystem::path &index,
    const std::filesystem::path &working_directory) {
    const auto resolved =
        (index.is_absolute() ? index : working_directory / index)
            .lexically_normal();
    if (resolved.filename().empty()) {
        throw std::runtime_error("index path does not name a file: " +
                                 resolved.string());
    }
    return resolved;
}

void check_index_destination(const std::filesystem::path &index) {
    std::error_code error;
    const auto index_status = std::filesystem::status(index, error);
    if (error && error != std::errc::no_such_file_or_directory &&
        error != std::errc::not_a_directory) {
        throw std::runtime_error("cannot inspect index path '" +
                                 index.string() + "': " + error.message());
    }
    if (!error && std::filesystem::exists(index_status) &&
        !std::filesystem::is_regular_file(index_status)) {
        throw std::runtime_error("index path is not a regular file: " +
                                 index.string());
    }

    auto ancestor = index.parent_path();
    while (!ancestor.empty()) {
        error.clear();
        const auto ancestor_status = std::filesystem::status(ancestor, error);
        if (!error && std::filesystem::exists(ancestor_status)) {
            if (!std::filesystem::is_directory(ancestor_status)) {
                throw std::runtime_error("index parent is not a directory: " +
                                         ancestor.string());
            }
            return;
        }
        if (error && error != std::errc::no_such_file_or_directory &&
            error != std::errc::not_a_directory) {
            throw std::runtime_error("cannot inspect index parent '" +
                                     ancestor.string() +
                                     "': " + error.message());
        }
        const auto parent = ancestor.parent_path();
        if (parent == ancestor) {
            break;
        }
        ancestor = parent;
    }
    throw std::runtime_error("index path has no usable parent: " +
                             index.string());
}

void check_search_index(const std::filesystem::path &index) {
    std::error_code error;
    const auto status = std::filesystem::status(index, error);
    if (error == std::errc::no_such_file_or_directory ||
        error == std::errc::not_a_directory ||
        (!error && !std::filesystem::exists(status))) {
        throw std::runtime_error("index does not exist: " + index.string());
    }
    if (error) {
        throw std::runtime_error("cannot inspect index '" + index.string() +
                                 "': " + error.message());
    }
    if (!std::filesystem::is_regular_file(status)) {
        throw std::runtime_error("index path is not a regular file: " +
                                 index.string());
    }
}

void create_index_directory(const std::filesystem::path &index) {
    std::error_code error;
    std::filesystem::create_directories(index.parent_path(), error);
    if (error) {
        throw std::runtime_error("cannot create index directory '" +
                                 index.parent_path().string() +
                                 "': " + error.message());
    }
}

class TemporaryIndex {
public:
    explicit TemporaryIndex(const std::filesystem::path &destination) {
        llvm::SmallString<256> path;
        const auto model = destination.string() + ".tmp-%%%%%%%%";
        const auto error = llvm::sys::fs::createUniqueFile(model, path);
        if (error) {
            throw std::runtime_error("cannot create temporary index beside '" +
                                     destination.string() +
                                     "': " + error.message());
        }
        path_ = std::string(path);
    }

    ~TemporaryIndex() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }

    TemporaryIndex(const TemporaryIndex &) = delete;
    TemporaryIndex &operator=(const TemporaryIndex &) = delete;

    const std::filesystem::path &path() const { return path_; }

    void install(const std::filesystem::path &destination) {
        std::error_code error;
        std::filesystem::rename(path_, destination, error);
        if (error) {
            throw std::runtime_error("cannot install index '" +
                                     destination.string() +
                                     "': " + error.message());
        }
        path_.clear();
    }

private:
    std::filesystem::path path_;
};

void inject_index_fault(std::string_view boundary) {
    const auto *requested = std::getenv("SCALPS_TEST_INDEX_FAULT");
    if (requested != nullptr && requested == boundary) {
        throw std::runtime_error("injected indexing failure at " +
                                 std::string(boundary));
    }
}

// Test-only barrier after the refresh lock is acquired. When
// SCALPS_TEST_INDEX_HOLD names an existing path, create
// SCALPS_TEST_INDEX_READY (if set) and wait until the hold path is removed.
void hold_index_if_requested() {
    const auto *hold_path = std::getenv("SCALPS_TEST_INDEX_HOLD");
    if (hold_path == nullptr || hold_path[0] == '\0') {
        return;
    }
    std::error_code error;
    if (!std::filesystem::exists(hold_path, error)) {
        return;
    }

    const auto *ready_path = std::getenv("SCALPS_TEST_INDEX_READY");
    if (ready_path != nullptr && ready_path[0] != '\0') {
        std::ofstream ready(ready_path);
        ready << "ready\n";
        ready.flush();
        if (!ready) {
            throw std::runtime_error(
                "cannot create indexing test ready file '" +
                std::string(ready_path) + "'");
        }
    }

    while (std::filesystem::exists(hold_path, error) ||
           (error && error != std::errc::no_such_file_or_directory)) {
        if (error && error != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("cannot inspect indexing test hold file '" +
                                     std::string(hold_path) +
                                     "': " + error.message());
        }
        error.clear();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// True when another process holds the refresh lock for this index.
// Probe failures surface as IndexLockError.
bool index_refresh_in_progress(const std::filesystem::path &index_path) {
    return probe_index_refresh_lock(index_path) == IndexLockProbe::held;
}

void write_complete_index(const std::filesystem::path &index,
                          const CompleteIndexGeneration &generation) {
    TemporaryIndex temporary(index);
    {
        DefinitionStorage storage(temporary.path());
        storage.replace_index(generation);
    }
    inject_index_fault("before-installation");
    temporary.install(index);
}

bool read_option_value(const std::vector<std::string_view> &arguments,
                       std::size_t &position, std::filesystem::path &value) {
    if (position + 1 >= arguments.size()) {
        return false;
    }

    value = std::string(arguments[++position]);
    return true;
}

bool parse_size(std::string_view text, std::size_t &value) {
    if (text.empty()) {
        return false;
    }
    const auto result =
        std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

std::string display_definition_kind(DefinitionKind kind) {
    std::string name{definition_kind_name(kind)};
    for (auto &character : name) {
        if (character == '_') {
            character = ' ';
        }
    }
    return name;
}

std::string format_score(double score, bool preserve_tiny = false) {
    std::ostringstream formatted;
    formatted.imbue(std::locale::classic());
    const auto format = preserve_tiny && score != 0.0 && std::abs(score) < 0.005
                            ? std::ios::scientific
                            : std::ios::fixed;
    formatted.setf(format, std::ios::floatfield);
    formatted.precision(2);
    formatted << score;
    return formatted.str();
}

void print_search_result(std::ostream &output, std::size_t rank,
                         const SearchResult &result, bool verbose) {
    const auto &definition = result.definition;
    const auto &range = definition.source_range;
    const auto last_line =
        range.end.column == 1 && range.end.line > range.begin.line
            ? range.end.line - 1
            : range.end.line;
    output << rank << ". " << definition.qualified_name << "  "
           << display_definition_kind(definition.kind) << "  " << range.file
           << ':' << range.begin.line;
    if (last_line != range.begin.line) {
        output << '-' << last_line;
    }
    output << '\n';
    if (!verbose) {
        return;
    }
    output << "   score " << format_score(result.score.total());

    std::vector<std::pair<std::string_view, double>> contributions{
        {"exact qualified name", result.score.structural.exact_qualified_name},
        {"exact unqualified name",
         result.score.structural.exact_unqualified_name},
        {"name prefix", result.score.structural.name_prefix},
        {"identifier coverage", result.score.structural.identifier_coverage},
        {"qualifier coverage", result.score.structural.qualifier_coverage},
        {"ordered identifier coverage",
         result.score.structural.ordered_identifier_coverage},
        {"unsupported identifier tokens",
         result.score.structural.unsupported_identifier_tokens},
        {"operation agreement", result.score.structural.operation_agreement},
        {"operation disagreement",
         result.score.structural.operation_disagreement},
        {"names", result.score.lexical.names},
        {"documentation", result.score.lexical.documentation},
        {"signature", result.score.lexical.signature},
        {"direct calls", result.score.lexical.direct_calls},
        {"referenced fields", result.score.lexical.referenced_fields},
        {"referenced types", result.score.lexical.referenced_types},
        {"body", result.score.lexical.body},
        {"path", result.score.lexical.path},
    };
    bool first = true;
    for (const auto &[name, contribution] : contributions) {
        if (contribution == 0.0) {
            continue;
        }
        output << (first ? ": " : ", ") << name << ' '
               << format_score(contribution, true);
        first = false;
    }
    output << '\n';
}

int run_index(const std::vector<std::string_view> &arguments,
              const std::filesystem::path &working_directory,
              std::ostream &output, std::ostream &error) {
    std::filesystem::path compile_commands{
        std::string(default_compile_commands)};
    std::filesystem::path index{std::string(default_index)};
    std::filesystem::path project_root = working_directory;
    std::vector<std::string> query_driver_entries;
    std::size_t job_count = 0;
    bool force_full = false;
    bool verbose = false;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return complete_status;
        }
        if (argument == "--full") {
            force_full = true;
            continue;
        }
        if (argument == "-v" || argument == "--verbose") {
            verbose = true;
            continue;
        }
        if (argument == "-j" || argument == "--jobs") {
            if (position + 1 >= arguments.size()) {
                return report_error(error, std::string(argument) +
                                               " requires a count");
            }
            const auto value = arguments[++position];
            if (!parse_size(value, job_count) || job_count == 0) {
                return report_error(error, "invalid index job count '" +
                                               std::string(value) + "'");
            }
            continue;
        }
        if (argument == "--compile-commands") {
            if (!read_option_value(arguments, position, compile_commands)) {
                return report_error(error,
                                    "--compile-commands requires a path");
            }
            continue;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        if (argument == "--project-root") {
            if (!read_option_value(arguments, position, project_root)) {
                return report_error(error, "--project-root requires a path");
            }
            continue;
        }
        if (argument == "--query-driver") {
            if (position + 1 >= arguments.size()) {
                return report_error(error,
                                    "--query-driver requires a pattern");
            }
            query_driver_entries.emplace_back(arguments[++position]);
            continue;
        }
        return report_error(error, "unknown index option '" +
                                       std::string(argument) + "'");
    }

    std::filesystem::path index_path;
    std::optional<IndexRefreshLock> refresh_lock;
    try {
        index_path = resolve_index_path(index, working_directory);
        check_index_destination(index_path);
        create_index_directory(index_path);
        refresh_lock.emplace(index_path);
        hold_index_if_requested();
    } catch (const IndexLockBusyError &busy_error) {
        return report_failure(error, "indexing already in progress");
    } catch (const std::exception &path_error) {
        return report_failure(error, path_error.what());
    }

    const auto indexing_started = std::chrono::steady_clock::now();
    LoadedCompilationDatabase database;
    try {
        database = load_compilation_database(compile_commands, project_root,
                                             working_directory);
    } catch (const CompilationDatabaseError &load_error) {
        report_compilation_command_diagnostics(error, load_error.diagnostics(),
                                               verbose);
        return report_failure(error, load_error.what());
    }

    report_compilation_command_diagnostics(error, database.diagnostics,
                                           verbose);

    ResolvedQueryDrivers query_drivers;
    try {
        query_drivers = resolve_query_driver_authorization(
            query_driver_entries, database.project_root, database, error);
    } catch (const QueryDriverError &parse_error) {
        return report_error(error, parse_error.what());
    } catch (const std::exception &config_error) {
        return report_failure(error, config_error.what());
    }

    std::optional<CompilerQueryService> query_service;
    CompilerQueryService *query_service_pointer = nullptr;
    if (!query_drivers.patterns.empty()) {
        if (!allowlist_matches_any_command(database, query_drivers.patterns)) {
            return report_error(
                error,
                "no compilation command matches the --query-driver "
                "allowlist");
        }
        query_service.emplace(std::move(query_drivers.patterns));
        query_service_pointer = &*query_service;
        try {
            preflight_authorized_compiler_queries(database, *query_service);
        } catch (const QueryDriverError &query_error) {
            return report_failure(error, query_error.what());
        }
    }

    try {
        const auto prior = load_prior_index_planning_input(index_path);
        FreshnessResult freshness;
        if (prior.state == PriorIndexState::ready) {
            freshness = check_index_freshness(prior.identity, prior.manifest,
                                              database, query_service_pointer);
        }
        const auto update_plan =
            make_index_update_plan(prior, database, freshness, force_full);
        if (!force_full && plan_has_full_rebuild_reason(
                               update_plan,
                               FullRebuildReason::query_authorization_missing)) {
            return report_failure(
                error,
                "stored index used compiler querying but current "
                "--query-driver authorization is missing; re-run with matching "
                "--query-driver patterns or pass --full to rebuild without "
                "querying");
        }
        if (plan_has_full_rebuild_reason(update_plan,
                                         FullRebuildReason::query_failed)) {
            std::string detail = "authorized compiler query failed";
            for (const auto &reason : freshness.reasons) {
                if (reason.kind == InvalidationReasonKind::query_failed) {
                    detail = reason.detail;
                    break;
                }
            }
            return report_failure(error, detail);
        }
        if (verbose && query_service_pointer != nullptr) {
            print_query_configuration_summary(output, database,
                                              *query_service_pointer);
        }
        if (update_plan.kind == IndexUpdateKind::no_op) {
            if (verbose) {
                print_incremental_work_summary(output,
                                               update_plan.incremental);
            }
            output << "Index unchanged: " << index_path.string() << "\n";
            return complete_status;
        }
        if (update_plan.kind == IndexUpdateKind::incremental) {
            auto extracted = extract_incremental_replacements(
                database, update_plan.incremental, error,
                query_service_pointer, job_count);
            report_finalizing(error);
            report_extraction_diagnostics(error,
                                          extracted.result.diagnostics);
            if (verbose) {
                report_extraction_exclusions(error,
                                             extracted.result.exclusions);
            }
            if (extracted.result.failed_translation_units != 0 ||
                extracted.result.skipped_definitions != 0) {
                auto extracted_merge =
                    merge_definitions(extracted.result.appearances);
                report_merge_diagnostics(error, extracted_merge.diagnostics);
                print_incremental_work_summary(output,
                                               update_plan.incremental,
                                               &extracted.result);
                print_index_summary(output, extracted.database,
                                    extracted.result, extracted_merge,
                                    std::chrono::steady_clock::now() -
                                        indexing_started);
                error << "scalps: error: indexing was incomplete; no index "
                         "was written\n";
                report_missing_query_driver_hint(
                    error, extracted.result,
                    query_service_pointer != nullptr);
                return incomplete_status;
            }

            auto staged =
                StagedIndex::clone(index_path, index_path, prior.identity);
            inject_index_fault("after-staging");
            staged.apply_translation_unit_replacements(
                update_plan.incremental,
                current_translation_unit_order(database),
                extracted.replacements);
            inject_index_fault("after-unit-replacement");
            auto merge = staged.rebuild_searchable_records();
            inject_index_fault("after-derived-row-rebuild");
            report_merge_diagnostics(error, merge.diagnostics);
            const auto generation_manifest =
                staged.storage().input_manifest();
            if (merge.conflicting_definitions != 0) {
                print_incremental_work_summary(output,
                                               update_plan.incremental,
                                               &extracted.result);
                print_incremental_generation_summary(
                    output, database, generation_manifest, merge,
                    std::chrono::steady_clock::now() - indexing_started);
                error << "scalps: error: indexing was incomplete; no index "
                         "was written\n";
                return incomplete_status;
            }

            const auto identity = make_index_identity(database.database_file,
                                                      database.project_root);
            staged.publish(index_path, identity, [] {
                inject_index_fault("before-installation");
            });
            const auto duration =
                std::chrono::steady_clock::now() - indexing_started;
            if (verbose) {
                print_incremental_work_summary(output,
                                               update_plan.incremental,
                                               &extracted.result);
                print_incremental_generation_summary(
                    output, database, generation_manifest, merge, duration);
            } else {
                print_index_refreshed(output, duration);
            }
            output << "Index written: " << index_path.string() << "\n";
            return complete_status;
        }

        auto extraction = extract_definitions(
            database,
            [&error](const auto &progress) {
                report_extraction_progress(error, progress);
            },
            query_service_pointer, job_count);
        report_finalizing(error);
        report_extraction_diagnostics(error, extraction.diagnostics);
        if (verbose) {
            report_extraction_exclusions(error, extraction.exclusions);
        }
        auto merge = merge_definitions(extraction.appearances);
        report_merge_diagnostics(error, merge.diagnostics);

        if (!indexing_is_complete(database, extraction, merge)) {
            print_index_summary(output, database, extraction, merge,
                                std::chrono::steady_clock::now() -
                                    indexing_started);
            error << "scalps: error: indexing was incomplete; no index was "
                     "written\n";
            report_missing_query_driver_hint(error, extraction,
                                             query_service_pointer != nullptr);
            return incomplete_status;
        }

        try {
            const auto identity = make_index_identity(database.database_file,
                                                      database.project_root);
            const auto manifest = make_input_manifest(
                database, extraction, query_service_pointer);
            const auto artifacts = make_translation_unit_artifacts(
                database, extraction, manifest);
            auto stored_merge = merge_definitions(
                appearances_from_translation_unit_artifacts(artifacts));
            if (stored_merge.conflicting_definitions != 0) {
                throw std::runtime_error(
                    "stored translation-unit artifacts introduced a merge "
                    "conflict");
            }
            populate_identifier_tokens(stored_merge.definitions);
            populate_identifier_tokens(merge.definitions);
            if (stored_merge.definitions != merge.definitions) {
                throw std::runtime_error(
                    "stored translation-unit artifacts changed merged "
                    "definitions");
            }
            create_index_directory(index_path);
            write_complete_index(index_path,
                                 {identity, manifest, artifacts,
                                  stored_merge.definitions});
        } catch (...) {
            print_index_summary(output, database, extraction, merge,
                                std::chrono::steady_clock::now() -
                                    indexing_started);
            throw;
        }
        const auto duration =
            std::chrono::steady_clock::now() - indexing_started;
        if (verbose) {
            print_index_summary(output, database, extraction, merge,
                                duration);
        } else {
            print_index_refreshed(output, duration);
        }
        output << "Index written: " << index_path.string() << "\n";
        return complete_status;
    } catch (const std::exception &index_error) {
        return report_failure(error, index_error.what());
    }
}

std::string context_role_name(DefinitionContextRole role) {
    switch (role) {
    case DefinitionContextRole::previous:
        return "previous";
    case DefinitionContextRole::target:
        return "target";
    case DefinitionContextRole::next:
        return "next";
    }
    throw std::logic_error("unknown definition context role");
}

std::size_t displayed_last_line(const SourceRange &range) {
    return range.end.column == 1 && range.end.line > range.begin.line
               ? range.end.line - 1
               : range.end.line;
}

void print_context_block(std::ostream &output,
                         const DefinitionContextBlock &block, bool first) {
    if (!first) {
        output << '\n';
    }
    const auto range = block.definition.context_range();
    output << context_role_name(block.role) << ": "
           << block.definition.qualified_name << "  "
           << display_definition_kind(block.definition.kind) << "  "
           << range.file << ':' << range.begin.line;
    const auto last_line = displayed_last_line(range);
    if (last_line != range.begin.line) {
        output << '-' << last_line;
    }
    output << '\n' << block.source;
    if (block.source.empty() || block.source.back() != '\n') {
        output << '\n';
    }
}

int report_context_ambiguity(
    std::ostream &error, std::string_view qualified_name,
    const std::vector<DefinitionRecord> &matches) {
    error << "scalps: error: definition name is ambiguous: "
          << qualified_name << '\n';
    for (const auto &match : matches) {
        error << "  " << match.source_range.file << ':'
              << match.source_range.begin.line << '\n';
    }
    error << "Use --file and --line to select one definition.\n";
    return failure_status;
}

int run_context(const std::vector<std::string_view> &arguments,
                const std::filesystem::path &working_directory,
                std::ostream &output, std::ostream &error) {
    std::filesystem::path index{std::string(default_index)};
    std::filesystem::path project_root = working_directory;
    std::filesystem::path selected_file;
    std::size_t selected_line = 0;
    std::size_t before = 0;
    std::size_t after = 0;
    bool has_selected_file = false;
    bool has_selected_line = false;
    std::optional<std::string_view> qualified_name;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return complete_status;
        }
        if (argument == "-j" || argument == "--jobs") {
            return report_error(error, "unknown context option '" +
                                           std::string(argument) + "'");
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        if (argument == "--project-root") {
            if (!read_option_value(arguments, position, project_root)) {
                return report_error(error,
                                    "--project-root requires a path");
            }
            continue;
        }
        if (argument == "--file") {
            if (!read_option_value(arguments, position, selected_file)) {
                return report_error(error, "--file requires a path");
            }
            has_selected_file = true;
            continue;
        }
        if (argument == "--before" || argument == "--after" ||
            argument == "--line") {
            if (position + 1 >= arguments.size()) {
                return report_error(error, std::string(argument) +
                                               " requires a count");
            }
            const auto value = arguments[++position];
            auto &parsed = argument == "--before"   ? before
                           : argument == "--after" ? after
                                                   : selected_line;
            if (!parse_size(value, parsed) ||
                (argument == "--line" && parsed == 0)) {
                return report_error(error, "invalid context " +
                                               std::string(argument.substr(2)) +
                                               " '" + std::string(value) +
                                               "'");
            }
            if (argument == "--line") {
                has_selected_line = true;
            }
            continue;
        }
        if (argument.size() >= 2 && argument.substr(0, 2) == "--") {
            return report_error(error, "unknown context option '" +
                                           std::string(argument) + "'");
        }
        if (qualified_name) {
            return report_error(error,
                                "context accepts one qualified name");
        }
        qualified_name = argument;
    }

    if (!qualified_name) {
        return report_error(error, "context requires a qualified name");
    }
    if (has_selected_file) {
        if (selected_file.is_absolute()) {
            return report_error(error,
                                "--file requires a project-relative path");
        }
        selected_file = selected_file.lexically_normal();
    }

    try {
        const auto index_path = resolve_index_path(index, working_directory);
        if (index_refresh_in_progress(index_path)) {
            return report_failure(error, "indexing is in progress");
        }
        check_search_index(index_path);
        DefinitionStorage storage(index_path, StorageOpenMode::read_only);
        const auto identity = storage.index_identity();
        if (!identity) {
            throw DefinitionContextError(
                "index is incomplete: identity metadata is missing");
        }
        if (identity->extractor_version != current_extractor_version) {
            throw DefinitionContextError(
                "index extractor version is incompatible: found " +
                std::to_string(identity->extractor_version) + ", expected " +
                std::to_string(current_extractor_version));
        }
        auto matches = storage.definitions_named(*qualified_name);
        matches.erase(
            std::remove_if(matches.begin(), matches.end(),
                           [&](const auto &definition) {
                               return (has_selected_file &&
                                       definition.source_range.file !=
                                           selected_file.generic_string()) ||
                                      (has_selected_line &&
                                       definition.source_range.begin.line !=
                                           selected_line);
                           }),
            matches.end());
        if (matches.empty()) {
            return report_failure(
                error, "no indexed definition named '" +
                           std::string(*qualified_name) +
                           "'" +
                           (has_selected_file || has_selected_line
                                ? " at the requested location"
                                : ""));
        }
        if (matches.size() != 1) {
            return report_context_ambiguity(error, *qualified_name, matches);
        }
        const auto blocks = load_definition_context(
            storage, project_root, matches.front(), before, after);
        for (std::size_t position = 0; position < blocks.size(); ++position) {
            print_context_block(output, blocks[position], position == 0);
        }
        return complete_status;
    } catch (const std::exception &context_error) {
        return report_failure(error, context_error.what());
    }
}

int run_search(const std::vector<std::string_view> &arguments,
               const std::filesystem::path &working_directory,
               std::ostream &output, std::ostream &error) {
    std::filesystem::path index{std::string(default_index)};
    std::size_t display_limit = default_display_limit;
    auto format = SearchOutputFormat::human;
    bool verbose = false;
    std::vector<std::string_view> query_parts;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return complete_status;
        }
        if (argument == "-j" || argument == "--jobs") {
            return report_error(error, "unknown search option '" +
                                           std::string(argument) + "'");
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        if (argument == "--limit") {
            if (position + 1 >= arguments.size()) {
                return report_error(error, "--limit requires a count");
            }
            const auto value = arguments[++position];
            if (!parse_size(value, display_limit)) {
                return report_error(error, "invalid search limit '" +
                                               std::string(value) + "'");
            }
            continue;
        }
        if (argument == "--format") {
            if (position + 1 >= arguments.size()) {
                return report_error(error, "--format requires human or json");
            }
            const auto value = arguments[++position];
            if (value == "human") {
                format = SearchOutputFormat::human;
            } else if (value == "json") {
                format = SearchOutputFormat::json;
            } else {
                return report_error(error, "unknown search format '" +
                                               std::string(value) + "'");
            }
            continue;
        }
        if (argument == "-v" || argument == "--verbose") {
            verbose = true;
            continue;
        }
        if (argument.size() >= 2 && argument.substr(0, 2) == "--") {
            return report_error(error, "unknown search option '" +
                                           std::string(argument) + "'");
        }
        query_parts.push_back(argument);
    }

    if (query_parts.empty()) {
        return report_error(error, "search requires a query");
    }

    std::string query;
    for (const auto part : query_parts) {
        if (!query.empty()) {
            query += ' ';
        }
        query += part;
    }

    try {
        const auto index_path = resolve_index_path(index, working_directory);
        if (index_refresh_in_progress(index_path)) {
            return report_failure(error, "indexing is in progress");
        }
        check_search_index(index_path);
        DefinitionStorage storage(index_path, StorageOpenMode::read_only);
        const auto results = search_definitions(storage, query, display_limit);
        if (format == SearchOutputFormat::json) {
            const auto identity = storage.index_identity();
            if (!identity) {
                throw SearchError(
                    "index is incomplete: identity metadata is missing");
            }
            output << serialize_search_response_json(query, *identity,
                                                     results, verbose);
            return complete_status;
        }
        if (results.empty()) {
            output << "No results.\n";
            return complete_status;
        }
        for (std::size_t position = 0; position < results.size(); ++position) {
            print_search_result(output, position + 1, results[position],
                                verbose);
        }
        return complete_status;
    } catch (const std::exception &search_error) {
        return report_failure(error, search_error.what());
    }
}

int run_status(const std::vector<std::string_view> &arguments,
               const std::filesystem::path &working_directory,
               std::ostream &output, std::ostream &error) {
    std::filesystem::path compile_commands{
        std::string(default_compile_commands)};
    std::filesystem::path index{std::string(default_index)};
    std::filesystem::path project_root = working_directory;
    std::vector<std::string> query_driver_entries;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return complete_status;
        }
        if (argument == "--compile-commands") {
            if (!read_option_value(arguments, position, compile_commands)) {
                return report_error(error,
                                    "--compile-commands requires a path");
            }
            continue;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        if (argument == "--project-root") {
            if (!read_option_value(arguments, position, project_root)) {
                return report_error(error, "--project-root requires a path");
            }
            continue;
        }
        if (argument == "--query-driver") {
            if (position + 1 >= arguments.size()) {
                return report_error(error,
                                    "--query-driver requires a pattern");
            }
            query_driver_entries.emplace_back(arguments[++position]);
            continue;
        }
        return report_error(error, "unknown status option '" +
                                       std::string(argument) + "'");
    }

    try {
        const auto index_path = resolve_index_path(index, working_directory);
        if (index_refresh_in_progress(index_path)) {
            output << "Indexing is in progress.\n";
            return incomplete_status;
        }
        check_search_index(index_path);
        auto database = load_compilation_database(
            compile_commands, project_root, working_directory);
        report_compilation_command_diagnostics(error, database.diagnostics);

        ResolvedQueryDrivers query_drivers;
        try {
            query_drivers = resolve_query_driver_authorization(
                query_driver_entries, database.project_root, database, error);
        } catch (const QueryDriverError &parse_error) {
            return report_error(error, parse_error.what());
        }

        std::optional<CompilerQueryService> query_service;
        CompilerQueryService *query_service_pointer = nullptr;
        if (!query_drivers.patterns.empty()) {
            if (!allowlist_matches_any_command(database,
                                               query_drivers.patterns)) {
                return report_error(
                    error,
                    "no compilation command matches the --query-driver "
                    "allowlist");
            }
            query_service.emplace(std::move(query_drivers.patterns));
            query_service_pointer = &*query_service;
        }

        DefinitionStorage storage(index_path, StorageOpenMode::read_only);
        const auto identity = storage.index_identity();
        if (!identity) {
            output << "Index freshness is unknown.\n"
                      "  index identity metadata is missing\n";
            return failure_status;
        }
        const auto freshness = check_index_freshness(
            *identity, storage.input_manifest(), database,
            query_service_pointer);
        switch (freshness.freshness) {
        case IndexFreshness::fresh:
            output << "Index is fresh.\n";
            return complete_status;
        case IndexFreshness::stale:
            output << "Index is stale.\n";
            break;
        case IndexFreshness::unknown:
            output << "Index freshness is unknown.\n";
            break;
        }
        for (const auto &reason : freshness.reasons) {
            output << "  " << reason.detail;
            if (!reason.path.empty()) {
                output << ": " << reason.path;
            }
            if (!reason.translation_unit.empty() &&
                reason.translation_unit != reason.path) {
                output << " [translation unit " << reason.translation_unit
                       << ']';
            }
            output << '\n';
        }
        if (!freshness.affected_translation_units.empty()) {
            output << "Affected translation units: "
                   << freshness.affected_translation_units.size() << '\n';
        }
        return freshness.freshness == IndexFreshness::stale ? incomplete_status
                                                            : failure_status;
    } catch (const CompilationDatabaseError &load_error) {
        report_compilation_command_diagnostics(error, load_error.diagnostics());
        return report_failure(error, load_error.what());
    } catch (const std::exception &status_error) {
        return report_failure(error, status_error.what());
    }
}

} // namespace

int run(int argc, char **argv, const std::filesystem::path &working_directory,
        std::ostream &output, std::ostream &error) {
    std::vector<std::string_view> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }

    if (arguments.empty()) {
        return report_error(error, "a command is required");
    }
    if (arguments.front() == "--help" || arguments.front() == "-h") {
        if (arguments.size() != 1) {
            return report_error(error, "--help does not accept arguments");
        }
        print_help(output);
        return complete_status;
    }
    if (arguments.front() == "--version") {
        if (arguments.size() != 1) {
            return report_error(error, "--version does not accept arguments");
        }
        output << "scalps " SCALPS_VERSION "\n";
        return complete_status;
    }

    const auto command = arguments.front();
    const std::vector<std::string_view> command_arguments(arguments.begin() + 1,
                                                          arguments.end());
    if (command == "index") {
        return run_index(command_arguments, working_directory, output, error);
    }
    if (command == "status") {
        return run_status(command_arguments, working_directory, output, error);
    }
    if (command == "search") {
        return run_search(command_arguments, working_directory, output, error);
    }
    if (command == "context") {
        return run_context(command_arguments, working_directory, output,
                           error);
    }

    return report_error(error,
                        "unknown command '" + std::string(command) + "'");
}

} // namespace scalps
