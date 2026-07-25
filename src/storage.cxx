#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <sqlite3.h>
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <system_error>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <vector>

#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"
#include "scalps/extraction.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/merge.hxx"
#include "scalps/search.hxx"

namespace scalps {
namespace {

using DatabasePointer = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
using StatementPointer =
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
using CommandIdentity = std::pair<std::string, std::string>;

CommandIdentity command_identity(const TranslationUnitIdentity &identity) {
    return {identity.project_file, identity.command_hash};
}

CommandIdentity command_identity(const TranslationUnitInput &input) {
    return {input.project_file, input.command_hash};
}

CommandIdentity command_identity(const TranslationUnitArtifact &artifact) {
    return {artifact.project_file, artifact.command_hash};
}

std::string error_message(sqlite3 *database, std::string_view operation,
                          int code) {
    std::ostringstream message;
    message << operation << " failed (SQLite code " << code << ')';
    if (database != nullptr) {
        message << ": " << sqlite3_errmsg(database);
    }
    return message.str();
}

[[noreturn]] void throw_error(sqlite3 *database, std::string_view operation,
                              int code) {
    throw StorageError(code, error_message(database, operation, code));
}

void check(sqlite3 *database, std::string_view operation, int code) {
    if (code != SQLITE_OK) {
        throw_error(database, operation, code);
    }
}

std::filesystem::path create_staging_path(
    const std::filesystem::path &destination) {
    llvm::SmallString<256> path;
    const auto model = destination.string() + ".stage-%%%%%%%%";
    const auto error = llvm::sys::fs::createUniqueFile(model, path);
    if (error) {
        throw std::runtime_error("cannot create staging database beside '" +
                                 destination.string() + "': " +
                                 error.message());
    }
    return std::string(path);
}

void remove_database_files(const std::filesystem::path &path) noexcept {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(path.string() + "-journal", ignored);
    std::filesystem::remove(path.string() + "-shm", ignored);
    std::filesystem::remove(path.string() + "-wal", ignored);
}

void copy_database_snapshot(const std::filesystem::path &source,
                            const std::filesystem::path &destination) {
    DatabasePointer source_database(nullptr, sqlite3_close_v2);
    DatabasePointer destination_database(nullptr, sqlite3_close_v2);
    sqlite3 *raw_source = nullptr;
    const auto source_text = source.string();
    auto code = sqlite3_open_v2(source_text.c_str(), &raw_source,
                               SQLITE_OPEN_READONLY, nullptr);
    source_database.reset(raw_source);
    if (code != SQLITE_OK) {
        throw_error(source_database.get(),
                    "open source index '" + source_text + "' for staging",
                    code);
    }
    check(source_database.get(), "set source staging busy timeout",
          sqlite3_busy_timeout(source_database.get(), 5000));

    sqlite3 *raw_destination = nullptr;
    const auto destination_text = destination.string();
    code = sqlite3_open_v2(destination_text.c_str(), &raw_destination,
                          SQLITE_OPEN_READWRITE, nullptr);
    destination_database.reset(raw_destination);
    if (code != SQLITE_OK) {
        throw_error(destination_database.get(),
                    "create staging index '" + destination_text + "'", code);
    }
    check(destination_database.get(), "set staging destination busy timeout",
          sqlite3_busy_timeout(destination_database.get(), 5000));

    std::unique_ptr<sqlite3_backup, decltype(&sqlite3_backup_finish)> backup(
        sqlite3_backup_init(destination_database.get(), "main",
                            source_database.get(), "main"),
        sqlite3_backup_finish);
    if (!backup) {
        throw_error(destination_database.get(), "initialize index snapshot",
                    sqlite3_extended_errcode(destination_database.get()));
    }
    code = sqlite3_backup_step(backup.get(), -1);
    if (code != SQLITE_DONE) {
        throw_error(destination_database.get(), "copy index snapshot", code);
    }
    code = sqlite3_backup_finish(backup.release());
    if (code != SQLITE_OK) {
        throw_error(destination_database.get(), "finish index snapshot", code);
    }
}

StatementPointer prepare(sqlite3 *database, std::string_view sql,
                         std::string_view operation) {
    sqlite3_stmt *raw_statement = nullptr;
    const auto code =
        sqlite3_prepare_v2(database, sql.data(), static_cast<int>(sql.size()),
                           &raw_statement, nullptr);
    if (code != SQLITE_OK) {
        throw_error(database, operation, code);
    }
    return {raw_statement, sqlite3_finalize};
}

void execute(sqlite3 *database, std::string_view sql,
             std::string_view operation) {
    auto statement = prepare(database, sql, operation);
    const auto code = sqlite3_step(statement.get());
    if (code != SQLITE_DONE) {
        throw_error(database, operation, code);
    }
}

class DefinitionSavepoint {
public:
    explicit DefinitionSavepoint(sqlite3 *database) : database_(database) {
        execute(database_, "SAVEPOINT insert_definition",
                "begin definition insertion");
    }

    ~DefinitionSavepoint() {
        if (active_) {
            sqlite3_exec(database_, "ROLLBACK TO SAVEPOINT insert_definition",
                         nullptr, nullptr, nullptr);
            sqlite3_exec(database_, "RELEASE SAVEPOINT insert_definition",
                         nullptr, nullptr, nullptr);
        }
    }

    DefinitionSavepoint(const DefinitionSavepoint &) = delete;
    DefinitionSavepoint &operator=(const DefinitionSavepoint &) = delete;

    void release() {
        execute(database_, "RELEASE SAVEPOINT insert_definition",
                "finish definition insertion");
        active_ = false;
    }

private:
    sqlite3 *database_;
    bool active_ = true;
};

void bind_text(sqlite3 *database, sqlite3_stmt *statement, int position,
               std::string_view value, std::string_view operation) {
    if (value.find('\0') != std::string_view::npos) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: text contains an embedded NUL byte");
    }
    if (value.size() >
        static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw StorageError(SQLITE_TOOBIG, std::string(operation) +
                                              " failed: text is too large");
    }
    check(database, operation,
          sqlite3_bind_text(statement, position, value.data(),
                            static_cast<int>(value.size()), SQLITE_TRANSIENT));
}

sqlite3_int64 to_sqlite_integer(std::size_t value, std::string_view operation) {
    if (value >
        static_cast<std::size_t>(std::numeric_limits<sqlite3_int64>::max())) {
        throw StorageError(SQLITE_TOOBIG, std::string(operation) +
                                              " failed: integer is too large");
    }
    return static_cast<sqlite3_int64>(value);
}

void bind_integer(sqlite3 *database, sqlite3_stmt *statement, int position,
                  std::size_t value, std::string_view operation) {
    check(database, operation,
          sqlite3_bind_int64(statement, position,
                             to_sqlite_integer(value, operation)));
}

void expect_done(sqlite3 *database, sqlite3_stmt *statement,
                 std::string_view operation) {
    const auto code = sqlite3_step(statement);
    if (code != SQLITE_DONE) {
        throw_error(database, operation, code);
    }
}

std::string column_text(sqlite3 *database, sqlite3_stmt *statement, int column,
                        std::string_view operation) {
    if (sqlite3_column_type(statement, column) != SQLITE_TEXT) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: expected a text column");
    }
    const auto *text = sqlite3_column_text(statement, column);
    const auto size = sqlite3_column_bytes(statement, column);
    if (text == nullptr) {
        if (size == 0) {
            return {};
        }
        throw_error(database, operation, sqlite3_extended_errcode(database));
    }
    return {reinterpret_cast<const char *>(text),
            static_cast<std::size_t>(size)};
}

std::size_t column_size(sqlite3_stmt *statement, int column,
                        std::string_view operation) {
    if (sqlite3_column_type(statement, column) != SQLITE_INTEGER) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: expected an integer column");
    }
    const auto value = sqlite3_column_int64(statement, column);
    if (value < 0 || static_cast<std::uintmax_t>(value) >
                         std::numeric_limits<std::size_t>::max()) {
        throw StorageError(
            SQLITE_RANGE,
            std::string(operation) +
                " failed: integer is outside the supported range");
    }
    return static_cast<std::size_t>(value);
}

DefinitionKind parse_kind(std::string_view name) {
    if (name == "function") {
        return DefinitionKind::function;
    }
    if (name == "method") {
        return DefinitionKind::method;
    }
    if (name == "constructor") {
        return DefinitionKind::constructor;
    }
    if (name == "destructor") {
        return DefinitionKind::destructor;
    }
    if (name == "conversion_function") {
        return DefinitionKind::conversion_function;
    }
    throw StorageError(SQLITE_MISMATCH,
                       "cannot read unknown definition kind '" +
                           std::string(name) + "'");
}

constexpr std::string_view schema_sql = R"sql(
CREATE TABLE metadata (
    key TEXT PRIMARY KEY NOT NULL,
    value TEXT NOT NULL
);
CREATE TABLE definitions (
    id INTEGER PRIMARY KEY,
    usr TEXT NOT NULL,
    kind TEXT NOT NULL CHECK (kind IN (
        'function', 'method', 'constructor', 'destructor',
        'conversion_function'
    )),
    qualified_name TEXT NOT NULL,
    unqualified_name TEXT NOT NULL,
    signature TEXT NOT NULL,
    documentation TEXT NOT NULL,
    source_file TEXT NOT NULL,
    begin_line INTEGER NOT NULL CHECK (begin_line >= 0),
    begin_column INTEGER NOT NULL CHECK (begin_column >= 0),
    begin_byte_offset INTEGER NOT NULL CHECK (begin_byte_offset >= 0),
    end_line INTEGER NOT NULL CHECK (end_line >= 0),
    end_column INTEGER NOT NULL CHECK (end_column >= 0),
    end_byte_offset INTEGER NOT NULL CHECK (end_byte_offset >= 0),
    context_begin_line INTEGER NOT NULL CHECK (context_begin_line >= 0),
    context_begin_column INTEGER NOT NULL CHECK (context_begin_column >= 0),
    context_begin_byte_offset INTEGER NOT NULL
        CHECK (context_begin_byte_offset >= 0),
    body TEXT NOT NULL,
    UNIQUE (usr, source_file, begin_byte_offset)
);
CREATE TABLE identifier_tokens (
    definition_id INTEGER NOT NULL REFERENCES definitions(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    token TEXT NOT NULL,
    PRIMARY KEY (definition_id, ordinal)
);
CREATE INDEX identifier_tokens_by_token
    ON identifier_tokens(token, definition_id);
CREATE TABLE direct_calls (
    definition_id INTEGER NOT NULL REFERENCES definitions(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (definition_id, ordinal)
);
CREATE TABLE referenced_fields (
    definition_id INTEGER NOT NULL REFERENCES definitions(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (definition_id, ordinal)
);
CREATE TABLE referenced_types (
    definition_id INTEGER NOT NULL REFERENCES definitions(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (definition_id, ordinal)
);
CREATE TABLE translation_units (
    id INTEGER PRIMARY KEY,
    ordinal INTEGER NOT NULL UNIQUE CHECK (ordinal >= 0),
    project_file TEXT NOT NULL,
    command_hash TEXT NOT NULL,
    effective_command_hash TEXT NOT NULL,
    resolved_driver TEXT NOT NULL,
    query_protocol_version INTEGER NOT NULL
        CHECK (query_protocol_version >= 0),
    query_configuration_hash TEXT NOT NULL,
    UNIQUE (project_file, command_hash)
);
CREATE TABLE translation_unit_dependencies (
    translation_unit_id INTEGER NOT NULL
        REFERENCES translation_units(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    path_kind TEXT NOT NULL CHECK (path_kind IN ('project', 'external')),
    path TEXT NOT NULL,
    content_hash TEXT NOT NULL,
    PRIMARY KEY (translation_unit_id, ordinal)
);
CREATE TABLE translation_unit_appearances (
    id INTEGER PRIMARY KEY,
    translation_unit_id INTEGER NOT NULL
        REFERENCES translation_units(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    usr TEXT NOT NULL,
    kind TEXT NOT NULL CHECK (kind IN (
        'function', 'method', 'constructor', 'destructor',
        'conversion_function'
    )),
    qualified_name TEXT NOT NULL,
    unqualified_name TEXT NOT NULL,
    signature TEXT NOT NULL,
    documentation TEXT NOT NULL,
    source_file TEXT NOT NULL,
    begin_line INTEGER NOT NULL CHECK (begin_line >= 0),
    begin_column INTEGER NOT NULL CHECK (begin_column >= 0),
    begin_byte_offset INTEGER NOT NULL CHECK (begin_byte_offset >= 0),
    end_line INTEGER NOT NULL CHECK (end_line >= 0),
    end_column INTEGER NOT NULL CHECK (end_column >= 0),
    end_byte_offset INTEGER NOT NULL CHECK (end_byte_offset >= 0),
    context_begin_line INTEGER NOT NULL CHECK (context_begin_line >= 0),
    context_begin_column INTEGER NOT NULL CHECK (context_begin_column >= 0),
    context_begin_byte_offset INTEGER NOT NULL
        CHECK (context_begin_byte_offset >= 0),
    body TEXT NOT NULL,
    UNIQUE (translation_unit_id, ordinal),
    UNIQUE (translation_unit_id, usr, source_file, begin_byte_offset)
);
CREATE TABLE appearance_identifier_tokens (
    appearance_id INTEGER NOT NULL
        REFERENCES translation_unit_appearances(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    token TEXT NOT NULL,
    PRIMARY KEY (appearance_id, ordinal)
);
CREATE TABLE appearance_direct_calls (
    appearance_id INTEGER NOT NULL
        REFERENCES translation_unit_appearances(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (appearance_id, ordinal)
);
CREATE TABLE appearance_referenced_fields (
    appearance_id INTEGER NOT NULL
        REFERENCES translation_unit_appearances(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (appearance_id, ordinal)
);
CREATE TABLE appearance_referenced_types (
    appearance_id INTEGER NOT NULL
        REFERENCES translation_unit_appearances(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    name TEXT NOT NULL,
    PRIMARY KEY (appearance_id, ordinal)
);
CREATE VIRTUAL TABLE definition_fts USING fts5(
    names,
    documentation,
    signature,
    direct_calls,
    referenced_fields,
    referenced_types,
    body,
    path
);
)sql";

constexpr std::string_view insert_definition_sql = R"sql(
INSERT INTO definitions (
    usr, kind, qualified_name, unqualified_name, signature, documentation,
    source_file, begin_line, begin_column, begin_byte_offset,
    end_line, end_column, end_byte_offset, context_begin_line,
    context_begin_column, context_begin_byte_offset, body
) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
)sql";

constexpr std::string_view extractor_version_key = "extractor_version";
constexpr std::string_view compilation_database_hash_key =
    "compilation_database_hash";
constexpr std::string_view ranking_configuration_version_key =
    "ranking_configuration_version";
constexpr std::string_view source_revision_key = "source_revision";
constexpr std::string_view input_manifest_version_key =
    "input_manifest_version";

bool database_has_schema(sqlite3 *database) {
    auto statement =
        prepare(database,
                "SELECT 1 FROM sqlite_schema "
                "WHERE type = 'table' AND name NOT LIKE 'sqlite_%' "
                "LIMIT 1",
                "inspect database schema");
    const auto code = sqlite3_step(statement.get());
    if (code == SQLITE_ROW) {
        return true;
    }
    if (code == SQLITE_DONE) {
        return false;
    }
    throw_error(database, "inspect database schema", code);
}

bool database_has_table(sqlite3 *database, std::string_view name) {
    auto statement = prepare(database,
                             "SELECT 1 FROM sqlite_schema "
                             "WHERE type = 'table' AND name = ?",
                             "inspect index table");
    bind_text(database, statement.get(), 1, name, "bind index table name");
    const auto code = sqlite3_step(statement.get());
    if (code == SQLITE_ROW) {
        return true;
    }
    if (code == SQLITE_DONE) {
        return false;
    }
    throw_error(database, "inspect index table", code);
}

void create_schema_if_needed(sqlite3 *database) {
    execute(database, "BEGIN IMMEDIATE", "begin schema creation");
    try {
        // Another process may have created the schema while this connection
        // waited for the write lock.
        if (!database_has_schema(database)) {
            const auto code = sqlite3_exec(database, schema_sql.data(), nullptr,
                                           nullptr, nullptr);
            if (code != SQLITE_OK) {
                throw_error(database, "create storage schema", code);
            }
            auto statement = prepare(database,
                                     "INSERT INTO metadata (key, value) "
                                     "VALUES ('schema_version', ?)",
                                     "store schema version");
            const auto version = std::to_string(storage_schema_version);
            bind_text(database, statement.get(), 1, version,
                      "store schema version");
            expect_done(database, statement.get(), "store schema version");
        }
        execute(database, "COMMIT", "commit schema creation");
    } catch (...) {
        sqlite3_exec(database, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

void verify_fts5(sqlite3 *database) {
    const auto create_code = sqlite3_exec(
        database,
        "CREATE VIRTUAL TABLE temp.scalps_fts5_check USING fts5(value)",
        nullptr, nullptr, nullptr);
    if (create_code != SQLITE_OK) {
        throw StorageError(
            create_code,
            "open index failed: SQLite FTS5 support is required: " +
                std::string(sqlite3_errmsg(database)));
    }
    const auto drop_code =
        sqlite3_exec(database, "DROP TABLE temp.scalps_fts5_check", nullptr,
                     nullptr, nullptr);
    if (drop_code != SQLITE_OK) {
        throw_error(database, "finish SQLite FTS5 support check", drop_code);
    }
}

int read_schema_version(sqlite3 *database) {
    auto statement = prepare(database,
                             "SELECT value FROM metadata "
                             "WHERE key = 'schema_version'",
                             "read schema version");
    const auto code = sqlite3_step(statement.get());
    if (code != SQLITE_ROW) {
        if (code == SQLITE_DONE) {
            throw StorageError(
                SQLITE_SCHEMA,
                "read schema version failed: metadata is missing");
        }
        throw_error(database, "read schema version", code);
    }
    const auto value =
        column_text(database, statement.get(), 0, "read schema version");
    int version = 0;
    const auto result =
        std::from_chars(value.data(), value.data() + value.size(), version);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) {
        throw StorageError(
            SQLITE_SCHEMA,
            "read schema version failed: value is not an integer");
    }
    const auto next = sqlite3_step(statement.get());
    if (next != SQLITE_DONE) {
        throw StorageError(SQLITE_SCHEMA,
                           "read schema version failed: metadata is ambiguous");
    }
    return version;
}

int parse_metadata_integer(std::string_view key, std::string_view value) {
    int parsed = 0;
    const auto result =
        std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
        parsed <= 0) {
        throw StorageError(SQLITE_SCHEMA,
                           "read index identity failed: metadata '" +
                               std::string(key) +
                               "' is not a positive integer");
    }
    return parsed;
}

std::optional<IndexIdentity> read_index_identity(sqlite3 *database) {
    auto statement = prepare(database,
                             "SELECT key, value FROM metadata "
                             "WHERE key <> 'schema_version' ORDER BY key",
                             "read index identity");
    std::unordered_map<std::string, std::string> values;
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            break;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read index identity", code);
        }
        auto key = column_text(database, statement.get(), 0,
                               "read index identity key");
        auto value = column_text(database, statement.get(), 1,
                                 "read index identity value");
        values.emplace(std::move(key), std::move(value));
    }

    if (values.empty()) {
        return std::nullopt;
    }

    for (const auto &[key, value] : values) {
        (void)value;
        if (key != extractor_version_key &&
            key != compilation_database_hash_key &&
            key != ranking_configuration_version_key &&
            key != source_revision_key && key != input_manifest_version_key) {
            throw StorageError(SQLITE_SCHEMA,
                               "read index identity failed: unknown metadata "
                               "key '" +
                                   key + "'");
        }
    }

    const auto extractor = values.find(std::string(extractor_version_key));
    const auto database_hash =
        values.find(std::string(compilation_database_hash_key));
    const auto ranking =
        values.find(std::string(ranking_configuration_version_key));
    if (extractor == values.end() || database_hash == values.end() ||
        ranking == values.end()) {
        throw StorageError(
            SQLITE_SCHEMA,
            "read index identity failed: required metadata is incomplete");
    }
    if (database_hash->second.empty()) {
        throw StorageError(
            SQLITE_SCHEMA,
            "read index identity failed: compilation database hash is empty");
    }

    IndexIdentity identity;
    identity.schema_version = read_schema_version(database);
    identity.extractor_version =
        parse_metadata_integer(extractor_version_key, extractor->second);
    identity.compilation_database_hash = database_hash->second;
    identity.ranking_configuration_version = parse_metadata_integer(
        ranking_configuration_version_key, ranking->second);
    const auto revision = values.find(std::string(source_revision_key));
    if (revision != values.end()) {
        if (revision->second.empty()) {
            throw StorageError(
                SQLITE_SCHEMA,
                "read index identity failed: source revision is empty");
        }
        identity.source_revision = revision->second;
    }
    return identity;
}

void validate_index_identity(const IndexIdentity &identity) {
    if (identity.schema_version != storage_schema_version) {
        throw StorageError(
            SQLITE_SCHEMA,
            "replace index failed: identity schema version does not match "
            "the storage schema");
    }
    if (identity.extractor_version <= 0) {
        throw StorageError(
            SQLITE_MISMATCH,
            "replace index failed: extractor version must be positive");
    }
    if (identity.compilation_database_hash.empty()) {
        throw StorageError(
            SQLITE_MISMATCH,
            "replace index failed: compilation database hash is empty");
    }
    if (identity.ranking_configuration_version <= 0) {
        throw StorageError(
            SQLITE_MISMATCH,
            "replace index failed: ranking configuration version must be "
            "positive");
    }
    if (identity.source_revision && identity.source_revision->empty()) {
        throw StorageError(SQLITE_MISMATCH,
                           "replace index failed: source revision is empty");
    }
}

void validate_input_manifest_entries(const IndexInputManifest &manifest,
                                     std::string_view operation) {
    const auto failure = [&](std::string_view detail) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: " + std::string(detail));
    };
    std::set<std::pair<std::string, std::string>> command_identities;
    for (const auto &translation_unit : manifest.translation_units) {
        if (translation_unit.project_file.empty() ||
            translation_unit.command_hash.empty() ||
            translation_unit.effective_command_hash.empty()) {
            failure("translation-unit input is incomplete");
        }
        if (translation_unit.query_protocol_version < 0) {
            failure("query protocol version is negative");
        }
        const bool queried = translation_unit.query_protocol_version != 0;
        if (queried) {
            if (translation_unit.resolved_driver.empty() ||
                translation_unit.query_configuration_hash.empty()) {
                failure("queried translation-unit provenance is incomplete");
            }
        } else if (!translation_unit.resolved_driver.empty() ||
                   !translation_unit.query_configuration_hash.empty()) {
            failure("unqueried translation-unit has query provenance");
        }
        if (!command_identities
                 .emplace(translation_unit.project_file,
                          translation_unit.command_hash)
                 .second) {
            failure("translation-unit command identity is duplicated");
        }
        for (const auto &dependency : translation_unit.dependencies) {
            if (dependency.path.empty() || dependency.content_hash.empty()) {
                failure("dependency input is incomplete");
            }
        }
    }
}

void validate_input_manifest_for_write(const IndexInputManifest &manifest,
                                       std::string_view operation) {
    if (manifest.version != current_input_manifest_version) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: input manifest version is "
                               "incompatible");
    }
    validate_input_manifest_entries(manifest, operation);
}

void insert_metadata(sqlite3 *database, std::string_view key,
                     std::string_view value) {
    auto statement =
        prepare(database, "INSERT INTO metadata (key, value) VALUES (?, ?)",
                "prepare index identity insertion");
    bind_text(database, statement.get(), 1, key, "bind index identity key");
    bind_text(database, statement.get(), 2, value, "bind index identity value");
    expect_done(database, statement.get(), "insert index identity");
}

void validate_schema(sqlite3 *database) {
    prepare(database,
            "SELECT d.id, d.usr, d.kind, d.qualified_name, "
            "d.unqualified_name, d.signature, d.documentation, d.source_file, "
            "d.begin_line, d.begin_column, d.begin_byte_offset, d.end_line, "
            "d.end_column, d.end_byte_offset, d.context_begin_line, "
            "d.context_begin_column, d.context_begin_byte_offset, d.body, "
            "it.ordinal, it.token, "
            "dc.ordinal, dc.name, rf.ordinal, rf.name, rt.ordinal, rt.name "
            "FROM definitions AS d "
            "LEFT JOIN identifier_tokens AS it ON it.definition_id = d.id "
            "LEFT JOIN direct_calls AS dc ON dc.definition_id = d.id "
            "LEFT JOIN referenced_fields AS rf ON rf.definition_id = d.id "
            "LEFT JOIN referenced_types AS rt ON rt.definition_id = d.id "
            "LIMIT 0",
            "validate storage schema");
    prepare(database,
            "SELECT definition_id FROM identifier_tokens "
            "INDEXED BY identifier_tokens_by_token WHERE token = ? LIMIT 0",
            "validate identifier token index");
    prepare(database,
            "SELECT rowid, names, documentation, signature, direct_calls, "
            "referenced_fields, referenced_types, body, path "
            "FROM definition_fts WHERE definition_fts MATCH ? LIMIT 0",
            "validate FTS5 storage schema");
    prepare(database,
            "SELECT tu.ordinal, tu.project_file, tu.command_hash, "
            "tu.effective_command_hash, tu.resolved_driver, "
            "tu.query_protocol_version, tu.query_configuration_hash, "
            "dep.ordinal, dep.path_kind, dep.path, dep.content_hash "
            "FROM translation_units AS tu "
            "LEFT JOIN translation_unit_dependencies AS dep "
            "ON dep.translation_unit_id = tu.id LIMIT 0",
            "validate input manifest schema");
    prepare(database,
            "SELECT a.id, a.translation_unit_id, a.ordinal, a.usr, a.kind, "
            "a.qualified_name, a.unqualified_name, a.signature, "
            "a.documentation, a.source_file, a.begin_line, a.begin_column, "
            "a.begin_byte_offset, a.end_line, a.end_column, "
            "a.end_byte_offset, a.context_begin_line, "
            "a.context_begin_column, a.context_begin_byte_offset, a.body, "
            "it.ordinal, it.token, dc.ordinal, "
            "dc.name, rf.ordinal, rf.name, rt.ordinal, rt.name "
            "FROM translation_unit_appearances AS a "
            "LEFT JOIN appearance_identifier_tokens AS it "
            "ON it.appearance_id = a.id "
            "LEFT JOIN appearance_direct_calls AS dc "
            "ON dc.appearance_id = a.id "
            "LEFT JOIN appearance_referenced_fields AS rf "
            "ON rf.appearance_id = a.id "
            "LEFT JOIN appearance_referenced_types AS rt "
            "ON rt.appearance_id = a.id LIMIT 0",
            "validate translation-unit artifact schema");
}

void insert_input_manifest(sqlite3 *database,
                           const IndexInputManifest &manifest) {
    auto insert_translation_unit = prepare(
        database,
        "INSERT INTO translation_units "
        "(ordinal, project_file, command_hash, effective_command_hash, "
        "resolved_driver, query_protocol_version, query_configuration_hash) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)",
        "prepare translation-unit input insertion");
    auto insert_dependency =
        prepare(database,
                "INSERT INTO translation_unit_dependencies "
                "(translation_unit_id, ordinal, path_kind, path, content_hash) "
                "VALUES (?, ?, ?, ?, ?)",
                "prepare dependency input insertion");

    for (std::size_t unit_index = 0;
         unit_index < manifest.translation_units.size(); ++unit_index) {
        const auto &translation_unit = manifest.translation_units[unit_index];
        sqlite3_reset(insert_translation_unit.get());
        sqlite3_clear_bindings(insert_translation_unit.get());
        bind_integer(database, insert_translation_unit.get(), 1, unit_index,
                     "bind translation-unit ordinal");
        bind_text(database, insert_translation_unit.get(), 2,
                  translation_unit.project_file,
                  "bind translation-unit project file");
        bind_text(database, insert_translation_unit.get(), 3,
                  translation_unit.command_hash,
                  "bind translation-unit command hash");
        bind_text(database, insert_translation_unit.get(), 4,
                  translation_unit.effective_command_hash,
                  "bind translation-unit effective command hash");
        bind_text(database, insert_translation_unit.get(), 5,
                  translation_unit.resolved_driver,
                  "bind translation-unit resolved driver");
        bind_integer(database, insert_translation_unit.get(), 6,
                     static_cast<std::size_t>(
                         translation_unit.query_protocol_version),
                     "bind translation-unit query protocol version");
        bind_text(database, insert_translation_unit.get(), 7,
                  translation_unit.query_configuration_hash,
                  "bind translation-unit query configuration hash");
        expect_done(database, insert_translation_unit.get(),
                    "insert translation-unit input");
        const auto translation_unit_id = sqlite3_last_insert_rowid(database);

        for (std::size_t dependency_index = 0;
             dependency_index < translation_unit.dependencies.size();
             ++dependency_index) {
            const auto &dependency =
                translation_unit.dependencies[dependency_index];
            sqlite3_reset(insert_dependency.get());
            sqlite3_clear_bindings(insert_dependency.get());
            check(database, "bind dependency translation unit",
                  sqlite3_bind_int64(insert_dependency.get(), 1,
                                     translation_unit_id));
            bind_integer(database, insert_dependency.get(), 2, dependency_index,
                         "bind dependency ordinal");
            bind_text(database, insert_dependency.get(), 3,
                      dependency.path_kind == InputPathKind::project
                          ? "project"
                          : "external",
                      "bind dependency path kind");
            bind_text(database, insert_dependency.get(), 4, dependency.path,
                      "bind dependency path");
            bind_text(database, insert_dependency.get(), 5,
                      dependency.content_hash, "bind dependency content hash");
            expect_done(database, insert_dependency.get(),
                        "insert dependency input");
        }
    }
}

void require_contiguous_ordinal(std::size_t actual, std::size_t expected,
                                std::string_view operation);
void validate_foreign_keys(sqlite3 *database, std::string_view operation);

IndexInputManifest read_input_manifest(sqlite3 *database) {
    validate_foreign_keys(database, "read input manifest");
    auto version_statement =
        prepare(database, "SELECT value FROM metadata WHERE key = ?",
                "read input manifest version");
    bind_text(database, version_statement.get(), 1, input_manifest_version_key,
              "bind input manifest version key");
    const auto version_code = sqlite3_step(version_statement.get());
    IndexInputManifest manifest;
    if (version_code == SQLITE_ROW) {
        const auto version_text = column_text(database, version_statement.get(),
                                              0, "read input manifest version");
        manifest.version =
            parse_metadata_integer(input_manifest_version_key, version_text);
    } else if (version_code == SQLITE_DONE) {
        manifest.version = 0;
    } else {
        throw_error(database, "read input manifest version", version_code);
    }

    auto units = prepare(
        database,
        "SELECT id, ordinal, project_file, command_hash, "
        "effective_command_hash, resolved_driver, query_protocol_version, "
        "query_configuration_hash "
        "FROM translation_units ORDER BY ordinal",
        "read translation-unit inputs");
    for (;;) {
        const auto code = sqlite3_step(units.get());
        if (code == SQLITE_DONE) {
            break;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read translation-unit inputs", code);
        }
        const auto unit_id = sqlite3_column_int64(units.get(), 0);
        require_contiguous_ordinal(
            column_size(units.get(), 1,
                        "read translation-unit input ordinal"),
            manifest.translation_units.size(),
            "read translation-unit inputs");
        TranslationUnitInput unit;
        unit.project_file = column_text(database, units.get(), 2,
                                        "read translation-unit project file");
        unit.command_hash = column_text(database, units.get(), 3,
                                        "read translation-unit command hash");
        unit.effective_command_hash = column_text(
            database, units.get(), 4,
            "read translation-unit effective command hash");
        unit.resolved_driver = column_text(
            database, units.get(), 5, "read translation-unit resolved driver");
        unit.query_protocol_version = static_cast<int>(column_size(
            units.get(), 6, "read translation-unit query protocol version"));
        unit.query_configuration_hash = column_text(
            database, units.get(), 7,
            "read translation-unit query configuration hash");
        auto dependencies =
            prepare(database,
                    "SELECT ordinal, path_kind, path, content_hash "
                    "FROM translation_unit_dependencies "
                    "WHERE translation_unit_id = ? ORDER BY ordinal",
                    "read dependency inputs");
        check(database, "bind dependency translation unit",
              sqlite3_bind_int64(dependencies.get(), 1, unit_id));
        for (;;) {
            const auto dependency_code = sqlite3_step(dependencies.get());
            if (dependency_code == SQLITE_DONE) {
                break;
            }
            if (dependency_code != SQLITE_ROW) {
                throw_error(database, "read dependency inputs",
                            dependency_code);
            }
            require_contiguous_ordinal(
                column_size(dependencies.get(), 0,
                            "read dependency input ordinal"),
                unit.dependencies.size(), "read dependency inputs");
            const auto path_kind = column_text(database, dependencies.get(), 1,
                                               "read dependency path kind");
            InputFileIdentity dependency;
            if (path_kind == "project") {
                dependency.path_kind = InputPathKind::project;
            } else if (path_kind == "external") {
                dependency.path_kind = InputPathKind::external;
            } else {
                throw StorageError(SQLITE_MISMATCH,
                                   "read input manifest failed: unknown path "
                                   "kind '" +
                                       path_kind + "'");
            }
            dependency.path = column_text(database, dependencies.get(), 2,
                                          "read dependency path");
            dependency.content_hash = column_text(database, dependencies.get(),
                                                  3, "read dependency hash");
            unit.dependencies.push_back(std::move(dependency));
        }
        manifest.translation_units.push_back(std::move(unit));
    }
    validate_input_manifest_entries(manifest, "read input manifest");
    return manifest;
}

void validate_translation_unit_artifacts(
    const IndexInputManifest &manifest,
    const std::vector<TranslationUnitArtifact> &artifacts,
    std::string_view operation) {
    const auto failure = [&](std::string_view detail) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: " + std::string(detail));
    };
    if (artifacts.size() != manifest.translation_units.size()) {
        failure("every manifest command must have one artifact");
    }
    std::set<std::pair<std::string, std::string>> identities;
    for (std::size_t index = 0; index < artifacts.size(); ++index) {
        const auto &artifact = artifacts[index];
        if (artifact.project_file.empty() || artifact.command_hash.empty()) {
            failure("command identity is incomplete");
        }
        if (!identities.emplace(artifact.project_file, artifact.command_hash)
                 .second) {
            failure("command identity is duplicated");
        }
        const auto &input = manifest.translation_units[index];
        if (artifact.project_file != input.project_file ||
            artifact.command_hash != input.command_hash) {
            failure(
                "artifact owner does not match the manifest command at the "
                "same ordinal");
        }
        std::set<DefinitionIdentity> definitions;
        for (const auto &appearance : artifact.appearances) {
            if (appearance.usr.empty() || appearance.source_range.file.empty()) {
                failure("definition identity is incomplete");
            }
            if (!definitions.insert(appearance.identity()).second) {
                failure("definition identity is duplicated within its "
                        "command");
            }
        }
    }
}

void require_contiguous_ordinal(std::size_t actual, std::size_t expected,
                                std::string_view operation) {
    if (actual != expected) {
        throw StorageError(SQLITE_CORRUPT,
                           std::string(operation) +
                               " failed: ordinals are not contiguous");
    }
}

void validate_foreign_keys(sqlite3 *database, std::string_view operation) {
    const auto validation_operation =
        std::string("validate foreign keys for ") + std::string(operation);
    auto statement = prepare(database, "PRAGMA foreign_key_check",
                             validation_operation);
    const auto code = sqlite3_step(statement.get());
    if (code == SQLITE_ROW) {
        const auto table = column_text(database, statement.get(), 0,
                                       "read foreign-key violation table");
        const auto parent = column_text(database, statement.get(), 2,
                                        "read foreign-key parent table");
        std::string message = std::string(operation) +
                              " failed: foreign-key violation in table '" +
                              table + "'";
        if (sqlite3_column_type(statement.get(), 1) == SQLITE_INTEGER) {
            message += ", rowid " +
                       std::to_string(sqlite3_column_int64(statement.get(), 1));
        }
        message += ", references table '" + parent + "', constraint " +
                   std::to_string(column_size(
                       statement.get(), 3,
                       "read foreign-key constraint number"));
        throw StorageError(SQLITE_CONSTRAINT_FOREIGNKEY, message);
    }
    if (code != SQLITE_DONE) {
        throw_error(database, validation_operation, code);
    }
}

std::vector<std::string> load_appearance_list(
    sqlite3 *database, std::string_view table, std::string_view value_column,
    sqlite3_int64 appearance_id) {
    const auto sql = "SELECT ordinal, " + std::string(value_column) +
                     " FROM " + std::string(table) +
                     " WHERE appearance_id = ? ORDER BY ordinal";
    auto statement =
        prepare(database, sql, "prepare raw appearance evidence read");
    check(database, "bind raw appearance evidence owner",
          sqlite3_bind_int64(statement.get(), 1, appearance_id));
    std::vector<std::string> values;
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return values;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read raw appearance evidence", code);
        }
        require_contiguous_ordinal(
            column_size(statement.get(), 0,
                        "read raw appearance evidence ordinal"),
            values.size(), "read raw appearance evidence");
        values.push_back(column_text(database, statement.get(), 1,
                                     "read raw appearance evidence text"));
    }
}

std::vector<TranslationUnitArtifact> load_translation_unit_artifacts(
    sqlite3 *database) {
    validate_foreign_keys(database, "read translation-unit artifacts");
    auto units = prepare(database,
                         "SELECT id, ordinal, project_file, command_hash "
                         "FROM translation_units ORDER BY ordinal",
                         "read translation-unit artifact owners");
    std::vector<TranslationUnitArtifact> artifacts;
    for (;;) {
        const auto code = sqlite3_step(units.get());
        if (code == SQLITE_DONE) {
            break;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read translation-unit artifact owners",
                        code);
        }
        const auto owner = sqlite3_column_int64(units.get(), 0);
        require_contiguous_ordinal(
            column_size(units.get(), 1, "read artifact owner ordinal"),
            artifacts.size(), "read translation-unit artifacts");
        TranslationUnitArtifact artifact;
        artifact.project_file = column_text(
            database, units.get(), 2, "read artifact owner project file");
        artifact.command_hash = column_text(
            database, units.get(), 3, "read artifact owner command hash");

        auto appearances = prepare(
            database,
            "SELECT id, ordinal, usr, kind, qualified_name, "
            "unqualified_name, signature, documentation, source_file, "
            "begin_line, begin_column, begin_byte_offset, end_line, "
            "end_column, end_byte_offset, context_begin_line, "
            "context_begin_column, context_begin_byte_offset, body "
            "FROM translation_unit_appearances "
            "WHERE translation_unit_id = ? ORDER BY ordinal",
            "read translation-unit appearances");
        check(database, "bind translation-unit appearance owner",
              sqlite3_bind_int64(appearances.get(), 1, owner));
        for (;;) {
            const auto appearance_code = sqlite3_step(appearances.get());
            if (appearance_code == SQLITE_DONE) {
                break;
            }
            if (appearance_code != SQLITE_ROW) {
                throw_error(database, "read translation-unit appearances",
                            appearance_code);
            }
            const auto appearance_id =
                sqlite3_column_int64(appearances.get(), 0);
            require_contiguous_ordinal(
                column_size(appearances.get(), 1,
                            "read translation-unit appearance ordinal"),
                artifact.appearances.size(),
                "read translation-unit appearances");
            DefinitionRecord record;
            record.usr = column_text(database, appearances.get(), 2,
                                     "read appearance USR");
            record.kind = parse_kind(column_text(
                database, appearances.get(), 3, "read appearance kind"));
            record.qualified_name = column_text(
                database, appearances.get(), 4,
                "read appearance qualified name");
            record.unqualified_name = column_text(
                database, appearances.get(), 5,
                "read appearance unqualified name");
            record.signature = column_text(database, appearances.get(), 6,
                                           "read appearance signature");
            record.documentation = column_text(
                database, appearances.get(), 7,
                "read appearance documentation");
            record.source_range.file = column_text(
                database, appearances.get(), 8,
                "read appearance source file");
            record.source_range.begin.line = column_size(
                appearances.get(), 9, "read appearance begin line");
            record.source_range.begin.column = column_size(
                appearances.get(), 10, "read appearance begin column");
            record.source_range.begin.byte_offset = column_size(
                appearances.get(), 11,
                "read appearance begin byte offset");
            record.source_range.end.line = column_size(
                appearances.get(), 12, "read appearance end line");
            record.source_range.end.column = column_size(
                appearances.get(), 13, "read appearance end column");
            record.source_range.end.byte_offset = column_size(
                appearances.get(), 14, "read appearance end byte offset");
            record.context_begin.line = column_size(
                appearances.get(), 15, "read appearance context begin line");
            record.context_begin.column = column_size(
                appearances.get(), 16,
                "read appearance context begin column");
            record.context_begin.byte_offset = column_size(
                appearances.get(), 17,
                "read appearance context begin byte offset");
            record.body = column_text(database, appearances.get(), 18,
                                      "read appearance body");
            record.identifier_tokens = load_appearance_list(
                database, "appearance_identifier_tokens", "token",
                appearance_id);
            record.direct_calls = load_appearance_list(
                database, "appearance_direct_calls", "name", appearance_id);
            record.referenced_fields = load_appearance_list(
                database, "appearance_referenced_fields", "name",
                appearance_id);
            record.referenced_types = load_appearance_list(
                database, "appearance_referenced_types", "name",
                appearance_id);
            artifact.appearances.push_back(std::move(record));
        }
        artifacts.push_back(std::move(artifact));
    }
    validate_translation_unit_artifacts(read_input_manifest(database),
                                        artifacts,
                                        "read translation-unit artifacts");
    return artifacts;
}

sqlite3_int64 find_translation_unit_owner(
    sqlite3 *database, const TranslationUnitArtifact &artifact) {
    auto statement = prepare(
        database,
        "SELECT id FROM translation_units "
        "WHERE project_file = ? AND command_hash = ?",
        "prepare translation-unit artifact owner lookup");
    bind_text(database, statement.get(), 1, artifact.project_file,
              "bind artifact project file");
    bind_text(database, statement.get(), 2, artifact.command_hash,
              "bind artifact command hash");
    const auto code = sqlite3_step(statement.get());
    if (code == SQLITE_DONE) {
        throw StorageError(
            SQLITE_MISMATCH,
            "replace translation-unit artifacts failed: command identity "
            "does not belong to the input manifest");
    }
    if (code != SQLITE_ROW) {
        throw_error(database, "find translation-unit artifact owner", code);
    }
    const auto owner = sqlite3_column_int64(statement.get(), 0);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw StorageError(
            SQLITE_CORRUPT,
            "replace translation-unit artifacts failed: command identity "
            "has more than one owner");
    }
    return owner;
}

void insert_appearance_list(sqlite3 *database, sqlite3_int64 appearance_id,
                            std::string_view table,
                            std::string_view value_column,
                            const std::vector<std::string> &values) {
    const auto sql = "INSERT INTO " + std::string(table) +
                     " (appearance_id, ordinal, " +
                     std::string(value_column) + ") VALUES (?, ?, ?)";
    auto statement =
        prepare(database, sql, "prepare raw appearance evidence insertion");
    for (std::size_t ordinal = 0; ordinal < values.size(); ++ordinal) {
        sqlite3_reset(statement.get());
        sqlite3_clear_bindings(statement.get());
        check(database, "bind raw appearance evidence owner",
              sqlite3_bind_int64(statement.get(), 1, appearance_id));
        bind_integer(database, statement.get(), 2, ordinal,
                     "bind raw appearance evidence ordinal");
        bind_text(database, statement.get(), 3, values[ordinal],
                  "bind raw appearance evidence text");
        expect_done(database, statement.get(),
                    "insert raw appearance evidence");
    }
}

void insert_translation_unit_artifact(
    sqlite3 *database, const TranslationUnitArtifact &artifact) {
    const auto owner = find_translation_unit_owner(database, artifact);
    auto statement = prepare(
        database,
        "INSERT INTO translation_unit_appearances ("
        "translation_unit_id, ordinal, usr, kind, qualified_name, "
        "unqualified_name, signature, documentation, source_file, "
        "begin_line, begin_column, begin_byte_offset, end_line, end_column, "
        "end_byte_offset, context_begin_line, context_begin_column, "
        "context_begin_byte_offset, body) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, "
        "?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        "prepare translation-unit appearance insertion");
    for (std::size_t ordinal = 0; ordinal < artifact.appearances.size();
         ++ordinal) {
        const auto &record = artifact.appearances[ordinal];
        sqlite3_reset(statement.get());
        sqlite3_clear_bindings(statement.get());
        check(database, "bind appearance translation unit",
              sqlite3_bind_int64(statement.get(), 1, owner));
        bind_integer(database, statement.get(), 2, ordinal,
                     "bind appearance ordinal");
        int position = 3;
        bind_text(database, statement.get(), position++, record.usr,
                  "bind appearance USR");
        bind_text(database, statement.get(), position++,
                  definition_kind_name(record.kind), "bind appearance kind");
        bind_text(database, statement.get(), position++, record.qualified_name,
                  "bind appearance qualified name");
        bind_text(database, statement.get(), position++,
                  record.unqualified_name,
                  "bind appearance unqualified name");
        bind_text(database, statement.get(), position++, record.signature,
                  "bind appearance signature");
        bind_text(database, statement.get(), position++, record.documentation,
                  "bind appearance documentation");
        bind_text(database, statement.get(), position++,
                  record.source_range.file, "bind appearance source file");
        bind_integer(database, statement.get(), position++,
                     record.source_range.begin.line,
                     "bind appearance begin line");
        bind_integer(database, statement.get(), position++,
                     record.source_range.begin.column,
                     "bind appearance begin column");
        bind_integer(database, statement.get(), position++,
                     record.source_range.begin.byte_offset,
                     "bind appearance begin byte offset");
        bind_integer(database, statement.get(), position++,
                     record.source_range.end.line,
                     "bind appearance end line");
        bind_integer(database, statement.get(), position++,
                     record.source_range.end.column,
                     "bind appearance end column");
        bind_integer(database, statement.get(), position++,
                     record.source_range.end.byte_offset,
                     "bind appearance end byte offset");
        bind_integer(database, statement.get(), position++,
                     record.context_begin.line,
                     "bind appearance context begin line");
        bind_integer(database, statement.get(), position++,
                     record.context_begin.column,
                     "bind appearance context begin column");
        bind_integer(database, statement.get(), position++,
                     record.context_begin.byte_offset,
                     "bind appearance context begin byte offset");
        bind_text(database, statement.get(), position, record.body,
                  "bind appearance body");
        expect_done(database, statement.get(),
                    "insert translation-unit appearance");

        const auto appearance_id = sqlite3_last_insert_rowid(database);
        insert_appearance_list(database, appearance_id,
                               "appearance_identifier_tokens", "token",
                               record.identifier_tokens);
        insert_appearance_list(database, appearance_id,
                               "appearance_direct_calls", "name",
                               record.direct_calls);
        insert_appearance_list(database, appearance_id,
                               "appearance_referenced_fields", "name",
                               record.referenced_fields);
        insert_appearance_list(database, appearance_id,
                               "appearance_referenced_types", "name",
                               record.referenced_types);
    }
}

std::string join_lines(const std::vector<std::string> &values) {
    // Preserve the record's evidence order while keeping neighboring names
    // from becoming one token in the FTS5 input.
    std::string joined;
    for (const auto &value : values) {
        if (!joined.empty()) {
            joined.push_back('\n');
        }
        joined.append(value);
    }
    return joined;
}

void insert_fts(sqlite3 *database, sqlite3_int64 definition_id,
                const DefinitionRecord &record) {
    auto statement =
        prepare(database,
                "INSERT INTO definition_fts ("
                "rowid, names, documentation, signature, direct_calls, "
                "referenced_fields, referenced_types, body, path"
                ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                "prepare FTS5 definition insertion");
    check(database, "bind FTS5 definition owner",
          sqlite3_bind_int64(statement.get(), 1, definition_id));
    const std::vector<std::string> names{record.qualified_name,
                                         record.unqualified_name};
    const auto name_text = join_lines(names);
    const auto direct_call_text = join_lines(record.direct_calls);
    const auto referenced_field_text = join_lines(record.referenced_fields);
    const auto referenced_type_text = join_lines(record.referenced_types);
    int position = 2;
    bind_text(database, statement.get(), position++, name_text,
              "bind FTS5 names");
    bind_text(database, statement.get(), position++, record.documentation,
              "bind FTS5 documentation");
    bind_text(database, statement.get(), position++, record.signature,
              "bind FTS5 signature");
    bind_text(database, statement.get(), position++, direct_call_text,
              "bind FTS5 direct calls");
    bind_text(database, statement.get(), position++, referenced_field_text,
              "bind FTS5 referenced fields");
    bind_text(database, statement.get(), position++, referenced_type_text,
              "bind FTS5 referenced types");
    bind_text(database, statement.get(), position++, record.body,
              "bind FTS5 body");
    bind_text(database, statement.get(), position, record.source_range.file,
              "bind FTS5 path");
    expect_done(database, statement.get(), "insert FTS5 definition");
}

void insert_list(sqlite3 *database, sqlite3_int64 definition_id,
                 std::string_view table, std::string_view value_column,
                 const std::vector<std::string> &values) {
    const auto sql = "INSERT INTO " + std::string(table) +
                     " (definition_id, ordinal, " + std::string(value_column) +
                     ") VALUES (?, ?, ?)";
    for (std::size_t ordinal = 0; ordinal < values.size(); ++ordinal) {
        auto statement = prepare(database, sql, "prepare definition evidence");
        check(database, "bind definition evidence owner",
              sqlite3_bind_int64(statement.get(), 1, definition_id));
        bind_integer(database, statement.get(), 2, ordinal,
                     "bind definition evidence ordinal");
        bind_text(database, statement.get(), 3, values[ordinal],
                  "bind definition evidence text");
        expect_done(database, statement.get(), "insert definition evidence");
    }
}

std::string placeholders(std::size_t count) {
    std::string result;
    for (std::size_t index = 0; index < count; ++index) {
        if (index != 0) {
            result.push_back(',');
        }
        result.push_back('?');
    }
    return result;
}

void load_evidence(
    sqlite3 *database, std::string_view table, std::string_view value_column,
    const std::unordered_map<sqlite3_int64, std::size_t> &record_indices,
    std::vector<DefinitionRecord> &records,
    std::vector<std::string> DefinitionRecord::*field,
    const std::vector<sqlite3_int64> *selected_ids = nullptr) {
    const auto sql = "SELECT definition_id, ordinal, " +
                     std::string(value_column) + " FROM " + std::string(table) +
                     (selected_ids == nullptr
                          ? std::string{}
                          : " WHERE definition_id IN (" +
                                placeholders(selected_ids->size()) + ")") +
                     " ORDER BY definition_id, ordinal";
    auto statement = prepare(database, sql, "read definition evidence");
    if (selected_ids != nullptr) {
        for (std::size_t index = 0; index < selected_ids->size(); ++index) {
            check(database, "bind selected definition evidence owner",
                  sqlite3_bind_int64(statement.get(),
                                     static_cast<int>(index + 1),
                                     (*selected_ids)[index]));
        }
    }
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read definition evidence", code);
        }
        if (sqlite3_column_type(statement.get(), 0) != SQLITE_INTEGER) {
            throw StorageError(
                SQLITE_MISMATCH,
                "read definition evidence failed: expected an owner integer");
        }
        const auto definition_id = sqlite3_column_int64(statement.get(), 0);
        column_size(statement.get(), 1, "read definition evidence ordinal");
        const auto record = record_indices.find(definition_id);
        if (record == record_indices.end()) {
            throw StorageError(
                SQLITE_CONSTRAINT_FOREIGNKEY,
                "read definition evidence failed: owner does not exist");
        }
        (records[record->second].*field)
            .push_back(column_text(database, statement.get(), 2,
                                   "read definition evidence"));
    }
}

struct LoadedDefinitions {
    std::vector<DefinitionRecord> records;
    std::unordered_map<sqlite3_int64, std::size_t> record_indices;
};

LoadedDefinitions load_definitions(
    sqlite3 *database,
    const std::vector<sqlite3_int64> *selected_ids = nullptr) {
    LoadedDefinitions loaded;
    if (selected_ids != nullptr && selected_ids->empty()) {
        return loaded;
    }

    auto sql = std::string(
        "SELECT id, usr, kind, qualified_name, unqualified_name, signature, "
        "documentation, source_file, begin_line, begin_column, "
        "begin_byte_offset, end_line, end_column, end_byte_offset, "
        "context_begin_line, context_begin_column, "
        "context_begin_byte_offset, body "
        "FROM definitions");
    if (selected_ids != nullptr) {
        sql += " WHERE id IN (" + placeholders(selected_ids->size()) + ')';
    }
    sql += " ORDER BY usr, source_file, begin_byte_offset";
    auto statement = prepare(database, sql, "read definitions");
    if (selected_ids != nullptr) {
        for (std::size_t index = 0; index < selected_ids->size(); ++index) {
            check(database, "bind selected definition owner",
                  sqlite3_bind_int64(statement.get(),
                                     static_cast<int>(index + 1),
                                     (*selected_ids)[index]));
        }
    }

    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            break;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "read definitions", code);
        }

        const auto id = sqlite3_column_int64(statement.get(), 0);
        DefinitionRecord record;
        record.usr =
            column_text(database, statement.get(), 1, "read definition USR");
        record.kind = parse_kind(
            column_text(database, statement.get(), 2, "read definition kind"));
        record.qualified_name =
            column_text(database, statement.get(), 3, "read qualified name");
        record.unqualified_name =
            column_text(database, statement.get(), 4, "read unqualified name");
        record.signature =
            column_text(database, statement.get(), 5, "read signature");
        record.documentation =
            column_text(database, statement.get(), 6, "read documentation");
        record.source_range.file =
            column_text(database, statement.get(), 7, "read source file");
        record.source_range.begin.line =
            column_size(statement.get(), 8, "read begin line");
        record.source_range.begin.column =
            column_size(statement.get(), 9, "read begin column");
        record.source_range.begin.byte_offset =
            column_size(statement.get(), 10, "read begin byte offset");
        record.source_range.end.line =
            column_size(statement.get(), 11, "read end line");
        record.source_range.end.column =
            column_size(statement.get(), 12, "read end column");
        record.source_range.end.byte_offset =
            column_size(statement.get(), 13, "read end byte offset");
        record.context_begin.line =
            column_size(statement.get(), 14, "read context begin line");
        record.context_begin.column =
            column_size(statement.get(), 15, "read context begin column");
        record.context_begin.byte_offset = column_size(
            statement.get(), 16, "read context begin byte offset");
        record.body = column_text(database, statement.get(), 17, "read body");
        loaded.record_indices.emplace(id, loaded.records.size());
        loaded.records.push_back(std::move(record));
    }
    statement.reset();

    load_evidence(database, "identifier_tokens", "token", loaded.record_indices,
                  loaded.records, &DefinitionRecord::identifier_tokens,
                  selected_ids);
    load_evidence(database, "direct_calls", "name", loaded.record_indices,
                  loaded.records, &DefinitionRecord::direct_calls,
                  selected_ids);
    load_evidence(database, "referenced_fields", "name", loaded.record_indices,
                  loaded.records, &DefinitionRecord::referenced_fields,
                  selected_ids);
    load_evidence(database, "referenced_types", "name", loaded.record_indices,
                  loaded.records, &DefinitionRecord::referenced_types,
                  selected_ids);
    return loaded;
}

void sort_in_source_order(std::vector<DefinitionRecord> &definitions) {
    std::sort(definitions.begin(), definitions.end(),
              [](const auto &left, const auto &right) {
                  return std::tie(left.source_range.file,
                                  left.source_range.begin.byte_offset,
                                  left.usr) <
                         std::tie(right.source_range.file,
                                  right.source_range.begin.byte_offset,
                                  right.usr);
              });
}

std::vector<sqlite3_int64> exact_qualified_name_ids(
    sqlite3 *database, std::string_view qualified_name) {
    auto statement = prepare(
        database,
        "SELECT id FROM definitions WHERE qualified_name = ? "
        "ORDER BY source_file, begin_byte_offset, usr",
        "prepare exact qualified-name lookup");
    bind_text(database, statement.get(), 1, qualified_name,
              "bind exact qualified name");
    std::vector<sqlite3_int64> ids;
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return ids;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "retrieve exact qualified names", code);
        }
        ids.push_back(sqlite3_column_int64(statement.get(), 0));
    }
}

std::vector<sqlite3_int64> neighboring_definition_ids(
    sqlite3 *database, const DefinitionIdentity &target, std::size_t limit,
    bool previous) {
    if (limit == 0) {
        return {};
    }
    const auto comparison = previous ? "<" : ">";
    const auto direction = previous ? "DESC" : "ASC";
    const auto sql =
        "SELECT id FROM definitions WHERE source_file = ? AND "
        "(begin_byte_offset " +
        std::string(comparison) +
        " ? OR (begin_byte_offset = ? AND usr " + std::string(comparison) +
        " ?)) ORDER BY begin_byte_offset " + std::string(direction) +
        ", usr " + std::string(direction) + " LIMIT ?";
    auto statement = prepare(database, sql, "prepare definition neighbors");
    bind_text(database, statement.get(), 1, target.file,
              "bind neighbor source file");
    bind_integer(database, statement.get(), 2, target.begin_byte_offset,
                 "bind neighbor begin byte offset");
    bind_integer(database, statement.get(), 3, target.begin_byte_offset,
                 "bind equal neighbor begin byte offset");
    bind_text(database, statement.get(), 4, target.usr,
              "bind neighbor USR");
    bind_integer(database, statement.get(), 5, limit,
                 "bind neighbor limit");
    std::vector<sqlite3_int64> ids;
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return ids;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "retrieve definition neighbors", code);
        }
        ids.push_back(sqlite3_column_int64(statement.get(), 0));
    }
}

std::string_view trim_ascii_space(std::string_view text) {
    const auto is_space = [](char character) {
        return character == ' ' || character == '\t' || character == '\n' ||
               character == '\r' || character == '\f' || character == '\v';
    };
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

using CandidateMap = std::map<sqlite3_int64, CandidateEvidence>;

void discover_exact_names(sqlite3 *database, std::string_view original_query,
                          std::size_t limit, CandidateMap &matches) {
    const auto name = trim_ascii_space(original_query);
    if (name.empty() || limit == 0) {
        return;
    }
    auto statement =
        prepare(database,
                "WITH query(value) AS (VALUES (?)) "
                "SELECT d.id "
                "FROM definitions AS d, query "
                "WHERE d.qualified_name = query.value COLLATE NOCASE "
                "OR d.unqualified_name = query.value COLLATE NOCASE "
                "ORDER BY d.qualified_name = query.value COLLATE NOCASE DESC, "
                "d.unqualified_name = query.value COLLATE NOCASE DESC, "
                "d.usr, d.source_file, "
                "d.begin_byte_offset LIMIT ?",
                "prepare exact-name candidate retrieval");
    bind_text(database, statement.get(), 1, name, "bind exact-name query");
    bind_integer(database, statement.get(), 2, limit,
                 "bind exact-name candidate limit");
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "retrieve exact-name candidates", code);
        }
        matches.try_emplace(sqlite3_column_int64(statement.get(), 0));
    }
}

void enrich_exact_names(sqlite3 *database, std::string_view original_query,
                        const std::vector<sqlite3_int64> &candidate_ids,
                        CandidateMap &matches) {
    const auto name = trim_ascii_space(original_query);
    if (name.empty() || candidate_ids.empty()) {
        return;
    }
    const auto sql =
        "WITH query(value) AS (VALUES (?)) "
        "SELECT d.id, d.qualified_name = query.value COLLATE NOCASE, "
        "d.unqualified_name = query.value COLLATE NOCASE "
        "FROM definitions AS d, query WHERE d.id IN (" +
        placeholders(candidate_ids.size()) + ')';
    auto statement =
        prepare(database, sql, "prepare exact-name evidence enrichment");
    bind_text(database, statement.get(), 1, name,
              "bind exact-name evidence query");
    for (std::size_t index = 0; index < candidate_ids.size(); ++index) {
        check(database, "bind exact-name evidence owner",
              sqlite3_bind_int64(statement.get(), static_cast<int>(index + 2),
                                 candidate_ids[index]));
    }
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return;
        }
        if (code != SQLITE_ROW) {
            throw_error(database, "enrich exact-name evidence", code);
        }
        auto &evidence = matches.at(sqlite3_column_int64(statement.get(), 0));
        evidence.exact_qualified_name = sqlite3_column_int(statement.get(), 1);
        evidence.exact_unqualified_name =
            sqlite3_column_int(statement.get(), 2);
    }
}

void retrieve_identifier_tokens(sqlite3 *database,
                                const std::vector<std::string> &tokens,
                                const std::vector<sqlite3_int64> *candidate_ids,
                                std::optional<std::size_t> limit,
                                CandidateMap &matches) {
    if (tokens.empty() || (limit && *limit == 0) ||
        (candidate_ids != nullptr && candidate_ids->empty())) {
        return;
    }
    std::string rows;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        if (index != 0) {
            rows.push_back(',');
        }
        rows += "(?)";
    }
    auto sql = "WITH query_tokens(token) AS (VALUES " + rows +
               "), query_counts AS ("
               "SELECT token, count(*) AS token_count FROM query_tokens "
               "GROUP BY token), definition_counts AS ("
               "SELECT it.definition_id, it.token, count(*) AS token_count "
               "FROM identifier_tokens AS it "
               "JOIN query_counts AS matched_query "
               "ON matched_query.token = it.token";
    if (candidate_ids != nullptr) {
        sql += " WHERE it.definition_id IN (" +
               placeholders(candidate_ids->size()) + ')';
    }
    sql += " GROUP BY it.definition_id, it.token) "
           "SELECT dc.definition_id, "
           "sum(min(dc.token_count, qc.token_count)) AS matches "
           "FROM definition_counts AS dc "
           "JOIN query_counts AS qc ON qc.token = dc.token "
           "JOIN definitions AS d ON d.id = dc.definition_id "
           "GROUP BY dc.definition_id";
    if (limit) {
        sql += " ORDER BY matches DESC, d.usr, d.source_file, "
               "d.begin_byte_offset LIMIT ?";
    }

    auto statement = prepare(database, sql,
                             candidate_ids == nullptr
                                 ? "prepare identifier candidate retrieval"
                                 : "prepare identifier evidence enrichment");
    int position = 1;
    for (const auto &token : tokens) {
        bind_text(database, statement.get(), position++, token,
                  "bind identifier query token");
    }
    if (candidate_ids != nullptr) {
        for (const auto id : *candidate_ids) {
            check(database, "bind identifier evidence owner",
                  sqlite3_bind_int64(statement.get(), position++, id));
        }
    }
    if (limit) {
        bind_integer(database, statement.get(), position, *limit,
                     "bind identifier candidate limit");
    }
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return;
        }
        if (code != SQLITE_ROW) {
            throw_error(database,
                        candidate_ids == nullptr
                            ? "retrieve identifier candidates"
                            : "enrich identifier evidence",
                        code);
        }
        const auto definition_id = sqlite3_column_int64(statement.get(), 0);
        if (candidate_ids == nullptr) {
            matches.try_emplace(definition_id);
        } else {
            matches.at(definition_id).identifier_token_matches = column_size(
                statement.get(), 1, "read identifier token matches");
        }
    }
}

bool fts_searchable(std::string_view token) {
    return std::any_of(token.begin(), token.end(), [](char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9');
    });
}

std::string quote_fts_token(std::string_view token) {
    std::string quoted{"\""};
    for (const auto character : token) {
        quoted.push_back(character);
        if (character == '"') {
            quoted.push_back('"');
        }
    }
    quoted.push_back('"');
    return quoted;
}

std::string build_fts_expression(const std::vector<std::string> &tokens) {
    std::set<std::string> unique_tokens;
    std::string expression;
    for (const auto &token : tokens) {
        if (!fts_searchable(token) || !unique_tokens.insert(token).second) {
            continue;
        }
        if (!expression.empty()) {
            expression += " OR ";
        }
        expression += quote_fts_token(token);
    }
    return expression;
}

double column_number(sqlite3_stmt *statement, int column,
                     std::string_view operation) {
    const auto type = sqlite3_column_type(statement, column);
    if (type != SQLITE_FLOAT && type != SQLITE_INTEGER) {
        throw StorageError(SQLITE_MISMATCH,
                           std::string(operation) +
                               " failed: expected a numeric column");
    }
    return sqlite3_column_double(statement, column);
}

void retrieve_fts(sqlite3 *database, const std::vector<std::string> &tokens,
                  const std::vector<sqlite3_int64> *candidate_ids,
                  std::optional<std::size_t> limit, CandidateMap &matches) {
    const auto expression = build_fts_expression(tokens);
    if (expression.empty() || (limit && *limit == 0) ||
        (candidate_ids != nullptr && candidate_ids->empty())) {
        return;
    }
    auto sql = std::string("SELECT f.rowid, "
                           "-bm25(definition_fts, 1,0,0,0,0,0,0,0), "
                           "-bm25(definition_fts, 0,1,0,0,0,0,0,0), "
                           "-bm25(definition_fts, 0,0,1,0,0,0,0,0), "
                           "-bm25(definition_fts, 0,0,0,1,0,0,0,0), "
                           "-bm25(definition_fts, 0,0,0,0,1,0,0,0), "
                           "-bm25(definition_fts, 0,0,0,0,0,1,0,0), "
                           "-bm25(definition_fts, 0,0,0,0,0,0,1,0), "
                           "-bm25(definition_fts, 0,0,0,0,0,0,0,1) "
                           "FROM definition_fts AS f "
                           "JOIN definitions AS d ON d.id = f.rowid "
                           "WHERE definition_fts MATCH ?");
    if (candidate_ids != nullptr) {
        sql += " AND f.rowid IN (" + placeholders(candidate_ids->size()) + ')';
    }
    if (limit) {
        sql += " ORDER BY bm25(definition_fts), d.usr, d.source_file, "
               "d.begin_byte_offset LIMIT ?";
    }
    auto statement =
        prepare(database, sql,
                candidate_ids == nullptr ? "prepare FTS candidate retrieval"
                                         : "prepare FTS evidence enrichment");
    bind_text(database, statement.get(), 1, expression,
              candidate_ids == nullptr ? "bind FTS candidate expression"
                                       : "bind FTS evidence expression");
    int position = 2;
    if (candidate_ids != nullptr) {
        for (const auto id : *candidate_ids) {
            check(database, "bind FTS evidence owner",
                  sqlite3_bind_int64(statement.get(), position++, id));
        }
    }
    if (limit) {
        bind_integer(database, statement.get(), position, *limit,
                     "bind FTS candidate limit");
    }
    for (;;) {
        const auto code = sqlite3_step(statement.get());
        if (code == SQLITE_DONE) {
            return;
        }
        if (code != SQLITE_ROW) {
            throw_error(database,
                        candidate_ids == nullptr ? "retrieve FTS candidates"
                                                 : "enrich FTS evidence",
                        code);
        }
        const auto definition_id = sqlite3_column_int64(statement.get(), 0);
        if (candidate_ids == nullptr) {
            matches.try_emplace(definition_id);
            continue;
        }
        auto &lexical = matches.at(definition_id).lexical;
        lexical.names = column_number(statement.get(), 1, "read name match");
        lexical.documentation =
            column_number(statement.get(), 2, "read documentation match");
        lexical.signature =
            column_number(statement.get(), 3, "read signature match");
        lexical.direct_calls =
            column_number(statement.get(), 4, "read direct-call match");
        lexical.referenced_fields =
            column_number(statement.get(), 5, "read referenced-field match");
        lexical.referenced_types =
            column_number(statement.get(), 6, "read referenced-type match");
        lexical.body = column_number(statement.get(), 7, "read body match");
        lexical.path = column_number(statement.get(), 8, "read path match");
    }
}

} // namespace

StorageError::StorageError(int code, const std::string &message)
    : std::runtime_error(message), code_(code) {}

UnsupportedStorageSchemaError::UnsupportedStorageSchemaError(
    int actual_version, int expected_version)
    : StorageError(SQLITE_SCHEMA, "unsupported storage schema version " +
                                      std::to_string(actual_version) +
                                      "; expected " +
                                      std::to_string(expected_version)),
      actual_version_(actual_version), expected_version_(expected_version) {}

class DefinitionStorage::Implementation {
public:
    Implementation(const std::filesystem::path &path, StorageOpenMode mode)
        : database_(nullptr, sqlite3_close_v2), mode_(mode) {
        sqlite3 *database = nullptr;
        const auto path_text = path.string();
        const auto flags = mode == StorageOpenMode::read_only
                               ? SQLITE_OPEN_READONLY
                               : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
        const auto code =
            sqlite3_open_v2(path_text.c_str(), &database, flags, nullptr);
        database_.reset(database);
        if (code != SQLITE_OK) {
            throw_error(database_.get(), "open index '" + path_text + "'",
                        code);
        }
        check(database_.get(), "set database busy timeout",
              sqlite3_busy_timeout(database_.get(), 5000));
        check(database_.get(), "enable extended result codes",
              sqlite3_extended_result_codes(database_.get(), 1));
        check(database_.get(), "enable foreign keys",
              sqlite3_exec(database_.get(), "PRAGMA foreign_keys = ON", nullptr,
                           nullptr, nullptr));
        verify_foreign_keys();
        verify_fts5(database_.get());

        if (!database_has_schema(database_.get())) {
            if (mode == StorageOpenMode::read_only) {
                throw StorageError(
                    SQLITE_SCHEMA,
                    "not a scalps index: storage schema is missing");
            }
            create_schema_if_needed(database_.get());
        }
        if (!database_has_table(database_.get(), "metadata")) {
            throw StorageError(SQLITE_SCHEMA,
                               "not a scalps index: metadata table is missing");
        }
        const auto version = read_schema_version(database_.get());
        if (version != storage_schema_version) {
            throw UnsupportedStorageSchemaError(version,
                                                storage_schema_version);
        }
        validate_schema(database_.get());
        (void)read_index_identity(database_.get());
    }

    sqlite3 *database() const { return database_.get(); }

    void execute_sql(std::string_view sql, std::string_view operation) {
        execute(database_.get(), sql, operation);
    }

    int version() const { return read_schema_version(database_.get()); }

    void require_writable(std::string_view operation) const {
        if (mode_ == StorageOpenMode::read_only) {
            throw StorageError(SQLITE_READONLY, std::string(operation) +
                                                    " failed: index was "
                                                    "opened read-only");
        }
    }

private:
    void verify_foreign_keys() {
        auto statement = prepare(database_.get(), "PRAGMA foreign_keys",
                                 "verify foreign keys");
        if (sqlite3_step(statement.get()) != SQLITE_ROW ||
            sqlite3_column_int(statement.get(), 0) != 1) {
            throw StorageError(SQLITE_ERROR,
                               "enable foreign keys failed: SQLite did not "
                               "enable enforcement");
        }
    }

    DatabasePointer database_;
    StorageOpenMode mode_;
};

DefinitionStorage::DefinitionStorage(const std::filesystem::path &path,
                                     StorageOpenMode mode)
    : implementation_(std::make_shared<Implementation>(path, mode)) {}

DefinitionStorage::~DefinitionStorage() = default;
DefinitionStorage::DefinitionStorage(DefinitionStorage &&) noexcept = default;
DefinitionStorage &DefinitionStorage::operator=(DefinitionStorage &&) noexcept =
    default;

StorageTransaction DefinitionStorage::begin_transaction() {
    implementation_->require_writable("begin storage transaction");
    return StorageTransaction(implementation_);
}

void DefinitionStorage::insert(const DefinitionRecord &record) {
    implementation_->require_writable("insert definition");
    auto *database = implementation_->database();
    DefinitionSavepoint savepoint(database);
    auto statement = prepare(database, insert_definition_sql,
                             "prepare definition insertion");
    int position = 1;
    bind_text(database, statement.get(), position++, record.usr,
              "bind definition USR");
    bind_text(database, statement.get(), position++,
              definition_kind_name(record.kind), "bind definition kind");
    bind_text(database, statement.get(), position++, record.qualified_name,
              "bind qualified name");
    bind_text(database, statement.get(), position++, record.unqualified_name,
              "bind unqualified name");
    bind_text(database, statement.get(), position++, record.signature,
              "bind signature");
    bind_text(database, statement.get(), position++, record.documentation,
              "bind documentation");
    bind_text(database, statement.get(), position++, record.source_range.file,
              "bind source file");
    bind_integer(database, statement.get(), position++,
                 record.source_range.begin.line, "bind begin line");
    bind_integer(database, statement.get(), position++,
                 record.source_range.begin.column, "bind begin column");
    bind_integer(database, statement.get(), position++,
                 record.source_range.begin.byte_offset,
                 "bind begin byte offset");
    bind_integer(database, statement.get(), position++,
                 record.source_range.end.line, "bind end line");
    bind_integer(database, statement.get(), position++,
                 record.source_range.end.column, "bind end column");
    bind_integer(database, statement.get(), position++,
                 record.source_range.end.byte_offset, "bind end byte offset");
    bind_integer(database, statement.get(), position++,
                 record.context_begin.line, "bind context begin line");
    bind_integer(database, statement.get(), position++,
                 record.context_begin.column, "bind context begin column");
    bind_integer(database, statement.get(), position++,
                 record.context_begin.byte_offset,
                 "bind context begin byte offset");
    bind_text(database, statement.get(), position, record.body, "bind body");
    expect_done(database, statement.get(), "insert definition");

    const auto definition_id = sqlite3_last_insert_rowid(database);
    insert_list(database, definition_id, "identifier_tokens", "token",
                record.identifier_tokens);
    insert_list(database, definition_id, "direct_calls", "name",
                record.direct_calls);
    insert_list(database, definition_id, "referenced_fields", "name",
                record.referenced_fields);
    insert_list(database, definition_id, "referenced_types", "name",
                record.referenced_types);
    insert_fts(database, definition_id, record);
    savepoint.release();
}

void DefinitionStorage::replace_index(
    const CompleteIndexGeneration &generation) {
    implementation_->require_writable("replace index");
    validate_index_identity(generation.identity);
    validate_input_manifest_for_write(generation.manifest, "replace index");
    validate_translation_unit_artifacts(
        generation.manifest, generation.translation_units, "replace index");

    auto transaction = begin_transaction();
    auto *database = implementation_->database();
    execute(database, "DELETE FROM definition_fts",
            "remove stale FTS5 definitions");
    execute(database, "DELETE FROM definitions", "remove stale definitions");
    execute(database, "DELETE FROM translation_units",
            "remove stale translation-unit inputs");
    execute(database, "DELETE FROM metadata WHERE key <> 'schema_version'",
            "remove stale index identity");
    insert_metadata(database, extractor_version_key,
                    std::to_string(generation.identity.extractor_version));
    insert_metadata(database, compilation_database_hash_key,
                    generation.identity.compilation_database_hash);
    insert_metadata(database, ranking_configuration_version_key,
                    std::to_string(
                        generation.identity.ranking_configuration_version));
    if (generation.identity.source_revision) {
        insert_metadata(database, source_revision_key,
                        *generation.identity.source_revision);
    }
    insert_metadata(database, input_manifest_version_key,
                    std::to_string(generation.manifest.version));
    insert_input_manifest(database, generation.manifest);
    for (const auto &artifact : generation.translation_units) {
        insert_translation_unit_artifact(database, artifact);
    }
    for (const auto &record : generation.definitions) {
        insert(record);
    }
    transaction.commit();
}

std::vector<TranslationUnitArtifact>
DefinitionStorage::translation_unit_artifacts() const {
    return load_translation_unit_artifacts(implementation_->database());
}

std::vector<ExtractedDefinition> appearances_from_translation_unit_artifacts(
    const std::vector<TranslationUnitArtifact> &artifacts) {
    std::map<std::string, std::size_t> project_file_counts;
    for (const auto &artifact : artifacts) {
        ++project_file_counts[artifact.project_file];
    }

    std::vector<ExtractedDefinition> appearances;
    for (std::size_t command_index = 0; command_index < artifacts.size();
         ++command_index) {
        const auto &artifact = artifacts[command_index];
        auto contributor = artifact.project_file;
        if (project_file_counts.at(artifact.project_file) > 1) {
            contributor += " [" + artifact.command_hash + "]";
        }
        for (const auto &definition : artifact.appearances) {
            appearances.push_back(
                {contributor, definition, command_index});
        }
    }
    return appearances;
}

std::vector<DefinitionRecord> DefinitionStorage::definitions() const {
    return load_definitions(implementation_->database()).records;
}

std::vector<DefinitionRecord> DefinitionStorage::definitions_named(
    std::string_view qualified_name) const {
    auto *database = implementation_->database();
    const auto ids = exact_qualified_name_ids(database, qualified_name);
    auto definitions = load_definitions(database, &ids).records;
    sort_in_source_order(definitions);
    return definitions;
}

DefinitionNeighbors DefinitionStorage::definition_neighbors(
    const DefinitionIdentity &target, std::size_t before,
    std::size_t after) const {
    auto *database = implementation_->database();
    const auto previous_ids =
        neighboring_definition_ids(database, target, before, true);
    const auto next_ids =
        neighboring_definition_ids(database, target, after, false);
    DefinitionNeighbors neighbors{
        load_definitions(database, &previous_ids).records,
        load_definitions(database, &next_ids).records,
    };
    sort_in_source_order(neighbors.previous);
    sort_in_source_order(neighbors.next);
    return neighbors;
}

std::vector<SearchCandidate> DefinitionStorage::candidates(
    const QueryAnalysis &query, std::size_t max_candidates) const {
    if (max_candidates == 0) {
        return {};
    }

    auto *database = implementation_->database();
    CandidateMap matches;
    discover_exact_names(database, query.original_query, max_candidates,
                         matches);
    retrieve_identifier_tokens(database, query.normalized_tokens, nullptr,
                               max_candidates, matches);
    retrieve_fts(database, query.normalized_tokens, nullptr, max_candidates,
                 matches);

    std::vector<sqlite3_int64> merged_ids;
    merged_ids.reserve(matches.size());
    for (const auto &[id, unused] : matches) {
        (void)unused;
        merged_ids.push_back(id);
    }
    enrich_exact_names(database, query.original_query, merged_ids, matches);
    retrieve_identifier_tokens(database, query.normalized_tokens, &merged_ids,
                               std::nullopt, matches);
    retrieve_fts(database, query.normalized_tokens, &merged_ids, std::nullopt,
                 matches);

    std::vector<std::pair<sqlite3_int64, CandidateEvidence>> ordered(
        matches.begin(), matches.end());
    auto loaded = load_definitions(database, &merged_ids);

    std::map<sqlite3_int64, DefinitionIdentity> identities;
    for (const auto &[id, unused] : ordered) {
        (void)unused;
        const auto record = loaded.record_indices.find(id);
        if (record == loaded.record_indices.end()) {
            throw StorageError(SQLITE_CORRUPT,
                               "read candidate identity failed: definition "
                               "does not exist");
        }
        identities.emplace(id, loaded.records[record->second].identity());
    }
    std::sort(ordered.begin(), ordered.end(),
              [&identities](const auto &left, const auto &right) {
                  const auto &left_evidence = left.second;
                  const auto &right_evidence = right.second;
                  if (left_evidence.exact_qualified_name !=
                      right_evidence.exact_qualified_name) {
                      return left_evidence.exact_qualified_name;
                  }
                  if (left_evidence.exact_unqualified_name !=
                      right_evidence.exact_unqualified_name) {
                      return left_evidence.exact_unqualified_name;
                  }
                  if (left_evidence.identifier_token_matches !=
                      right_evidence.identifier_token_matches) {
                      return left_evidence.identifier_token_matches >
                             right_evidence.identifier_token_matches;
                  }
                  if (left_evidence.lexical.total() !=
                      right_evidence.lexical.total()) {
                      return left_evidence.lexical.total() >
                             right_evidence.lexical.total();
                  }
                  return identities.at(left.first) < identities.at(right.first);
              });
    if (ordered.size() > max_candidates) {
        ordered.resize(max_candidates);
    }

    std::vector<SearchCandidate> candidates;
    candidates.reserve(ordered.size());
    for (auto &[id, evidence] : ordered) {
        const auto record = loaded.record_indices.find(id);
        if (record == loaded.record_indices.end()) {
            throw StorageError(SQLITE_CORRUPT,
                               "read candidate failed: definition does not "
                               "exist");
        }
        candidates.push_back(
            {std::move(loaded.records[record->second]), std::move(evidence)});
    }
    return candidates;
}

std::optional<IndexIdentity> DefinitionStorage::index_identity() const {
    return read_index_identity(implementation_->database());
}

IndexInputManifest DefinitionStorage::input_manifest() const {
    return read_input_manifest(implementation_->database());
}

int DefinitionStorage::schema_version() const {
    return implementation_->version();
}

StagedIndex::StagedIndex(std::filesystem::path path)
    : path_(std::move(path)),
      storage_(std::make_unique<DefinitionStorage>(path_)) {}

StagedIndex StagedIndex::clone(const std::filesystem::path &source,
                               const std::filesystem::path &destination,
                               const IndexIdentity &expected_identity) {
    const auto staging_path = create_staging_path(destination);
    try {
        copy_database_snapshot(source, staging_path);
        StagedIndex staged(staging_path);
        const auto actual_identity = staged.storage().index_identity();
        if (!actual_identity) {
            throw StorageError(
                SQLITE_MISMATCH,
                "validate staged index failed: source index is incomplete");
        }
        if (!(*actual_identity == expected_identity)) {
            throw StorageError(
                SQLITE_MISMATCH,
                "validate staged index failed: index identity changed");
        }
        return staged;
    } catch (...) {
        remove_database_files(staging_path);
        throw;
    }
}

StagedIndex::~StagedIndex() {
    storage_.reset();
    if (!path_.empty()) {
        remove_database_files(path_);
    }
}

StagedIndex::StagedIndex(StagedIndex &&other) noexcept
    : path_(std::exchange(other.path_, {})),
      storage_(std::move(other.storage_)) {}

StagedIndex &StagedIndex::operator=(StagedIndex &&other) noexcept {
    if (this != &other) {
        storage_.reset();
        if (!path_.empty()) {
            remove_database_files(path_);
        }
        path_ = std::exchange(other.path_, {});
        storage_ = std::move(other.storage_);
    }
    return *this;
}

void StagedIndex::apply_translation_unit_replacements(
    const IncrementalUpdatePlan &plan,
    const std::vector<TranslationUnitIdentity> &current_order,
    const std::vector<TranslationUnitReplacement> &replacements) {
    const auto failure = [](std::string_view detail) {
        throw StorageError(SQLITE_MISMATCH,
                           "apply staged translation-unit replacements "
                           "failed: " +
                               std::string(detail));
    };
    const auto add_unique = [&](std::set<CommandIdentity> &identities,
                                const TranslationUnitIdentity &identity,
                                std::string_view detail) {
        if (identity.project_file.empty() || identity.command_hash.empty() ||
            !identities.emplace(command_identity(identity)).second) {
            failure(detail);
        }
    };

    std::set<CommandIdentity> planned_stored;
    std::set<CommandIdentity> reusable;
    for (const auto &identity : plan.reusable) {
        add_unique(planned_stored, identity,
                   "stored command classifications overlap");
        reusable.emplace(command_identity(identity));
    }
    std::set<CommandIdentity> expected_replacements;
    for (const auto &changed : plan.changed) {
        add_unique(planned_stored, changed.stored,
                   "stored command classifications overlap");
        add_unique(expected_replacements, changed.current,
                   "current command classifications overlap");
    }
    for (const auto &identity : plan.removed) {
        add_unique(planned_stored, identity,
                   "stored command classifications overlap");
    }
    for (const auto &identity : plan.reextract) {
        add_unique(planned_stored, identity,
                   "stored command classifications overlap");
        add_unique(expected_replacements, identity,
                   "current command classifications overlap");
    }
    for (const auto &identity : plan.added) {
        add_unique(expected_replacements, identity,
                   "current command classifications overlap");
    }
    for (const auto &identity : reusable) {
        if (expected_replacements.count(identity) != 0) {
            failure("current command classifications overlap");
        }
    }

    const auto old_manifest = storage().input_manifest();
    const auto old_artifacts = storage().translation_unit_artifacts();
    std::map<CommandIdentity, const TranslationUnitInput *> retained_inputs;
    std::map<CommandIdentity, const TranslationUnitArtifact *>
        retained_artifacts;
    for (const auto &input : old_manifest.translation_units) {
        retained_inputs.emplace(command_identity(input), &input);
    }
    for (const auto &artifact : old_artifacts) {
        retained_artifacts.emplace(command_identity(artifact), &artifact);
    }
    if (planned_stored.size() != retained_inputs.size()) {
        failure("plan does not classify every stored command");
    }
    for (const auto &identity : planned_stored) {
        if (retained_inputs.count(identity) == 0) {
            failure("plan classifies a command absent from staging");
        }
    }

    std::map<CommandIdentity, const TranslationUnitReplacement *>
        captured_replacements;
    for (const auto &replacement : replacements) {
        const auto input_identity = command_identity(replacement.input);
        if (input_identity != command_identity(replacement.artifact)) {
            failure("replacement input and artifact identities differ");
        }
        if (!captured_replacements.emplace(input_identity, &replacement)
                 .second) {
            failure("replacement command identity is duplicated");
        }
    }
    if (captured_replacements.size() != expected_replacements.size()) {
        failure("successful replacements do not match the update plan");
    }
    for (const auto &identity : expected_replacements) {
        if (captured_replacements.count(identity) == 0) {
            failure("a planned command has no successful replacement");
        }
    }

    std::set<CommandIdentity> ordered_identities;
    IndexInputManifest new_manifest;
    std::vector<TranslationUnitArtifact> new_artifacts;
    new_artifacts.reserve(current_order.size());
    for (const auto &identity : current_order) {
        const auto key = command_identity(identity);
        if (!ordered_identities.emplace(key).second) {
            failure("current command order contains a duplicate identity");
        }
        if (reusable.count(key) != 0) {
            new_manifest.translation_units.push_back(*retained_inputs.at(key));
            new_artifacts.push_back(*retained_artifacts.at(key));
            continue;
        }
        const auto replacement = captured_replacements.find(key);
        if (replacement == captured_replacements.end()) {
            failure("current command order disagrees with the update plan");
        }
        new_manifest.translation_units.push_back(replacement->second->input);
        new_artifacts.push_back(replacement->second->artifact);
    }
    std::set<CommandIdentity> expected_current = reusable;
    expected_current.insert(expected_replacements.begin(),
                            expected_replacements.end());
    if (ordered_identities != expected_current) {
        failure("current command order does not cover every current command");
    }

    validate_input_manifest_for_write(
        new_manifest, "apply staged translation-unit replacements");
    validate_translation_unit_artifacts(
        new_manifest, new_artifacts,
        "apply staged translation-unit replacements");

    auto transaction = storage().begin_transaction();
    auto *database = storage().implementation_->database();
    execute(database, "DELETE FROM translation_units",
            "remove staged translation-unit inputs");
    auto remove_manifest_version =
        prepare(database, "DELETE FROM metadata WHERE key = ?",
                "prepare staged input manifest version removal");
    bind_text(database, remove_manifest_version.get(), 1,
              input_manifest_version_key,
              "bind staged input manifest version key");
    expect_done(database, remove_manifest_version.get(),
                "remove staged input manifest version");
    insert_metadata(database, input_manifest_version_key,
                    std::to_string(new_manifest.version));
    insert_input_manifest(database, new_manifest);
    for (const auto &artifact : new_artifacts) {
        insert_translation_unit_artifact(database, artifact);
    }
    transaction.commit();
}

MergeResult StagedIndex::rebuild_searchable_records() {
    const auto artifacts = storage().translation_unit_artifacts();
    auto merge = merge_definitions(
        appearances_from_translation_unit_artifacts(artifacts));
    if (merge.conflicting_definitions != 0) {
        return merge;
    }
    for (auto &definition : merge.definitions) {
        definition.identifier_tokens =
            analyze_identifier(definition.qualified_name);
    }

    auto transaction = storage().begin_transaction();
    auto *database = storage().implementation_->database();
    execute(database, "DELETE FROM definition_fts",
            "remove staged FTS5 definitions");
    execute(database, "DELETE FROM definitions",
            "remove staged derived definitions");
    for (const auto &record : merge.definitions) {
        storage().insert(record);
    }
    transaction.commit();
    return merge;
}

void StagedIndex::publish(const std::filesystem::path &destination,
                          const IndexIdentity &identity,
                          const std::function<void()> &before_install) {
    if (path_.parent_path() != destination.parent_path()) {
        throw std::runtime_error(
            "cannot install staged index atomically: staged index is not "
            "beside the destination");
    }
    validate_index_identity(identity);
    auto transaction = storage().begin_transaction();
    auto *database = storage().implementation_->database();
    execute(database,
            "DELETE FROM metadata WHERE key NOT IN "
            "('schema_version', 'input_manifest_version')",
            "remove prior staged index identity");
    insert_metadata(database, extractor_version_key,
                    std::to_string(identity.extractor_version));
    insert_metadata(database, compilation_database_hash_key,
                    identity.compilation_database_hash);
    insert_metadata(database, ranking_configuration_version_key,
                    std::to_string(identity.ranking_configuration_version));
    if (identity.source_revision) {
        insert_metadata(database, source_revision_key,
                        *identity.source_revision);
    }
    transaction.commit();

    storage_.reset();
    if (before_install) {
        before_install();
    }
    std::error_code error;
    std::filesystem::rename(path_, destination, error);
    if (error) {
        throw std::runtime_error("cannot install staged index '" +
                                 destination.string() + "': " +
                                 error.message());
    }
    path_.clear();
}

StorageTransaction::StorageTransaction(
    std::shared_ptr<DefinitionStorage::Implementation> storage)
    : storage_(std::move(storage)), active_(true) {
    storage_->execute_sql("BEGIN IMMEDIATE", "begin storage transaction");
}

StorageTransaction::~StorageTransaction() {
    if (active_) {
        try {
            storage_->execute_sql("ROLLBACK", "roll back storage transaction");
        } catch (...) {
            // Destructors cannot report rollback errors. A later database
            // operation will still expose a failed or active transaction.
        }
    }
}

StorageTransaction::StorageTransaction(StorageTransaction &&other) noexcept
    : storage_(std::exchange(other.storage_, nullptr)),
      active_(std::exchange(other.active_, false)) {}

StorageTransaction &StorageTransaction::operator=(
    StorageTransaction &&other) noexcept {
    if (this != &other) {
        if (active_) {
            try {
                storage_->execute_sql("ROLLBACK",
                                      "roll back storage transaction");
            } catch (...) {
            }
        }
        storage_ = std::exchange(other.storage_, nullptr);
        active_ = std::exchange(other.active_, false);
    }
    return *this;
}

void StorageTransaction::commit() {
    if (!active_) {
        throw StorageError(SQLITE_MISUSE,
                           "commit storage transaction failed: transaction "
                           "is not active");
    }
    storage_->execute_sql("COMMIT", "commit storage transaction");
    active_ = false;
}

} // namespace scalps
