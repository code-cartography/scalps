#include <sqlite3.h>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <initializer_list>
#include <utility>

#include "scalps/storage.hxx"
#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/merge.hxx"
#include "scalps/search.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "storage test failed: " << message << '\n';
        std::exit(1);
    }
}

scalps::DefinitionRecord make_record(std::string usr = "usr-b") {
    return {
        std::move(usr),
        scalps::DefinitionKind::method,
        "fixture::Editor::setWrapMode",
        "setWrapMode",
        {"fixture", "editor", "set", "wrap", "mode"},
        "void fixture::Editor::setWrapMode(int mode)",
        "Set the line wrapping mode.\nA second documentation line.",
        {"tests/fixtures/definitions.cxx", {5, 1, 42}, {7, 2, 101}},
        "{\n    wrap_mode_ = mode;\n}",
        {"fixture::readMode", "fixture::notify"},
        {"fixture::Editor::wrap_mode_"},
        {"fixture::Mode", "int"},
        {4, 1, 10},
    };
}

scalps::IndexIdentity make_identity(std::string hash = "sha256:old-hash") {
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = std::move(hash);
    identity.source_revision = "0123456789abcdef";
    return identity;
}

scalps::TranslationUnitInput make_unit_input(
    std::string project_file, std::string command_hash,
    std::vector<scalps::InputFileIdentity> dependencies = {},
    std::string effective_command_hash = {},
    std::string resolved_driver = {}, int query_protocol_version = 0,
    std::string query_configuration_hash = {}) {
    if (effective_command_hash.empty()) {
        effective_command_hash = command_hash;
    }
    return {std::move(project_file),
            std::move(command_hash),
            std::move(effective_command_hash),
            std::move(resolved_driver),
            query_protocol_version,
            std::move(query_configuration_hash),
            std::move(dependencies)};
}

scalps::IndexInputManifest make_manifest(
    std::string command_hash = "sha256:command") {
    scalps::IndexInputManifest manifest;
    manifest.translation_units.push_back(make_unit_input(
        "src/editor.cxx", std::move(command_hash),
        {{scalps::InputPathKind::project, "include/editor.hxx",
          "sha256:header"}}));
    return manifest;
}

scalps::CompleteIndexGeneration make_generation(
    std::vector<scalps::DefinitionRecord> definitions,
    scalps::IndexIdentity identity,
    scalps::IndexInputManifest manifest = {}) {
    std::vector<scalps::TranslationUnitArtifact> artifacts;
    artifacts.reserve(manifest.translation_units.size());
    for (const auto &input : manifest.translation_units) {
        artifacts.push_back({input.project_file, input.command_hash, {}});
    }
    return {std::move(identity), std::move(manifest), std::move(artifacts),
            std::move(definitions)};
}

void expect_equal(const scalps::DefinitionRecord &actual,
                  const scalps::DefinitionRecord &expected,
                  std::string_view message) {
    expect(actual == expected, message);
}

void remove_database(const std::filesystem::path &path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + "-journal");
    std::filesystem::remove(path.string() + "-shm");
    std::filesystem::remove(path.string() + "-wal");
}

std::size_t fts_match_count(const std::filesystem::path &path,
                            std::string_view field, std::string_view query) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database for an FTS5 query");
    const auto sql = "SELECT count(*) FROM definition_fts WHERE " +
                     std::string(field) + " MATCH ?";
    sqlite3_stmt *statement = nullptr;
    expect(sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) ==
               SQLITE_OK,
           "test can prepare a field-scoped FTS5 query");
    expect(sqlite3_bind_text(statement, 1, query.data(),
                             static_cast<int>(query.size()),
                             SQLITE_TRANSIENT) == SQLITE_OK,
           "test can bind an FTS5 query");
    expect(sqlite3_step(statement) == SQLITE_ROW,
           "field-scoped FTS5 query returns a count");
    const auto count = sqlite3_column_int64(statement, 0);
    expect(count >= 0, "FTS5 match count is nonnegative");
    expect(sqlite3_step(statement) == SQLITE_DONE,
           "field-scoped FTS5 query returns one row");
    expect(sqlite3_finalize(statement) == SQLITE_OK,
           "FTS5 query statement finalizes cleanly");
    expect(sqlite3_close(database) == SQLITE_OK,
           "FTS5 query database closes cleanly");
    return static_cast<std::size_t>(count);
}

std::size_t fts_row_count(const std::filesystem::path &path) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database to count FTS5 rows");
    sqlite3_stmt *statement = nullptr;
    expect(sqlite3_prepare_v2(database, "SELECT count(*) FROM definition_fts",
                              -1, &statement, nullptr) == SQLITE_OK,
           "test can prepare an FTS5 row count");
    expect(sqlite3_step(statement) == SQLITE_ROW,
           "FTS5 row count returns a row");
    const auto count = sqlite3_column_int64(statement, 0);
    expect(count >= 0, "FTS5 row count is nonnegative");
    expect(sqlite3_step(statement) == SQLITE_DONE,
           "FTS5 row count returns one row");
    expect(sqlite3_finalize(statement) == SQLITE_OK,
           "FTS5 row-count statement finalizes cleanly");
    expect(sqlite3_close(database) == SQLITE_OK,
           "FTS5 row-count database closes cleanly");
    return static_cast<std::size_t>(count);
}

std::size_t table_row_count(const std::filesystem::path &path,
                            std::string_view table) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database to count stored rows");
    const auto sql = "SELECT count(*) FROM " + std::string(table);
    sqlite3_stmt *statement = nullptr;
    expect(sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) ==
               SQLITE_OK,
           "test can prepare a stored row count");
    expect(sqlite3_step(statement) == SQLITE_ROW,
           "stored row count returns one row");
    const auto count = sqlite3_column_int64(statement, 0);
    expect(count >= 0, "stored row count is nonnegative");
    expect(sqlite3_step(statement) == SQLITE_DONE,
           "stored row count returns only one row");
    expect(sqlite3_finalize(statement) == SQLITE_OK,
           "stored row-count statement finalizes cleanly");
    expect(sqlite3_close(database) == SQLITE_OK,
           "stored row-count database closes cleanly");
    return static_cast<std::size_t>(count);
}

std::string fts_column(const std::filesystem::path &path,
                       std::string_view column) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database to inspect an FTS5 column");
    const auto sql = "SELECT " + std::string(column) +
                     " FROM definition_fts ORDER BY rowid LIMIT 1";
    sqlite3_stmt *statement = nullptr;
    expect(sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) ==
               SQLITE_OK,
           "test can prepare an FTS5 column query");
    expect(sqlite3_step(statement) == SQLITE_ROW,
           "FTS5 column query returns a row");
    const auto *text = sqlite3_column_text(statement, 0);
    const auto size = sqlite3_column_bytes(statement, 0);
    const std::string value(reinterpret_cast<const char *>(text),
                            static_cast<std::size_t>(size));
    expect(sqlite3_step(statement) == SQLITE_DONE,
           "FTS5 column query returns one row");
    expect(sqlite3_finalize(statement) == SQLITE_OK,
           "FTS5 column query finalizes cleanly");
    expect(sqlite3_close(database) == SQLITE_OK,
           "FTS5 inspection database closes cleanly");
    return value;
}

void test_field_aware_fts(const std::filesystem::path &path) {
    remove_database(path);
    auto record = make_record("usr-fts");
    record.qualified_name = "fixture::namebeacon";
    record.unqualified_name = "namebeacon";
    record.documentation = "docbeacon";
    record.signature = "sigbeacon";
    record.direct_calls = {"callfirst", "callbeacon"};
    record.referenced_fields = {"fieldbeacon"};
    record.referenced_types = {"typebeacon"};
    record.body = "bodybeacon";
    record.source_range.file = "fixtures/pathbeacon.cxx";

    scalps::DefinitionStorage storage(path);
    storage.replace_index(make_generation({record}, make_identity()));

    const std::vector<std::pair<std::string_view, std::string_view>> fields{
        {"names", "namebeacon"},
        {"documentation", "docbeacon"},
        {"signature", "sigbeacon"},
        {"direct_calls", "callbeacon"},
        {"referenced_fields", "fieldbeacon"},
        {"referenced_types", "typebeacon"},
        {"body", "bodybeacon"},
        {"path", "pathbeacon"},
    };
    for (const auto &[matching_field, query] : fields) {
        for (const auto &[searched_field, unused] : fields) {
            (void)unused;
            const auto expected = matching_field == searched_field ? 1U : 0U;
            expect(fts_match_count(path, searched_field, query) == expected,
                   "FTS5 evidence remains in its own field");
        }
    }
    expect(fts_column(path, "direct_calls") == "callfirst\ncallbeacon",
           "list evidence keeps its stable order in FTS5");
}

void test_empty_fts_fields(const std::filesystem::path &path) {
    remove_database(path);
    auto record = make_record("usr-empty-fts");
    record.documentation.clear();
    record.signature.clear();
    record.direct_calls.clear();
    record.referenced_fields.clear();
    record.referenced_types.clear();
    record.body.clear();

    scalps::DefinitionStorage storage(path);
    storage.replace_index(make_generation({record}, make_identity()));

    for (const auto field : {"documentation", "signature", "direct_calls",
                             "referenced_fields", "referenced_types", "body"}) {
        expect(fts_column(path, field).empty(),
               "absent evidence produces an empty FTS5 field");
    }
    expect(fts_match_count(path, "names", "setWrapMode") == 1,
           "empty evidence fields do not prevent other FTS5 matches");
}

void test_creation_and_round_trip(const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    expect(storage.schema_version() == scalps::storage_schema_version,
           "new databases have the current schema version");
    expect(!storage.index_identity().has_value(),
           "new databases are distinguished from completed indexes");

    auto later = make_record();
    auto earlier = make_record("usr-a");
    earlier.kind = scalps::DefinitionKind::function;
    earlier.qualified_name = "fixture::helper";
    earlier.unqualified_name = "helper";
    earlier.identifier_tokens.clear();
    earlier.direct_calls.clear();
    earlier.referenced_fields.clear();
    earlier.referenced_types.clear();
    earlier.documentation.clear();

    auto transaction = storage.begin_transaction();
    storage.insert(later);
    storage.insert(earlier);
    transaction.commit();

    const auto records = storage.definitions();
    expect(records.size() == 2, "committed definitions are retrieved");
    expect_equal(records[0], earlier, "definitions use stable identity order");
    expect_equal(records[1], later, "all evidence fields survive a round trip");
}

void test_exact_names_and_source_neighbors(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto placed_record = [](std::string usr, std::string name,
                                  std::string file, std::size_t offset) {
        auto record = make_record(std::move(usr));
        record.qualified_name = std::move(name);
        record.source_range.file = std::move(file);
        record.source_range.begin = {offset + 1, 1, offset};
        record.source_range.end = {offset + 1, 11, offset + 10};
        record.context_begin = record.source_range.begin;
        return record;
    };
    const auto previous = placed_record(
        "usr-previous", "fixture::previous", "src/editor.cxx", 10);
    const auto first = placed_record(
        "usr-overload-a", "fixture::overloaded", "src/editor.cxx", 20);
    const auto second = placed_record(
        "usr-overload-b", "fixture::overloaded", "src/editor.cxx", 30);
    const auto next =
        placed_record("usr-next", "fixture::next", "src/editor.cxx", 40);
    const auto other_file = placed_record(
        "usr-other", "fixture::overloaded", "src/other.cxx", 5);

    scalps::DefinitionStorage storage(path);
    auto transaction = storage.begin_transaction();
    for (const auto &record :
         {next, other_file, second, previous, first}) {
        storage.insert(record);
    }
    transaction.commit();

    const auto matches = storage.definitions_named("fixture::overloaded");
    expect(matches.size() == 3 && matches[0] == first &&
               matches[1] == second && matches[2] == other_file,
           "exact qualified-name matches use written source order");
    expect(storage.definitions_named("fixture::Overloaded").empty(),
           "qualified-name lookup is case-sensitive");

    const auto neighbors = storage.definition_neighbors(first.identity(), 1, 2);
    expect(neighbors.previous ==
               std::vector<scalps::DefinitionRecord>{previous},
           "the closest preceding definition is returned");
    expect(neighbors.next ==
               std::vector<scalps::DefinitionRecord>({second, next}),
           "following definitions are returned in source order");
    const auto boundaries =
        storage.definition_neighbors(previous.identity(), 2, 0);
    expect(boundaries.previous.empty() && boundaries.next.empty(),
           "file boundaries and zero neighbor counts are handled");
}

void test_complete_index_replacement(const std::filesystem::path &path) {
    remove_database(path);
    const auto old_record = make_record("usr-old");
    const auto old_identity = make_identity();
    expect(old_identity.ranking_configuration_version ==
               scalps::current_ranking_configuration_version,
           "new index identities use the current ranking configuration");
    auto new_record = make_record("usr-new");
    new_record.qualified_name = "fixture::replacement";
    new_record.unqualified_name = "replacement";
    new_record.identifier_tokens.clear();
    new_record.direct_calls.clear();
    new_record.referenced_fields.clear();
    new_record.referenced_types.clear();
    auto new_identity = make_identity("sha256:new-hash");
    new_identity.extractor_version = 2;
    new_identity.ranking_configuration_version = 3;

    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            make_generation({old_record}, old_identity, make_manifest()));
        expect(storage.definitions() ==
                   std::vector<scalps::DefinitionRecord>{old_record},
               "the first replacement stores definitions");
        expect(storage.index_identity() == old_identity,
               "the first replacement stores complete identity metadata");

        const auto new_manifest = make_manifest("sha256:new-command");
        storage.replace_index(
            make_generation({new_record}, new_identity, new_manifest));
        expect(storage.definitions() ==
                   std::vector<scalps::DefinitionRecord>{new_record},
               "replacement removes stale definitions and evidence");
        expect(storage.index_identity() == new_identity,
               "replacement changes identity with definitions");
        expect(storage.input_manifest() == new_manifest,
               "replacement stores the complete input manifest");
        expect(fts_match_count(path, "names", "setWrapMode") == 0,
               "replacement removes stale FTS5 terms");
        expect(fts_match_count(path, "names", "replacement") == 1,
               "replacement adds new FTS5 terms");
        expect(fts_row_count(path) == 1,
               "replacement keeps one FTS5 row per definition");
    }

    scalps::DefinitionStorage reopened(path);
    expect(reopened.definitions() ==
               std::vector<scalps::DefinitionRecord>{new_record},
           "replacement definitions survive reopening");
    expect(reopened.index_identity() == new_identity,
           "replacement identity survives reopening");
    expect(reopened.input_manifest() == make_manifest("sha256:new-command"),
           "replacement input manifest survives reopening");
}

void test_staged_index_snapshot(const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".destination";
    remove_database(destination);
    const auto identity = make_identity();
    const auto manifest = make_manifest();
    const auto record = make_record("usr-staged");
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            make_generation({record}, identity, manifest));
    }

    std::filesystem::path staging_path;
    {
        auto staged =
            scalps::StagedIndex::clone(path, destination, identity);
        staging_path = staged.path();
        expect(staging_path.parent_path() ==
                   std::filesystem::path(destination).parent_path(),
               "the staging database is beside the destination");
        expect(staging_path != path && staging_path != destination,
               "the staging database has a distinct temporary path");
        expect(staged.storage().index_identity() == identity,
               "the staging snapshot keeps the complete identity");
        expect(staged.storage().input_manifest() == manifest &&
                   staged.storage().definitions() ==
                       std::vector<scalps::DefinitionRecord>{record},
               "the staging snapshot contains one complete generation");

        staged.storage().replace_index(
            make_generation({}, make_identity("sha256:staged")));
        scalps::DefinitionStorage original(
            path, scalps::StorageOpenMode::read_only);
        expect(original.index_identity() == identity &&
                   original.definitions() ==
                       std::vector<scalps::DefinitionRecord>{record},
               "changing the staged snapshot leaves the source unchanged");
    }
    expect(!std::filesystem::exists(staging_path),
           "destroying a staged index removes its temporary database");

    auto wrong_identity = identity;
    wrong_identity.compilation_database_hash = "sha256:unexpected";
    try {
        (void)scalps::StagedIndex::clone(path, destination, wrong_identity);
        expect(false, "staging rejects an unexpected source identity");
    } catch (const scalps::StorageError &error) {
        expect(error.primary_code() == SQLITE_MISMATCH,
               "identity mismatch is reported as invalid staged input");
    }

    const auto destination_identity = make_identity("sha256:destination");
    {
        scalps::DefinitionStorage storage(destination);
        storage.replace_index(make_generation({}, destination_identity));
    }
    auto published_identity = make_identity("sha256:published");
    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    const auto published_staging_path = staged.path();
    staged.publish(destination, published_identity);
    expect(staged.path().empty() &&
               !std::filesystem::exists(published_staging_path),
           "publishing consumes the staged database path");
    scalps::DefinitionStorage published(
        destination, scalps::StorageOpenMode::read_only);
    expect(published.index_identity() == published_identity &&
               published.definitions() ==
                   std::vector<scalps::DefinitionRecord>{record},
           "publishing atomically replaces the destination generation");
    scalps::DefinitionStorage original(
        path, scalps::StorageOpenMode::read_only);
    expect(original.index_identity() == identity,
           "publishing the snapshot leaves the source generation readable");
    remove_database(destination);
}

void test_staged_translation_unit_replacements(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".destination";
    remove_database(destination);
    const scalps::IndexInputManifest old_manifest{
        scalps::current_input_manifest_version,
        {make_unit_input(
             "src/reusable.cxx", "sha256:reusable",
             {{scalps::InputPathKind::project, "include/reusable.hxx",
               "sha256:reusable-header"}}),
         make_unit_input(
             "src/changed.cxx", "sha256:changed-old",
             {{scalps::InputPathKind::project, "include/old.hxx",
               "sha256:old-header"}}),
         make_unit_input(
             "src/affected.cxx", "sha256:affected",
             {{scalps::InputPathKind::project, "include/affected.hxx",
               "sha256:affected-old"}}),
         make_unit_input(
             "src/removed.cxx", "sha256:removed",
             {{scalps::InputPathKind::external, "/sdk/removed.hxx",
               "sha256:removed-header"}})}};
    const std::vector<scalps::TranslationUnitArtifact> old_artifacts{
        {"src/reusable.cxx", "sha256:reusable",
         {make_record("usr-reusable")}},
        {"src/changed.cxx", "sha256:changed-old",
         {make_record("usr-changed-old")}},
        {"src/affected.cxx", "sha256:affected",
         {make_record("usr-affected-old")}},
        {"src/removed.cxx", "sha256:removed",
         {make_record("usr-removed")}},
    };
    const auto identity = make_identity();
    const auto searchable = make_record("usr-searchable-old");
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            {identity, old_manifest, old_artifacts, {searchable}});
    }

    const scalps::IncrementalUpdatePlan plan{
        {{"src/reusable.cxx", "sha256:reusable"}},
        {{"src/added.cxx", "sha256:added"}},
        {{{"src/changed.cxx", "sha256:changed-old"},
          {"src/changed.cxx", "sha256:changed-new"}}},
        {{"src/removed.cxx", "sha256:removed"}},
        {{"src/affected.cxx", "sha256:affected"}},
    };
    const std::vector<scalps::TranslationUnitIdentity> current_order{
        {"src/changed.cxx", "sha256:changed-new"},
        {"src/reusable.cxx", "sha256:reusable"},
        {"src/added.cxx", "sha256:added"},
        {"src/affected.cxx", "sha256:affected"},
    };
    const std::vector<scalps::TranslationUnitReplacement> replacements{
        {make_unit_input(
             "src/changed.cxx", "sha256:changed-new",
             {{scalps::InputPathKind::project, "include/new.hxx",
               "sha256:new-header"}}),
         {"src/changed.cxx", "sha256:changed-new",
          {make_record("usr-changed-new")}}},
        {make_unit_input(
             "src/added.cxx", "sha256:added",
             {{scalps::InputPathKind::external, "/generated/added.hxx",
               "sha256:added-header"}}),
         {"src/added.cxx", "sha256:added", {make_record("usr-added")}}},
        {make_unit_input(
             "src/affected.cxx", "sha256:affected",
             {{scalps::InputPathKind::project, "include/affected.hxx",
               "sha256:affected-new"}}),
         {"src/affected.cxx", "sha256:affected",
          {make_record("usr-affected-new")}}},
    };

    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    try {
        staged.apply_translation_unit_replacements(
            plan, current_order,
            {replacements[0], replacements[1]});
        expect(false, "staging rejects an incomplete replacement set");
    } catch (const scalps::StorageError &error) {
        expect(error.primary_code() == SQLITE_MISMATCH &&
                   staged.storage().input_manifest() == old_manifest &&
                   staged.storage().translation_unit_artifacts() ==
                       old_artifacts,
               "failed replacement validation leaves staging unchanged");
    }
    staged.apply_translation_unit_replacements(plan, current_order,
                                                replacements);

    const scalps::IndexInputManifest expected_manifest{
        scalps::current_input_manifest_version,
        {replacements[0].input, old_manifest.translation_units[0],
         replacements[1].input, replacements[2].input}};
    const std::vector<scalps::TranslationUnitArtifact> expected_artifacts{
        replacements[0].artifact, old_artifacts[0], replacements[1].artifact,
        replacements[2].artifact};
    expect(staged.storage().input_manifest() == expected_manifest,
           "staging rebuilds the manifest in current command order");
    expect(staged.storage().translation_unit_artifacts() ==
               expected_artifacts,
           "staging retains only reusable artifacts and successful results");
    expect(staged.storage().definitions() ==
               std::vector<scalps::DefinitionRecord>{searchable},
           "raw replacement leaves searchable rows for the later merge");

    scalps::DefinitionStorage original(path,
                                        scalps::StorageOpenMode::read_only);
    expect(original.input_manifest() == old_manifest &&
               original.translation_unit_artifacts() == old_artifacts,
           "staged replacement leaves original raw inputs unchanged");
    expect(original.definitions() ==
               std::vector<scalps::DefinitionRecord>{searchable},
           "staged replacement leaves the original searchable generation "
           "unchanged");
    remove_database(destination);
}

void test_staged_searchable_record_rebuild(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".destination";
    remove_database(destination);
    const scalps::IndexInputManifest manifest{
        scalps::current_input_manifest_version,
        {make_unit_input("src/first.cxx", "sha256:first"),
         make_unit_input("src/second.cxx", "sha256:second")}};

    auto first = make_record("usr-shared");
    first.identifier_tokens = {"stale"};
    first.direct_calls = {"fixture::fromFirst"};
    auto second = first;
    second.direct_calls = {"fixture::fromSecond"};
    const std::vector<scalps::TranslationUnitArtifact> artifacts{
        {"src/first.cxx", "sha256:first", {first}},
        {"src/second.cxx", "sha256:second", {second}},
    };
    auto stale = make_record("usr-stale");
    stale.qualified_name = "fixture::staleSearchable";
    stale.unqualified_name = "staleSearchable";
    const auto identity = make_identity();
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index({identity, manifest, artifacts, {stale}});
    }

    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    const auto staged_manifest = staged.storage().input_manifest();
    const auto staged_artifacts =
        staged.storage().translation_unit_artifacts();
    const auto merge = staged.rebuild_searchable_records();
    auto expected = first;
    expected.identifier_tokens = {"fixture", "editor", "set", "wrap",
                                  "mode"};
    expected.direct_calls = {"fixture::fromFirst", "fixture::fromSecond"};
    expect(merge.input_appearances == 2 &&
               merge.repeated_appearances == 1 &&
               merge.conflicting_definitions == 0,
           "staging re-merges every raw appearance");
    expect(staged.storage().definitions() ==
               std::vector<scalps::DefinitionRecord>{expected},
           "staging replaces searchable definitions from the complete merge");
    expect(table_row_count(staged.path(), "direct_calls") == 2 &&
               table_row_count(staged.path(), "identifier_tokens") == 5 &&
               fts_match_count(staged.path(), "names", "staleSearchable") ==
                   0 &&
               fts_match_count(staged.path(), "direct_calls", "fromSecond") ==
                   1,
           "staging recreates relationship, token, and FTS rows");
    expect(staged.storage().input_manifest() == staged_manifest &&
               staged.storage().translation_unit_artifacts() ==
                   staged_artifacts,
           "searchable rebuilding leaves staged raw inputs unchanged");

    scalps::DefinitionStorage original(path,
                                        scalps::StorageOpenMode::read_only);
    expect(original.definitions() ==
               std::vector<scalps::DefinitionRecord>{stale},
           "derived-row rebuilding leaves the original generation unchanged");
    remove_database(destination);
}

void test_staged_definition_identity_is_stable(
    const std::filesystem::path &path) {
    const auto first_path = path.string() + ".identity-first";
    const auto second_path = path.string() + ".identity-second";
    const auto destination = path.string() + ".identity-destination";
    remove_database(first_path);
    remove_database(second_path);
    remove_database(destination);
    const auto identity = make_identity();
    const auto first_input = make_unit_input("src/first.cxx", "sha256:first");
    const auto second_input =
        make_unit_input("src/second.cxx", "sha256:second");
    const auto first_record = make_record("usr-z");
    const auto second_record = make_record("usr-a");
    {
        scalps::DefinitionStorage storage(first_path);
        storage.replace_index(
            {identity,
             {scalps::current_input_manifest_version,
              {first_input, second_input}},
             {{first_input.project_file, first_input.command_hash,
               {first_record}},
              {second_input.project_file, second_input.command_hash,
               {second_record}}},
             {}});
    }
    {
        scalps::DefinitionStorage storage(second_path);
        storage.replace_index(
            {identity,
             {scalps::current_input_manifest_version,
              {second_input, first_input}},
             {{second_input.project_file, second_input.command_hash,
               {second_record}},
              {first_input.project_file, first_input.command_hash,
               {first_record}}},
             {make_record("usr-old-row")}});
    }

    auto first = scalps::StagedIndex::clone(first_path, destination, identity);
    auto second =
        scalps::StagedIndex::clone(second_path, destination, identity);
    const auto first_merge = first.rebuild_searchable_records();
    const auto second_merge = second.rebuild_searchable_records();
    expect(first_merge.definitions == second_merge.definitions &&
               first_merge.definitions.size() == 2 &&
               first_merge.definitions[0].identity() ==
                   second_record.identity() &&
               first_merge.definitions[1].identity() ==
                   first_record.identity(),
           "definition identities and order do not depend on artifact or row "
           "insertion order");

    remove_database(first_path);
    remove_database(second_path);
    remove_database(destination);
}

void test_staged_conflicts_reject_searchable_rebuild(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".conflict-destination";
    remove_database(destination);
    const auto identity = make_identity();
    auto expected = make_record("usr-previous");
    auto first = make_record("usr-conflict");
    auto second = first;
    second.signature = "void fixture::Editor::setWrapMode(long mode)";
    const scalps::IndexInputManifest manifest{
        scalps::current_input_manifest_version,
        {make_unit_input("src/shared.cxx", "sha256:first"),
         make_unit_input("src/shared.cxx", "sha256:second"),
         make_unit_input("src/other.cxx", "sha256:other")}};
    const std::vector<scalps::TranslationUnitArtifact> artifacts{
        {"src/shared.cxx", "sha256:first", {first}},
        {"src/shared.cxx", "sha256:second", {second}},
        {"src/other.cxx", "sha256:other", {first}},
    };
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index({identity, manifest, artifacts, {expected}});
    }

    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    const auto staged_manifest = staged.storage().input_manifest();
    const auto staged_artifacts =
        staged.storage().translation_unit_artifacts();
    const auto merge = staged.rebuild_searchable_records();
    expect(merge.conflicting_definitions == 1 &&
               merge.diagnostics.size() == 1 &&
               merge.diagnostics[0].translation_units ==
                   std::vector<std::string>(
                       {"src/other.cxx",
                        "src/shared.cxx [sha256:first]",
                        "src/shared.cxx [sha256:second]"}),
           "a staged conflict diagnoses every contributing command");
    expect(staged.storage().definitions() ==
               std::vector<scalps::DefinitionRecord>{expected},
           "a staged conflict refuses to create publishable searchable rows");
    expect(staged.storage().input_manifest() == staged_manifest &&
               staged.storage().translation_unit_artifacts() ==
                   staged_artifacts,
           "conflict rejection leaves staged raw inputs unchanged");

    remove_database(destination);
}

void test_staged_deletion_removes_derived_evidence(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".deletion-destination";
    remove_database(destination);
    const auto identity = make_identity();
    const auto retained_input = make_unit_input("src/retained.cxx", "sha256:retained");
    const auto removed_input = make_unit_input("src/removed.cxx", "sha256:removed");
    auto retained_header = make_record("usr-header");
    retained_header.direct_calls = {"fixture::retainedCall"};
    auto removed_header = retained_header;
    removed_header.direct_calls = {"fixture::removedOnlyCall"};
    auto removed_source = make_record("usr-removed-source");
    removed_source.qualified_name = "fixture::removedSourceDefinition";
    removed_source.unqualified_name = "removedSourceDefinition";
    removed_source.source_range.file = "src/removed.cxx";
    auto last_appearance = make_record("usr-last-appearance");
    last_appearance.qualified_name = "fixture::lastAppearanceDefinition";
    last_appearance.unqualified_name = "lastAppearanceDefinition";
    {
        scalps::DefinitionStorage storage(path);
        auto old_header = retained_header;
        old_header.direct_calls = {"fixture::removedOnlyCall",
                                   "fixture::retainedCall"};
        storage.replace_index(
            {identity,
             {scalps::current_input_manifest_version,
              {retained_input, removed_input}},
             {{retained_input.project_file, retained_input.command_hash,
               {retained_header}},
              {removed_input.project_file, removed_input.command_hash,
               {removed_header, removed_source, last_appearance}}},
             {old_header, removed_source, last_appearance}});
    }

    const scalps::IncrementalUpdatePlan plan{
        {{retained_input.project_file, retained_input.command_hash}},
        {},
        {},
        {{removed_input.project_file, removed_input.command_hash}},
        {},
    };
    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    staged.apply_translation_unit_replacements(
        plan,
        {{retained_input.project_file, retained_input.command_hash}}, {});
    const auto merge = staged.rebuild_searchable_records();
    auto expected_header = retained_header;
    expected_header.identifier_tokens = {"fixture", "editor", "set", "wrap",
                                         "mode"};
    expect(merge.conflicting_definitions == 0 &&
               staged.storage().definitions() ==
                   std::vector<scalps::DefinitionRecord>{expected_header},
           "deleting a unit retains the shared definition with only retained "
           "evidence");
    expect(table_row_count(staged.path(), "direct_calls") == 1 &&
               fts_match_count(staged.path(), "direct_calls",
                               "removedOnlyCall") == 0 &&
               fts_match_count(staged.path(), "names",
                               "removedSourceDefinition") == 0 &&
               fts_match_count(staged.path(), "names",
                               "lastAppearanceDefinition") == 0,
           "deleting a unit removes source definitions, last appearances, "
           "relationships, and FTS evidence");

    remove_database(destination);
}

void test_staged_replacement_conflict_appears_and_resolves(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto destination = path.string() + ".replacement-destination";
    remove_database(destination);
    const auto identity = make_identity();
    const auto retained_input = make_unit_input("src/retained.cxx", "sha256:retained");
    const auto old_input = make_unit_input("src/replaced.cxx", "sha256:old");
    const auto new_input = make_unit_input("src/replaced.cxx", "sha256:new");
    auto compatible = make_record("usr-replacement");
    auto conflicting = compatible;
    conflicting.body = "{\n    wrap_mode_ = mode + 1;\n}";
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            {identity,
             {scalps::current_input_manifest_version,
              {retained_input, old_input}},
             {{retained_input.project_file, retained_input.command_hash,
               {compatible}},
              {old_input.project_file, old_input.command_hash, {compatible}}},
             {compatible}});
    }

    auto staged = scalps::StagedIndex::clone(path, destination, identity);
    const scalps::IncrementalUpdatePlan introduce_conflict{
        {{retained_input.project_file, retained_input.command_hash}},
        {},
        {{{old_input.project_file, old_input.command_hash},
          {new_input.project_file, new_input.command_hash}}},
        {},
        {},
    };
    const std::vector<scalps::TranslationUnitIdentity> current_order{
        {retained_input.project_file, retained_input.command_hash},
        {new_input.project_file, new_input.command_hash}};
    staged.apply_translation_unit_replacements(
        introduce_conflict, current_order,
        {{new_input,
          {new_input.project_file, new_input.command_hash, {conflicting}}}});
    const auto conflict = staged.rebuild_searchable_records();
    expect(conflict.conflicting_definitions == 1 &&
               staged.storage().definitions() ==
                   std::vector<scalps::DefinitionRecord>{compatible},
           "a conflicting unit replacement is diagnosed without replacing "
           "searchable rows");

    const scalps::IncrementalUpdatePlan resolve_conflict{
        {{retained_input.project_file, retained_input.command_hash}},
        {},
        {},
        {},
        {{new_input.project_file, new_input.command_hash}},
    };
    staged.apply_translation_unit_replacements(
        resolve_conflict, current_order,
        {{new_input,
          {new_input.project_file, new_input.command_hash, {compatible}}}});
    const auto resolved = staged.rebuild_searchable_records();
    auto expected = compatible;
    expected.identifier_tokens = {"fixture", "editor", "set", "wrap",
                                  "mode"};
    expected.normalize_relationships();
    expect(resolved.conflicting_definitions == 0 &&
               staged.storage().definitions() ==
                   std::vector<scalps::DefinitionRecord>{expected},
           "a compatible unit replacement resolves the conflict and rebuilds "
           "searchable rows");

    remove_database(destination);
}

void test_translation_unit_artifact_tables(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    const auto manifest = make_manifest();
    storage.replace_index(make_generation({}, make_identity(), manifest));

    const auto record = make_record("usr-raw");
    storage.replace_index(
        {make_identity(),
         manifest,
         {{manifest.translation_units[0].project_file,
           manifest.translation_units[0].command_hash,
           {record}}},
         {}});
    expect(table_row_count(path, "translation_unit_appearances") == 1,
           "one raw appearance is stored under its command");
    expect(table_row_count(path, "appearance_identifier_tokens") ==
               record.identifier_tokens.size(),
           "raw identifier tokens are stored separately");
    expect(table_row_count(path, "appearance_direct_calls") ==
               record.direct_calls.size(),
           "raw direct calls are stored separately");
    expect(table_row_count(path, "appearance_referenced_fields") ==
               record.referenced_fields.size(),
           "raw referenced fields are stored separately");
    expect(table_row_count(path, "appearance_referenced_types") ==
               record.referenced_types.size(),
           "raw referenced types are stored separately");

    storage.replace_index(make_generation({}, make_identity()));
    expect(table_row_count(path, "translation_unit_appearances") == 0,
           "artifact replacement removes stale raw appearances");
    expect(table_row_count(path, "appearance_direct_calls") == 0 &&
               table_row_count(path, "appearance_referenced_fields") == 0 &&
               table_row_count(path, "appearance_referenced_types") == 0,
           "removing appearances cascades to raw relationship evidence");
}

void test_translation_unit_artifacts_round_trip(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::IndexInputManifest manifest;
    manifest.translation_units = {
        make_unit_input(
            "src/first.cxx", "sha256:first",
            {{scalps::InputPathKind::project, "include/shared.hxx",
              "sha256:shared"}}),
        make_unit_input(
            "src/second.cxx", "sha256:second",
            {{scalps::InputPathKind::project, "include/shared.hxx",
              "sha256:shared"}}),
        make_unit_input(
            "src/first.cxx", "sha256:first-debug",
            {{scalps::InputPathKind::external, "/opt/sdk/config.hxx",
              "sha256:config"}}),
    };

    auto first_header = make_record("usr-inline-header");
    first_header.source_range.file = "include/shared.hxx";
    first_header.direct_calls = {"fixture::fromFirst"};
    auto second_header = first_header;
    second_header.direct_calls = {"fixture::fromSecond"};
    auto debug_definition = make_record("usr-debug-command");
    debug_definition.source_range.file = "src/first.cxx";
    const std::vector<scalps::TranslationUnitArtifact> artifacts{
        {"src/first.cxx", "sha256:first", {first_header}},
        {"src/second.cxx", "sha256:second", {second_header}},
        {"src/first.cxx", "sha256:first-debug", {debug_definition}},
    };

    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index({make_identity(), manifest, artifacts, {}});
        expect(storage.input_manifest() == manifest,
               "artifact storage replaces its input manifest");
        expect(storage.translation_unit_artifacts() == artifacts,
               "raw appearances retain command and evidence order");
    }

    scalps::DefinitionStorage reopened(path,
                                       scalps::StorageOpenMode::read_only);
    expect(reopened.input_manifest() == manifest,
           "reopening recovers per-command dependencies");
    expect(reopened.translation_unit_artifacts() == artifacts,
           "reopening recovers raw appearances and command identities");
}

void test_translation_unit_artifact_write_validation(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    storage.replace_index(
        make_generation({}, make_identity(), make_manifest()));

    const auto expect_rejected = [&](const scalps::IndexInputManifest &manifest,
                                     const std::vector<
                                         scalps::TranslationUnitArtifact>
                                         &artifacts,
                                     std::string_view message) {
        try {
            storage.replace_index(
                {make_identity(), manifest, artifacts, {}});
        } catch (const scalps::StorageError &error) {
            expect(error.primary_code() == SQLITE_MISMATCH, message);
            return;
        }
        expect(false, message);
    };

    auto incomplete = make_manifest();
    incomplete.translation_units[0].command_hash.clear();
    expect_rejected(incomplete, {},
                    "incomplete command metadata is rejected");

    auto duplicate_commands = make_manifest();
    duplicate_commands.translation_units.push_back(
        duplicate_commands.translation_units[0]);
    expect_rejected(duplicate_commands, {},
                    "duplicate compound command identities are rejected");

    const auto manifest = make_manifest();
    expect_rejected(manifest,
                    {{"src/wrong.cxx", "sha256:command", {}}},
                    "an artifact cannot claim a different manifest owner");

    const auto duplicate = make_record("usr-duplicate-appearance");
    expect_rejected(manifest,
                    {{"src/editor.cxx", "sha256:command",
                      {duplicate, duplicate}}},
                    "one command cannot own a duplicate definition identity");

    auto incomplete_definition = make_record();
    incomplete_definition.usr.clear();
    expect_rejected(manifest,
                    {{"src/editor.cxx", "sha256:command",
                      {incomplete_definition}}},
                    "incomplete raw definition identity is rejected");

    auto missing_effective = make_manifest();
    missing_effective.translation_units[0].effective_command_hash.clear();
    expect_rejected(missing_effective, {},
                    "missing effective command hash is rejected");

    auto queried_incomplete = make_manifest();
    queried_incomplete.translation_units[0].query_protocol_version = 1;
    expect_rejected(queried_incomplete, {},
                    "queried provenance without driver or config hash is "
                    "rejected");

    auto unqueried_with_driver = make_manifest();
    unqueried_with_driver.translation_units[0].resolved_driver =
        "/usr/bin/g++";
    expect_rejected(unqueried_with_driver, {},
                    "unqueried provenance with a resolved driver is rejected");

    auto queried_complete = make_manifest();
    queried_complete.translation_units[0].query_protocol_version = 1;
    queried_complete.translation_units[0].resolved_driver = "/usr/bin/g++";
    queried_complete.translation_units[0].query_configuration_hash =
        "sha256:query-config";
    queried_complete.translation_units[0].effective_command_hash =
        "sha256:effective-queried";
    storage.replace_index(
        make_generation({}, make_identity(), queried_complete));
    expect(storage.input_manifest() == queried_complete,
           "queried command provenance round-trips through storage");
    {
        scalps::DefinitionStorage reopened(path,
                                           scalps::StorageOpenMode::read_only);
        expect(reopened.input_manifest() == queried_complete,
               "reopened storage retains queried command provenance");
    }
    storage.replace_index(
        make_generation({}, make_identity(), make_manifest()));

    auto incompatible = manifest;
    ++incompatible.version;
    try {
        storage.replace_index({make_identity(), incompatible, {}, {}});
        expect(false, "incompatible artifact manifest version is rejected");
    } catch (const scalps::StorageError &error) {
        expect(std::string_view(error.what()).find("replace index failed") !=
                   std::string_view::npos,
               "artifact manifest validation names the generation operation");
    }

    expect(storage.input_manifest() == make_manifest(),
           "failed artifact validation preserves the prior manifest");
}

void test_empty_replacement_and_optional_revision(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    storage.replace_index(
        make_generation({make_record()}, make_identity()));

    auto identity = make_identity("sha256:empty-index");
    identity.source_revision.reset();
    storage.replace_index(make_generation({}, identity));

    expect(storage.definitions().empty(),
           "an empty replacement removes every stale definition");
    expect(storage.index_identity() == identity,
           "an empty replacement remains a complete index");
    expect(fts_row_count(path) == 0,
           "an empty replacement removes every stale FTS5 row");
}

void test_failed_replacement_preserves_previous_index(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    const auto old_record = make_record("usr-old");
    const auto old_identity = make_identity();
    storage.replace_index(make_generation({old_record}, old_identity));

    const auto duplicate = make_record("usr-duplicate");
    bool rejected_duplicate = false;
    try {
        storage.replace_index(make_generation(
            {duplicate, duplicate}, make_identity("sha256:duplicate")));
    } catch (const scalps::StorageError &error) {
        rejected_duplicate = error.primary_code() == SQLITE_CONSTRAINT;
    }
    expect(rejected_duplicate,
           "a replacement with duplicate definitions is rejected");
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{old_record},
           "a failed replacement restores definitions removed earlier");
    expect(storage.index_identity() == old_identity,
           "a failed replacement restores the previous identity");
    expect(fts_match_count(path, "names", "setWrapMode") == 1,
           "a failed replacement restores the previous FTS5 row");
    expect(fts_match_count(path, "names", "duplicate") == 0,
           "a failed replacement leaves no partial FTS5 row");

    auto invalid_evidence = make_record("usr-invalid");
    invalid_evidence.direct_calls.push_back(std::string("before\0after", 12));
    bool rejected_evidence = false;
    try {
        storage.replace_index(make_generation(
            {invalid_evidence}, make_identity("sha256:invalid")));
    } catch (const scalps::StorageError &error) {
        rejected_evidence = error.code() == SQLITE_MISMATCH;
    }
    expect(rejected_evidence, "invalid evidence aborts a complete replacement");
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{old_record},
           "invalid evidence leaves the previous definitions usable");
    expect(storage.index_identity() == old_identity,
           "invalid evidence leaves the previous identity usable");
    expect(fts_match_count(path, "names", "setWrapMode") == 1,
           "invalid evidence preserves the previous FTS5 row");
}

void test_invalid_identity_preserves_previous_index(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    const auto old_record = make_record("usr-old");
    const auto old_identity = make_identity();
    storage.replace_index(make_generation({old_record}, old_identity));

    auto invalid = make_identity();
    invalid.compilation_database_hash.clear();
    bool rejected = false;
    try {
        storage.replace_index(make_generation({}, invalid));
    } catch (const scalps::StorageError &error) {
        rejected = error.code() == SQLITE_MISMATCH;
    }
    expect(rejected, "an incomplete replacement identity is rejected");
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{old_record},
           "identity validation happens before definitions are removed");
    expect(storage.index_identity() == old_identity,
           "identity validation leaves previous metadata unchanged");
}

void test_uncommitted_transaction_rolls_back(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    {
        auto transaction = storage.begin_transaction();
        storage.insert(make_record());
    }
    expect(storage.definitions().empty(),
           "an uncommitted transaction rolls back on scope exit");
    expect(fts_row_count(path) == 0,
           "an uncommitted transaction rolls back its FTS5 row");
}

void test_insert_without_outer_transaction_persists(
    const std::filesystem::path &path) {
    remove_database(path);
    const auto expected = make_record();
    {
        scalps::DefinitionStorage storage(path);
        storage.insert(expected);
    }
    {
        scalps::DefinitionStorage storage(path);
        const auto records = storage.definitions();
        expect(records == std::vector<scalps::DefinitionRecord>{expected},
               "a savepoint-only insert persists after reopening");
    }
}

void test_transaction_keeps_storage_alive(const std::filesystem::path &path) {
    remove_database(path);
    const auto expected = make_record();
    std::optional<scalps::StorageTransaction> transaction;
    {
        scalps::DefinitionStorage storage(path);
        transaction.emplace(storage.begin_transaction());
        storage.insert(expected);
    }
    transaction->commit();
    transaction.reset();

    scalps::DefinitionStorage storage(path);
    const auto records = storage.definitions();
    expect(records == std::vector<scalps::DefinitionRecord>{expected},
           "a transaction safely outlives its storage handle");
}

void test_definition_kinds_round_trip(const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    const std::vector<scalps::DefinitionKind> kinds{
        scalps::DefinitionKind::function,
        scalps::DefinitionKind::method,
        scalps::DefinitionKind::constructor,
        scalps::DefinitionKind::destructor,
        scalps::DefinitionKind::conversion_function,
    };

    auto transaction = storage.begin_transaction();
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        auto record = make_record("usr-" + std::to_string(index));
        record.kind = kinds[index];
        storage.insert(record);
    }
    transaction.commit();

    const auto records = storage.definitions();
    expect(records.size() == kinds.size(),
           "all supported definition kinds are retrieved");
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        expect(records[index].kind == kinds[index],
               "definition kind survives a round trip");
    }
}

void test_failure_rolls_back_complete_record(
    const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    bool rejected_duplicate = false;
    bool returned_extended_code = false;
    try {
        auto transaction = storage.begin_transaction();
        const auto record = make_record();
        storage.insert(record);
        storage.insert(record);
        transaction.commit();
    } catch (const scalps::StorageError &error) {
        rejected_duplicate = error.primary_code() == SQLITE_CONSTRAINT;
        returned_extended_code = error.code() == SQLITE_CONSTRAINT_UNIQUE;
    }
    expect(rejected_duplicate, "duplicate definition identities are rejected");
    expect(returned_extended_code,
           "constraint errors retain SQLite's extended result code");
    expect(storage.definitions().empty(),
           "a failed transaction leaves no definition or evidence rows");
}

void test_embedded_nul_is_rejected(const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    auto record = make_record();
    record.direct_calls.push_back(std::string("before\0after", 12));
    bool rejected = false;
    try {
        storage.insert(record);
    } catch (const scalps::StorageError &error) {
        rejected = error.code() == SQLITE_MISMATCH;
    }
    expect(rejected, "embedded NUL bytes are rejected instead of truncated");
    expect(storage.definitions().empty(),
           "failed evidence insertion leaves no partial definition");
}

void overwrite_schema_version(const std::filesystem::path &path,
                              std::string_view value) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can reopen the database directly");
    sqlite3_stmt *statement = nullptr;
    expect(sqlite3_prepare_v2(database,
                              "UPDATE metadata SET value = ? "
                              "WHERE key = 'schema_version'",
                              -1, &statement, nullptr) == SQLITE_OK,
           "test can prepare a schema-version update");
    expect(sqlite3_bind_text(statement, 1, value.data(),
                             static_cast<int>(value.size()),
                             SQLITE_TRANSIENT) == SQLITE_OK,
           "test can bind a schema version");
    expect(sqlite3_step(statement) == SQLITE_DONE,
           "test can update the schema version");
    expect(sqlite3_finalize(statement) == SQLITE_OK,
           "test schema-version statement finalizes cleanly");
    expect(sqlite3_close(database) == SQLITE_OK,
           "test database closes cleanly");
}

void execute_sql(const std::filesystem::path &path, const char *sql,
                 std::string_view message) {
    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database for metadata changes");
    expect(sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK,
           message);
    expect(sqlite3_close(database) == SQLITE_OK,
           "metadata test database closes cleanly");
}

void test_manifest_version_loading(const std::filesystem::path &path) {
    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            make_generation({}, make_identity(), make_manifest()));
        auto incompatible = make_manifest();
        ++incompatible.version;
        bool rejected = false;
        try {
            storage.replace_index(
                make_generation({}, make_identity(), incompatible));
        } catch (const scalps::StorageError &error) {
            rejected = error.primary_code() == SQLITE_MISMATCH;
        }
        expect(rejected,
               "replacement rejects an incompatible manifest version");
    }

    execute_sql(path,
                "UPDATE metadata SET value = '99' "
                "WHERE key = 'input_manifest_version'",
                "test can change the stored manifest version");
    {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
        expect(storage.input_manifest().version == 99,
               "reading preserves an incompatible manifest version");
    }

    execute_sql(path,
                "DELETE FROM metadata "
                "WHERE key = 'input_manifest_version'",
                "test can remove the stored manifest version");
    scalps::DefinitionStorage storage(path, scalps::StorageOpenMode::read_only);
    expect(storage.input_manifest().version == 0,
           "reading represents a missing manifest version explicitly");
}

void test_artifact_read_validation(const std::filesystem::path &path) {
    const auto write_one_artifact = [&] {
        scalps::DefinitionStorage storage(path);
        const auto manifest = make_manifest();
        storage.replace_index(
            {make_identity(),
             manifest,
             {{"src/editor.cxx", "sha256:command", {make_record()}}},
             {}});
    };

    remove_database(path);
    write_one_artifact();
    execute_sql(path,
                "UPDATE translation_unit_dependencies SET ordinal = 2",
                "test can make dependency ordinals noncontiguous");
    try {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
        (void)storage.input_manifest();
        expect(false, "noncontiguous dependency ordinals are rejected");
    } catch (const scalps::StorageError &error) {
        expect(error.code() == SQLITE_CORRUPT,
               "dependency ordinal corruption is reported");
    }

    remove_database(path);
    write_one_artifact();
    execute_sql(path,
                "UPDATE translation_unit_appearances SET ordinal = 2",
                "test can make appearance ordinals noncontiguous");
    try {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
        (void)storage.translation_unit_artifacts();
        expect(false, "noncontiguous appearance ordinals are rejected");
    } catch (const scalps::StorageError &error) {
        expect(error.code() == SQLITE_CORRUPT,
               "appearance ordinal corruption is reported");
    }

    remove_database(path);
    write_one_artifact();
    execute_sql(path,
                "INSERT INTO translation_unit_dependencies "
                "(translation_unit_id, ordinal, path_kind, path, "
                "content_hash) VALUES (999, 0, 'project', 'orphan.hxx', "
                "'sha256:orphan')",
                "test can create an orphaned manifest dependency");
    try {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
        (void)storage.input_manifest();
        expect(false, "an orphaned manifest dependency is rejected");
    } catch (const scalps::StorageError &error) {
        const std::string_view message{error.what()};
        expect(error.primary_code() == SQLITE_CONSTRAINT &&
                   message.find("read input manifest failed") !=
                       std::string_view::npos &&
                   message.find("translation_unit_dependencies") !=
                       std::string_view::npos,
               "manifest foreign-key damage names its operation and table");
    }

    remove_database(path);
    write_one_artifact();
    execute_sql(path,
                "INSERT INTO appearance_direct_calls "
                "(appearance_id, ordinal, name) VALUES (999, 0, 'orphan')",
                "test can create orphaned raw relationship evidence");
    try {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
        (void)storage.translation_unit_artifacts();
        expect(false, "orphaned raw relationship evidence is rejected");
    } catch (const scalps::StorageError &error) {
        const std::string_view message{error.what()};
        expect(error.primary_code() == SQLITE_CONSTRAINT &&
                   message.find("read translation-unit artifacts failed") !=
                       std::string_view::npos &&
                   message.find("appearance_direct_calls") !=
                       std::string_view::npos,
               "artifact foreign-key damage names its operation and table");
    }
}

void expect_open_rejected(const std::filesystem::path &path,
                          std::string_view message) {
    bool rejected = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &error) {
        rejected = error.code() == SQLITE_SCHEMA;
    }
    expect(rejected, message);
}

void expect_open_failed(const std::filesystem::path &path,
                        std::string_view message) {
    bool rejected = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &) {
        rejected = true;
    }
    expect(rejected, message);
}

void test_incomplete_and_malformed_identity_is_rejected(
    const std::filesystem::path &path) {
    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    execute_sql(path,
                "INSERT INTO metadata (key, value) "
                "VALUES ('extractor_version', '1')",
                "test can create partial index identity metadata");
    expect_open_rejected(path, "partial index identity metadata is rejected");

    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(make_generation({}, make_identity()));
    }
    execute_sql(path,
                "UPDATE metadata SET value = 'not-an-integer' "
                "WHERE key = 'extractor_version'",
                "test can damage an identity version");
    expect_open_rejected(path, "malformed index identity metadata is rejected");

    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    execute_sql(path,
                "INSERT INTO metadata (key, value) "
                "VALUES ('unexpected_key', 'value')",
                "test can create unknown identity metadata");
    expect_open_rejected(path, "unknown index identity metadata is rejected");
}

void test_unsupported_and_malformed_versions(
    const std::filesystem::path &path) {
    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    const auto previous_version =
        std::to_string(scalps::storage_schema_version - 1);
    overwrite_schema_version(path, previous_version);
    bool unsupported = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::UnsupportedStorageSchemaError &error) {
        unsupported =
            error.code() == SQLITE_SCHEMA &&
            error.actual_version() == scalps::storage_schema_version - 1 &&
            error.expected_version() == scalps::storage_schema_version;
    }
    expect(unsupported, "unsupported schema versions are rejected");

    overwrite_schema_version(path, "not-an-integer");
    bool malformed = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &error) {
        malformed = error.code() == SQLITE_SCHEMA;
    }
    expect(malformed, "malformed schema versions are rejected");
}

void test_incomplete_schema_is_rejected(const std::filesystem::path &path) {
    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }

    sqlite3 *database = nullptr;
    expect(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK,
           "test can open the database before damaging its schema");
    expect(sqlite3_exec(database, "DROP TABLE definition_fts", nullptr, nullptr,
                        nullptr) == SQLITE_OK,
           "test can remove the required FTS5 table");
    expect(sqlite3_close(database) == SQLITE_OK,
           "damaged test database closes cleanly");

    bool rejected = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &error) {
        rejected = error.code() != SQLITE_OK;
    }
    expect(rejected, "an incomplete current-version schema is rejected");

    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    execute_sql(path,
                "DROP TABLE definition_fts;"
                "CREATE VIRTUAL TABLE definition_fts USING fts5(names)",
                "test can replace the FTS5 table with missing fields");
    expect_open_failed(path, "an FTS5 table with missing fields is rejected");

    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    execute_sql(path, "DROP INDEX identifier_tokens_by_token",
                "test can remove the identifier token index");
    expect_open_failed(path, "a missing identifier token index is rejected");
}

void test_concurrent_schema_creation(const std::filesystem::path &path) {
    constexpr std::size_t connection_count = 4;
    for (int attempt = 0; attempt < 10; ++attempt) {
        remove_database(path);
        std::mutex mutex;
        std::condition_variable condition;
        std::size_t ready = 0;
        bool start = false;
        std::vector<std::exception_ptr> errors(connection_count);
        std::vector<std::thread> threads;

        for (std::size_t index = 0; index < connection_count; ++index) {
            threads.emplace_back([&, index] {
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    ++ready;
                    condition.notify_all();
                    condition.wait(lock, [&] { return start; });
                }
                try {
                    scalps::DefinitionStorage storage(path);
                    expect(storage.schema_version() ==
                               scalps::storage_schema_version,
                           "concurrent opener sees the current schema");
                } catch (...) {
                    errors[index] = std::current_exception();
                }
            });
        }

        {
            std::unique_lock<std::mutex> lock(mutex);
            condition.wait(lock, [&] { return ready == connection_count; });
            start = true;
        }
        condition.notify_all();
        for (auto &thread : threads) {
            thread.join();
        }
        for (const auto &error : errors) {
            if (error != nullptr) {
                try {
                    std::rethrow_exception(error);
                } catch (const std::exception &exception) {
                    std::cerr << "concurrent schema creation failed: "
                              << exception.what() << '\n';
                }
                expect(false, "all concurrent schema openers succeed");
            }
        }
    }
}

void test_read_only_open_requires_existing_index(
    const std::filesystem::path &path) {
    remove_database(path);
    bool failed = false;
    try {
        scalps::DefinitionStorage storage(path,
                                          scalps::StorageOpenMode::read_only);
    } catch (const scalps::StorageError &) {
        failed = true;
    }
    expect(failed, "read-only open rejects a missing index");
    expect(!std::filesystem::exists(path),
           "read-only open does not create a missing index");

    execute_sql(path, "PRAGMA application_id = 1",
                "test can create an empty SQLite schema");
    try {
        scalps::DefinitionStorage empty(path,
                                        scalps::StorageOpenMode::read_only);
        expect(false, "read-only open rejects an index without a schema");
    } catch (const scalps::StorageError &error) {
        expect(std::string_view(error.what())
                       .find("not a scalps index: storage schema is missing") !=
                   std::string_view::npos,
               "a missing storage schema has a clear diagnostic");
    }

    remove_database(path);
    execute_sql(path, "CREATE TABLE unrelated (value INTEGER)",
                "test can create a non-scalps database");
    try {
        scalps::DefinitionStorage unrelated(path,
                                            scalps::StorageOpenMode::read_only);
        expect(false, "read-only open rejects a non-scalps database");
    } catch (const scalps::StorageError &error) {
        expect(std::string_view(error.what())
                       .find("not a scalps index: metadata table is missing") !=
                   std::string_view::npos,
               "a non-scalps database has a clear diagnostic");
    }

    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
        storage.replace_index(
            make_generation({make_record()}, make_identity()));
    }
    scalps::DefinitionStorage storage(path, scalps::StorageOpenMode::read_only);
    expect(storage.definitions().size() == 1,
           "read-only open can inspect an existing complete index");

    const auto expect_read_only_rejection = [](auto operation,
                                               std::string_view message) {
        try {
            operation();
        } catch (const scalps::StorageError &error) {
            expect(
                error.primary_code() == SQLITE_READONLY &&
                    std::string_view(error.what()).find("opened read-only") !=
                        std::string_view::npos,
                message);
            return;
        }
        expect(false, message);
    };
    expect_read_only_rejection(
        [&] { (void)storage.begin_transaction(); },
        "read-only storage rejects transactions at the API boundary");
    expect_read_only_rejection(
        [&] { storage.insert(make_record("usr-read-only")); },
        "read-only storage rejects inserts at the API boundary");
    expect_read_only_rejection(
        [&] { storage.replace_index(make_generation({}, make_identity())); },
        "read-only storage rejects replacement at the API boundary");
    expect(storage.definitions().size() == 1,
           "rejected read-only writes leave the index unchanged");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: scalps_storage_test <database-path>\n";
        return 2;
    }

    const std::filesystem::path path = argv[1];
    std::filesystem::create_directories(path.parent_path());
    test_creation_and_round_trip(path);
    test_exact_names_and_source_neighbors(path);
    test_field_aware_fts(path);
    test_empty_fts_fields(path);
    test_complete_index_replacement(path);
    test_staged_index_snapshot(path);
    test_staged_translation_unit_replacements(path);
    test_staged_searchable_record_rebuild(path);
    test_staged_definition_identity_is_stable(path);
    test_staged_conflicts_reject_searchable_rebuild(path);
    test_staged_deletion_removes_derived_evidence(path);
    test_staged_replacement_conflict_appears_and_resolves(path);
    test_translation_unit_artifact_tables(path);
    test_translation_unit_artifacts_round_trip(path);
    test_translation_unit_artifact_write_validation(path);
    test_empty_replacement_and_optional_revision(path);
    test_failed_replacement_preserves_previous_index(path);
    test_invalid_identity_preserves_previous_index(path);
    test_uncommitted_transaction_rolls_back(path);
    test_insert_without_outer_transaction_persists(path);
    test_transaction_keeps_storage_alive(path);
    test_definition_kinds_round_trip(path);
    test_failure_rolls_back_complete_record(path);
    test_embedded_nul_is_rejected(path);
    test_unsupported_and_malformed_versions(path);
    test_manifest_version_loading(path);
    test_artifact_read_validation(path);
    test_incomplete_and_malformed_identity_is_rejected(path);
    test_incomplete_schema_is_rejected(path);
    test_concurrent_schema_creation(path);
    test_read_only_open_requires_existing_index(path);
    remove_database(path);
}
