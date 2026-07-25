#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstddef>

#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/merge.hxx"
#include "scalps/search.hxx"
#include "scalps/extraction.hxx"

namespace scalps {
struct QueryAnalysis;

inline constexpr int storage_schema_version = 7;
inline constexpr int current_extractor_version = 5;

// Identifies the inputs and code that produced one complete index. An absent
// source_revision means the project revision could not be determined.
struct IndexIdentity {
    int schema_version = storage_schema_version;
    int extractor_version = current_extractor_version;
    std::string compilation_database_hash;
    int ranking_configuration_version = current_ranking_configuration_version;
    std::optional<std::string> source_revision;

    friend bool operator==(const IndexIdentity &left,
                           const IndexIdentity &right) {
        return left.schema_version == right.schema_version &&
               left.extractor_version == right.extractor_version &&
               left.compilation_database_hash ==
                   right.compilation_database_hash &&
               left.ranking_configuration_version ==
                   right.ranking_configuration_version &&
               left.source_revision == right.source_revision;
    }
};

// Raw definition appearances owned by one accepted compile command. The
// project file and command hash together identify the command even when one
// source file has more than one accepted command.
struct TranslationUnitArtifact {
    std::string project_file;
    std::string command_hash;
    std::vector<DefinitionRecord> appearances;

    friend bool operator==(const TranslationUnitArtifact &left,
                           const TranslationUnitArtifact &right) {
        return left.project_file == right.project_file &&
               left.command_hash == right.command_hash &&
               left.appearances == right.appearances;
    }
};

// Restores merge inputs in artifact order. When one source has multiple
// commands, contributor labels include the command hash so diagnostics do not
// collapse distinct commands.
std::vector<ExtractedDefinition> appearances_from_translation_unit_artifacts(
    const std::vector<TranslationUnitArtifact> &artifacts);

// Every part of one complete, searchable generation. Storage validates each
// part and replaces them together in one transaction. The indexing layer is
// responsible for deriving definitions from the raw reusable inputs.
struct CompleteIndexGeneration {
    IndexIdentity identity;
    IndexInputManifest manifest;
    std::vector<TranslationUnitArtifact> translation_units;
    std::vector<DefinitionRecord> definitions;
};

// One successfully extracted command and the dependencies captured during the
// same extraction.
struct TranslationUnitReplacement {
    TranslationUnitInput input;
    TranslationUnitArtifact artifact;
};

class StorageError : public std::runtime_error {
public:
    StorageError(int code, const std::string &message);

    // Returns SQLite's extended result code when one is available.
    int code() const noexcept { return code_; }
    // Returns the corresponding primary result code.
    int primary_code() const noexcept { return code_ & 0xff; }

private:
    int code_;
};

class UnsupportedStorageSchemaError : public StorageError {
public:
    UnsupportedStorageSchemaError(int actual_version, int expected_version);

    int actual_version() const noexcept { return actual_version_; }
    int expected_version() const noexcept { return expected_version_; }

private:
    int actual_version_;
    int expected_version_;
};

struct DefinitionNeighbors {
    std::vector<DefinitionRecord> previous;
    std::vector<DefinitionRecord> next;
};

class StorageTransaction;

enum class StorageOpenMode {
    // Create a current schema when the path is empty or does not exist.
    create_or_open,
    // Require an existing current schema and prevent writes to the index.
    read_only,
};

// Owns one SQLite connection to a scalps index. The default mode creates the
// current schema for an empty database. Read-only mode requires an existing
// index. Both modes validate every non-empty schema.
class DefinitionStorage {
public:
    explicit DefinitionStorage(
        const std::filesystem::path &path,
        StorageOpenMode mode = StorageOpenMode::create_or_open);
    ~DefinitionStorage();

    DefinitionStorage(const DefinitionStorage &) = delete;
    DefinitionStorage &operator=(const DefinitionStorage &) = delete;
    DefinitionStorage(DefinitionStorage &&) noexcept;
    DefinitionStorage &operator=(DefinitionStorage &&) noexcept;

    // Low-level operations retained for focused storage use and tests. Normal
    // indexing should use replace_index() so records cannot become visible
    // without their complete reusable inputs and identity metadata.
    StorageTransaction begin_transaction();
    void insert(const DefinitionRecord &record);
    // Artifacts must match manifest entries in compilation-database order.
    void replace_index(const CompleteIndexGeneration &generation);
    std::vector<TranslationUnitArtifact> translation_unit_artifacts() const;
    std::vector<DefinitionRecord> definitions() const;
    // Exact qualified-name lookup. Results use written source order.
    std::vector<DefinitionRecord> definitions_named(
        std::string_view qualified_name) const;
    // Returns definitions immediately before and after the target in its
    // written source file. The target does not need to be loaded separately.
    DefinitionNeighbors definition_neighbors(
        const DefinitionIdentity &target, std::size_t before,
        std::size_t after) const;
    // Returns the deterministic union of exact-name, identifier-token, and
    // field-aware FTS matches. Each source may contribute up to max_candidates
    // before the merged pool is deduplicated and capped. Pre-ranking order is
    // exact qualified name, exact unqualified name, identifier match count,
    // combined lexical strength, then stable definition identity.
    std::vector<SearchCandidate> candidates(const QueryAnalysis &query,
                                            std::size_t max_candidates) const;
    // Returns nullopt for a database whose schema exists but which has not yet
    // received a complete index. Partial identity metadata is an error.
    std::optional<IndexIdentity> index_identity() const;
    IndexInputManifest input_manifest() const;
    int schema_version() const;

private:
    class Implementation;

    std::shared_ptr<Implementation> implementation_;

    friend class StorageTransaction;
    friend class StagedIndex;
};

// Owns a validated snapshot of a complete index in a temporary database beside
// the eventual destination. The snapshot is removed on destruction.
class StagedIndex {
public:
    static StagedIndex clone(const std::filesystem::path &source,
                             const std::filesystem::path &destination,
                             const IndexIdentity &expected_identity);

    ~StagedIndex();

    StagedIndex(const StagedIndex &) = delete;
    StagedIndex &operator=(const StagedIndex &) = delete;
    StagedIndex(StagedIndex &&) noexcept;
    StagedIndex &operator=(StagedIndex &&) noexcept;

    const std::filesystem::path &path() const { return path_; }
    DefinitionStorage &storage() { return *storage_; }
    const DefinitionStorage &storage() const { return *storage_; }

    // Rebuilds the staged raw generation in current compilation-database
    // order. Reusable commands retain their copied inputs; every other current
    // command must have one successful replacement.
    void apply_translation_unit_replacements(
        const IncrementalUpdatePlan &plan,
        const std::vector<TranslationUnitIdentity> &current_order,
        const std::vector<TranslationUnitReplacement> &replacements);

    // Re-merges every staged raw appearance and replaces all derived
    // searchable rows together. A conflict returns diagnostics without
    // changing the copied searchable rows, so the caller can refuse
    // publication.
    MergeResult rebuild_searchable_records();

    // Stores the new identity, closes the staged database, and atomically
    // replaces destination with it. The staging path must be beside the
    // destination so readers see either the old file or the complete new one.
    void publish(const std::filesystem::path &destination,
                 const IndexIdentity &identity,
                 const std::function<void()> &before_install = {});

private:
    explicit StagedIndex(std::filesystem::path path);

    std::filesystem::path path_;
    std::unique_ptr<DefinitionStorage> storage_;
};

// Rolls its transaction back unless commit() completes successfully.
class StorageTransaction {
public:
    ~StorageTransaction();

    StorageTransaction(const StorageTransaction &) = delete;
    StorageTransaction &operator=(const StorageTransaction &) = delete;
    StorageTransaction(StorageTransaction &&other) noexcept;
    StorageTransaction &operator=(StorageTransaction &&other) noexcept;

    void commit();

private:
    explicit StorageTransaction(
        std::shared_ptr<DefinitionStorage::Implementation> storage);

    std::shared_ptr<DefinitionStorage::Implementation> storage_;
    bool active_ = false;

    friend class DefinitionStorage;
};

} // namespace scalps
