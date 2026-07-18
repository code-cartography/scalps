#include "scalps/storage.hxx"

#include <sqlite3.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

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
        {"set", "wrap", "mode"},
        "void fixture::Editor::setWrapMode(int mode)",
        "Set the line wrapping mode.\nA second documentation line.",
        {"tests/fixtures/definitions.cxx", {5, 1, 42}, {7, 2, 101}},
        "{\n    wrap_mode_ = mode;\n}",
        {"fixture::readMode", "fixture::notify"},
        {"fixture::Editor::wrap_mode_"},
        {"fixture::Mode", "int"},
    };
}

void expect_equal(const scalps::DefinitionRecord &actual,
                  const scalps::DefinitionRecord &expected,
                  std::string_view message) {
    expect(actual.usr == expected.usr && actual.kind == expected.kind &&
               actual.qualified_name == expected.qualified_name &&
               actual.unqualified_name == expected.unqualified_name &&
               actual.identifier_tokens == expected.identifier_tokens &&
               actual.signature == expected.signature &&
               actual.documentation == expected.documentation &&
               actual.source_range == expected.source_range &&
               actual.body == expected.body &&
               actual.direct_calls == expected.direct_calls &&
               actual.referenced_fields == expected.referenced_fields &&
               actual.referenced_types == expected.referenced_types,
           message);
}

void remove_database(const std::filesystem::path &path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + "-journal");
    std::filesystem::remove(path.string() + "-shm");
    std::filesystem::remove(path.string() + "-wal");
}

void test_creation_and_round_trip(const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    expect(storage.schema_version() == scalps::storage_schema_version,
           "new databases have the current schema version");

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
    try {
        auto transaction = storage.begin_transaction();
        const auto record = make_record();
        storage.insert(record);
        storage.insert(record);
        transaction.commit();
    } catch (const scalps::StorageError &error) {
        rejected_duplicate = (error.code() & 0xff) == SQLITE_CONSTRAINT;
    }
    expect(rejected_duplicate, "duplicate definition identities are rejected");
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

void test_unsupported_and_malformed_versions(
    const std::filesystem::path &path) {
    remove_database(path);
    {
        scalps::DefinitionStorage storage(path);
    }
    overwrite_schema_version(path, "2");
    bool unsupported = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &error) {
        unsupported = error.code() == SQLITE_SCHEMA;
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
    expect(sqlite3_exec(database, "DROP TABLE referenced_types", nullptr,
                        nullptr, nullptr) == SQLITE_OK,
           "test can remove a required table");
    expect(sqlite3_close(database) == SQLITE_OK,
           "damaged test database closes cleanly");

    bool rejected = false;
    try {
        scalps::DefinitionStorage storage(path);
    } catch (const scalps::StorageError &error) {
        rejected = error.code() != SQLITE_OK;
    }
    expect(rejected, "an incomplete current-version schema is rejected");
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
    test_uncommitted_transaction_rolls_back(path);
    test_definition_kinds_round_trip(path);
    test_failure_rolls_back_complete_record(path);
    test_embedded_nul_is_rejected(path);
    test_unsupported_and_malformed_versions(path);
    test_incomplete_schema_is_rejected(path);
    remove_database(path);
}
