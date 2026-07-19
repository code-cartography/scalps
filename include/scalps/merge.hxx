#pragma once

#include "scalps/definition.hxx"
#include "scalps/extraction.hxx"

#include <cstddef>
#include <string>
#include <vector>

namespace scalps {

enum class MergeIssue {
    conflicting_definition,
};

struct MergeDiagnostic {
    MergeIssue issue = MergeIssue::conflicting_definition;
    DefinitionIdentity identity;
    std::vector<std::string> translation_units;
    std::vector<std::string> differing_fields;
    std::string message;

    friend bool operator==(const MergeDiagnostic &left,
                           const MergeDiagnostic &right) {
        return left.issue == right.issue && left.identity == right.identity &&
               left.translation_units == right.translation_units &&
               left.differing_fields == right.differing_fields &&
               left.message == right.message;
    }
};

struct MergeResult {
    std::size_t input_appearances = 0;
    // Number of appearances beyond the first for every repeated identity,
    // including identities whose appearances conflict.
    std::size_t repeated_appearances = 0;
    std::size_t conflicting_definitions = 0;
    std::vector<DefinitionRecord> definitions;
    std::vector<MergeDiagnostic> diagnostics;
};

// Merge repeated translation-unit appearances by stable definition identity.
// A group with conflicting non-relationship evidence is diagnosed and omitted
// instead of selecting one appearance.
MergeResult merge_definitions(
    const std::vector<ExtractedDefinition> &appearances);

} // namespace scalps
