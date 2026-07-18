#pragma once

#include "scalps/compilation_database.hxx"
#include "scalps/definition.hxx"

#include <cstddef>
#include <string>
#include <vector>

namespace scalps {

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
};

// Definitions contains raw translation-unit appearances. In particular, an
// inline definition in a header may occur more than once. A later indexing
// stage merges those appearances.
struct ExtractionResult {
    std::size_t attempted_translation_units = 0;
    std::size_t successful_translation_units = 0;
    std::size_t failed_translation_units = 0;
    std::size_t skipped_definitions = 0;
    std::vector<DefinitionRecord> definitions;
    std::vector<ExtractionDiagnostic> diagnostics;
};

ExtractionResult
extract_definitions(const LoadedCompilationDatabase &compilation_database);

} // namespace scalps
