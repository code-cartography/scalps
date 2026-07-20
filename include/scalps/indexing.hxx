#pragma once

#include "scalps/compilation_database.hxx"
#include "scalps/extraction.hxx"
#include "scalps/merge.hxx"
#include "scalps/storage.hxx"

#include <filesystem>
#include <vector>

namespace scalps {

enum class PriorIndexState {
    ready,
    absent,
    schema_incompatible,
    artifacts_incompatible,
    suspect,
};

struct PriorIndexPlanningInput {
    PriorIndexState state = PriorIndexState::absent;
    IndexIdentity identity;
    IndexInputManifest manifest;
};

enum class IndexUpdateKind {
    no_op,
    incremental,
    full_rebuild,
};

enum class FullRebuildReason {
    forced,
    prior_index_absent,
    schema_incompatible,
    artifacts_incompatible,
    prior_index_suspect,
    manifest_unavailable,
    manifest_incompatible,
    current_inputs_incomplete,
    dependency_unreadable,
    unsupported_dependency_inputs,
    freshness_unknown,
};

struct IndexUpdatePlan {
    IndexUpdateKind kind = IndexUpdateKind::full_rebuild;
    IncrementalUpdatePlan incremental;
    bool rebuild_derived_rows = false;
    std::vector<FullRebuildReason> full_rebuild_reasons;
};

// A usable index represents every accepted project translation unit and every
// definition that extraction observed. Commands outside the project root are
// an intentional exclusion and therefore do not make an index incomplete.
bool indexing_is_complete(const LoadedCompilationDatabase &database,
                          const ExtractionResult &extraction,
                          const MergeResult &merge) noexcept;

// Replace each record's identifier tokens with the shared analysis of its
// qualified name. Call this after repeated appearances have been merged and
// before the complete index is stored.
void populate_identifier_tokens(std::vector<DefinitionRecord> &definitions);

std::string file_content_hash(const std::filesystem::path &path);
std::string compilation_command_hash(const CompilationCommand &command);
IndexInputManifest make_input_manifest(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction);
std::vector<TranslationUnitArtifact> make_translation_unit_artifacts(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction,
    const IndexInputManifest &manifest);
std::vector<ExtractedDefinition> appearances_from_translation_unit_artifacts(
    const std::vector<TranslationUnitArtifact> &artifacts);
FreshnessResult check_index_freshness(
    const IndexIdentity &identity, const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database);
IncrementalUpdatePlan classify_incremental_update(
    const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database,
    const std::vector<AffectedTranslationUnit> &affected_translation_units);
IndexUpdatePlan make_index_update_plan(
    const PriorIndexPlanningInput &prior,
    const LoadedCompilationDatabase &database,
    const FreshnessResult &freshness, bool force_full = false);

// Builds the identity stored with a complete replacement. Failure to read the
// compilation database is fatal; source revision discovery is best effort.
IndexIdentity make_index_identity(const std::filesystem::path &database_file,
                                  const std::filesystem::path &project_root);

} // namespace scalps
