#pragma once

#include <string>
#include <vector>

namespace scalps {

// Version 2 records recorded and effective compilation-command hashes plus
// optional compiler-query provenance for freshness planning.
inline constexpr int current_input_manifest_version = 2;

enum class InputPathKind {
    project,
    external,
};

struct InputFileIdentity {
    InputPathKind path_kind = InputPathKind::project;
    std::string path;
    std::string content_hash;

    friend bool operator==(const InputFileIdentity &left,
                           const InputFileIdentity &right) {
        return left.path_kind == right.path_kind && left.path == right.path &&
               left.content_hash == right.content_hash;
    }
};

// One accepted translation unit's recorded inputs and command provenance.
// command_hash is the recorded compilation-command identity used to match
// stored and current commands. effective_command_hash identifies the Clang
// argument vector that produced the stored artifacts, including any derived
// query configuration. When the unit was indexed without compiler querying,
// resolved_driver and query_configuration_hash are empty and
// query_protocol_version is 0.
struct TranslationUnitInput {
    std::string project_file;
    std::string command_hash;
    std::string effective_command_hash;
    std::string resolved_driver;
    int query_protocol_version = 0;
    std::string query_configuration_hash;
    std::vector<InputFileIdentity> dependencies;

    friend bool operator==(const TranslationUnitInput &left,
                           const TranslationUnitInput &right) {
        return left.project_file == right.project_file &&
               left.command_hash == right.command_hash &&
               left.effective_command_hash == right.effective_command_hash &&
               left.resolved_driver == right.resolved_driver &&
               left.query_protocol_version == right.query_protocol_version &&
               left.query_configuration_hash ==
                   right.query_configuration_hash &&
               left.dependencies == right.dependencies;
    }
};

struct IndexInputManifest {
    int version = current_input_manifest_version;
    std::vector<TranslationUnitInput> translation_units;

    friend bool operator==(const IndexInputManifest &left,
                           const IndexInputManifest &right) {
        return left.version == right.version &&
               left.translation_units == right.translation_units;
    }
};

enum class IndexFreshness {
    fresh,
    stale,
    unknown,
};

enum class InvalidationReasonKind {
    command_added,
    command_removed,
    command_changed,
    dependency_changed,
    dependency_missing,
    dependency_unreadable,
    extractor_changed,
    ranking_configuration_changed,
    // Recorded command matched but the prepared Clang arguments or query
    // configuration differ from the stored generation.
    effective_command_changed,
    // Stored unit was queried; status/index lacks authorization to re-query.
    query_authorization_missing,
    // An authorized compiler query failed while checking freshness.
    query_failed,
    current_inputs_incomplete,
    unsupported_dependency_inputs,
    manifest_unavailable,
    manifest_incompatible,
};

struct InvalidationReason {
    InvalidationReasonKind kind = InvalidationReasonKind::manifest_unavailable;
    std::string translation_unit;
    std::string path;
    std::string detail;

    friend bool operator==(const InvalidationReason &left,
                           const InvalidationReason &right) {
        return left.kind == right.kind &&
               left.translation_unit == right.translation_unit &&
               left.path == right.path && left.detail == right.detail;
    }
};

struct TranslationUnitIdentity {
    std::string project_file;
    std::string command_hash;

    friend bool operator==(const TranslationUnitIdentity &left,
                           const TranslationUnitIdentity &right) {
        return left.project_file == right.project_file &&
               left.command_hash == right.command_hash;
    }
};

using AffectedTranslationUnit = TranslationUnitIdentity;

struct ChangedTranslationUnit {
    TranslationUnitIdentity stored;
    TranslationUnitIdentity current;

    friend bool operator==(const ChangedTranslationUnit &left,
                           const ChangedTranslationUnit &right) {
        return left.stored == right.stored && left.current == right.current;
    }
};

// A command-level update classification. The lists are disjoint. Exact
// duplicate commands are represented once, while commands for the same source
// with different hashes remain separate.
struct IncrementalUpdatePlan {
    std::vector<TranslationUnitIdentity> reusable;
    std::vector<TranslationUnitIdentity> added;
    std::vector<ChangedTranslationUnit> changed;
    std::vector<TranslationUnitIdentity> removed;
    std::vector<TranslationUnitIdentity> reextract;
};

struct FreshnessResult {
    IndexFreshness freshness = IndexFreshness::unknown;
    std::vector<AffectedTranslationUnit> affected_translation_units;
    std::vector<InvalidationReason> reasons;
};

} // namespace scalps
