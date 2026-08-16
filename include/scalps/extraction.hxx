#pragma once

#include <cstddef>
#include <functional>
#include <filesystem>
#include <string>
#include <vector>

#include "scalps/definition.hxx"

namespace scalps {
struct CompilationCommand;
class CompilerQueryService;
struct LoadedCompilationDatabase;

enum class ExtractionIssue {
    parse_failure,
    unrepresentable_source,
    usr_failure,
};

struct ExtractionDiagnostic {
    ExtractionIssue issue = ExtractionIssue::parse_failure;
    std::string translation_unit;
    std::string file;
    std::size_t line = 0;
    std::size_t column = 0;
    std::string message;

    friend bool operator==(const ExtractionDiagnostic &left,
                           const ExtractionDiagnostic &right) {
        return left.issue == right.issue &&
               left.translation_unit == right.translation_unit &&
               left.file == right.file && left.line == right.line &&
               left.column == right.column && left.message == right.message;
    }
};

enum class ExtractionExclusionReason {
    macro_generated_definition,
};

struct ExtractionExclusion {
    ExtractionExclusionReason reason =
        ExtractionExclusionReason::macro_generated_definition;
    std::string file;
    std::size_t line = 0;
    std::size_t column = 0;
    std::size_t byte_offset = 0;
    std::string qualified_name;
    std::string declaration_identity;

    friend bool operator==(const ExtractionExclusion &left,
                           const ExtractionExclusion &right) {
        return left.reason == right.reason && left.file == right.file &&
               left.line == right.line && left.column == right.column &&
               left.byte_offset == right.byte_offset &&
               left.qualified_name == right.qualified_name &&
               left.declaration_identity == right.declaration_identity;
    }
};

// One definition as observed while processing a translation unit. The origin
// stays outside DefinitionRecord because it explains extraction and merge
// diagnostics but is not definition evidence stored in the index.
struct ExtractedDefinition {
    std::string translation_unit;
    DefinitionRecord definition;
    std::size_t command_index = 0;

    friend bool operator==(const ExtractedDefinition &left,
                           const ExtractedDefinition &right) {
        return left.translation_unit == right.translation_unit &&
               left.definition == right.definition &&
               left.command_index == right.command_index;
    }
};

struct TranslationUnitDependencies {
    std::size_t command_index = 0;
    std::vector<std::filesystem::path> files;

    friend bool operator==(const TranslationUnitDependencies &left,
                           const TranslationUnitDependencies &right) {
        return left.command_index == right.command_index &&
               left.files == right.files;
    }
};

// Raw output from processing one accepted compilation command. Definition
// origins and command indexes are added when unit results are composed into a
// project extraction result.
struct TranslationUnitExtractionResult {
    std::string translation_unit;
    bool successful = false;
    // These counts include only declarations attributed to project files.
    std::size_t ignored_compiler_generated_definitions = 0;
    std::size_t ignored_template_instantiations = 0;
    // Only eligible project definitions that unexpectedly failed extraction
    // contribute to this fatal count.
    std::size_t skipped_definitions = 0;
    std::vector<DefinitionRecord> appearances;
    std::vector<std::filesystem::path> dependencies;
    std::vector<ExtractionExclusion> exclusions;
    std::vector<ExtractionDiagnostic> diagnostics;
};

// Appearances contains raw translation-unit observations. In particular, an
// inline definition in a header may occur more than once. A later indexing
// stage merges those appearances.
struct ExtractionResult {
    std::size_t attempted_translation_units = 0;
    std::size_t successful_translation_units = 0;
    std::size_t failed_translation_units = 0;
    // These counts include only declarations attributed to project files.
    std::size_t ignored_compiler_generated_definitions = 0;
    std::size_t ignored_template_instantiations = 0;
    std::size_t excluded_macro_generated_definitions = 0;
    // Only eligible project definitions that unexpectedly failed extraction
    // contribute to this fatal count.
    std::size_t skipped_definitions = 0;
    std::vector<ExtractedDefinition> appearances;
    std::vector<TranslationUnitDependencies> dependencies;
    std::vector<ExtractionExclusion> exclusions;
    std::vector<ExtractionDiagnostic> diagnostics;
};

struct ExtractionProgress {
    std::size_t translation_unit = 0;
    std::size_t translation_unit_count = 0;
    std::string project_file;
};

using ExtractionProgressCallback =
    std::function<void(const ExtractionProgress &)>;

// Extract definitions from one recorded command. When query_service is
// non-null and the command's driver matches its allowlist, the prepared
// Clang arguments include the queried target and system includes.
TranslationUnitExtractionResult extract_translation_unit(
    const LoadedCompilationDatabase &compilation_database,
    const CompilationCommand &command,
    CompilerQueryService *query_service = nullptr);

ExtractionResult compose_extraction_results(
    std::vector<TranslationUnitExtractionResult> translation_units);

// Extract all accepted commands. job_count 1 preserves sequential execution;
// zero selects at least one available hardware thread. Parallel progress
// callbacks are serialized but may run on worker threads.
ExtractionResult extract_definitions(
    const LoadedCompilationDatabase &compilation_database,
    const ExtractionProgressCallback &progress = {},
    CompilerQueryService *query_service = nullptr,
    std::size_t job_count = 1);

} // namespace scalps
