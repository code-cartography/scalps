#pragma once

#include <filesystem>
#include <vector>
#include <string>

#include "scalps/storage.hxx"
#include "scalps/index_manifest.hxx"

namespace scalps {
struct CompilationCommand;
class CompilerQueryService;
struct DefinitionRecord;
struct ExtractionResult;
struct LoadedCompilationDatabase;
struct MergeResult;
struct PreparedCompilationCommand;
struct CompilerQueryResult;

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
    // Prior generation used compiler querying but the current run is not
    // authorized to repeat it. Callers must not silently replace with an
    // unqueried generation; an explicit full rebuild is required to disable
    // discovery.
    query_authorization_missing,
    // An authorized compiler query failed; do not stage a replacement.
    query_failed,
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

// Hash of the prepared Clang argument vector and command paths. Derived
// target and include configuration participate so query changes invalidate
// reusable artifacts.
std::string effective_compilation_command_hash(
    const CompilationCommand &command,
    const PreparedCompilationCommand &prepared);

// Hash of a successful query's target and ordered system-include list.
std::string query_configuration_hash(const CompilerQueryResult &result);

// Fill recorded and effective hashes plus optional query provenance on input.
// input.project_file and dependencies are left unchanged.
void apply_command_provenance(TranslationUnitInput &input,
                              const CompilationCommand &command,
                              const PreparedCompilationCommand &prepared);

// Build the input manifest for successfully extracted commands. When
// query_service is non-null, authorized drivers are queried so effective
// hashes and query fingerprints match the extraction that produced the
// artifacts. Query failures throw QueryDriverError.
IndexInputManifest make_input_manifest(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction,
    CompilerQueryService *query_service = nullptr);
std::vector<TranslationUnitArtifact> make_translation_unit_artifacts(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction,
    const IndexInputManifest &manifest);
// Compare the stored generation with the current compilation database.
// When query_service is non-null, authorized drivers are re-queried so
// effective-command and query-configuration fingerprints can be checked.
// Query failures become unknown freshness with query_failed reasons rather
// than throwing. Stored queried units without current authorization become
// unknown with query_authorization_missing.
FreshnessResult check_index_freshness(
    const IndexIdentity &identity, const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database,
    CompilerQueryService *query_service = nullptr);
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
