#pragma once

#include <string>
#include <vector>

namespace scalps {

inline constexpr int current_input_manifest_version = 1;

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

struct TranslationUnitInput {
    std::string project_file;
    std::string command_hash;
    std::vector<InputFileIdentity> dependencies;

    friend bool operator==(const TranslationUnitInput &left,
                           const TranslationUnitInput &right) {
        return left.project_file == right.project_file &&
               left.command_hash == right.command_hash &&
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
