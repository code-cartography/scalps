#include "scalps/storage.hxx"

#include <sqlite3.h>

#include <charconv>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace scalps {
namespace {

using DatabasePointer = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
using StatementPointer =
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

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

std::string kind_name(DefinitionKind kind) {
    switch (kind) {
    case DefinitionKind::function:
        return "function";
    case DefinitionKind::method:
        return "method";
    case DefinitionKind::constructor:
        return "constructor";
    case DefinitionKind::destructor:
        return "destructor";
    case DefinitionKind::conversion_function:
        return "conversion_function";
    }
    throw StorageError(SQLITE_MISMATCH,
                       "cannot store an unknown definition kind");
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
    body TEXT NOT NULL,
    UNIQUE (usr, source_file, begin_byte_offset)
);
CREATE TABLE identifier_tokens (
    definition_id INTEGER NOT NULL REFERENCES definitions(id) ON DELETE CASCADE,
    ordinal INTEGER NOT NULL CHECK (ordinal >= 0),
    token TEXT NOT NULL,
    PRIMARY KEY (definition_id, ordinal)
);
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
)sql";

constexpr std::string_view insert_definition_sql = R"sql(
INSERT INTO definitions (
    usr, kind, qualified_name, unqualified_name, signature, documentation,
    source_file, begin_line, begin_column, begin_byte_offset,
    end_line, end_column, end_byte_offset, body
) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
)sql";

constexpr std::string_view extractor_version_key = "extractor_version";
constexpr std::string_view compilation_database_hash_key =
    "compilation_database_hash";
constexpr std::string_view ranking_configuration_version_key =
    "ranking_configuration_version";
constexpr std::string_view source_revision_key = "source_revision";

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
            key != source_revision_key) {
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
            "d.end_column, d.end_byte_offset, d.body, it.ordinal, it.token, "
            "dc.ordinal, dc.name, rf.ordinal, rf.name, rt.ordinal, rt.name "
            "FROM definitions AS d "
            "LEFT JOIN identifier_tokens AS it ON it.definition_id = d.id "
            "LEFT JOIN direct_calls AS dc ON dc.definition_id = d.id "
            "LEFT JOIN referenced_fields AS rf ON rf.definition_id = d.id "
            "LEFT JOIN referenced_types AS rt ON rt.definition_id = d.id "
            "LIMIT 0",
            "validate storage schema");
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

void load_evidence(
    sqlite3 *database, std::string_view table, std::string_view value_column,
    const std::unordered_map<sqlite3_int64, std::size_t> &record_indices,
    std::vector<DefinitionRecord> &records,
    std::vector<std::string> DefinitionRecord::*field) {
    const auto sql = "SELECT definition_id, ordinal, " +
                     std::string(value_column) + " FROM " + std::string(table) +
                     " ORDER BY definition_id, ordinal";
    auto statement = prepare(database, sql, "read definition evidence");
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

} // namespace

StorageError::StorageError(int code, const std::string &message)
    : std::runtime_error(message), code_(code) {}

class DefinitionStorage::Implementation {
public:
    explicit Implementation(const std::filesystem::path &path)
        : database_(nullptr, sqlite3_close_v2) {
        sqlite3 *database = nullptr;
        const auto path_text = path.string();
        const auto code = sqlite3_open_v2(
            path_text.c_str(), &database,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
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

        if (!database_has_schema(database_.get())) {
            create_schema_if_needed(database_.get());
        }
        const auto version = read_schema_version(database_.get());
        if (version != storage_schema_version) {
            throw StorageError(SQLITE_SCHEMA,
                               "unsupported storage schema version " +
                                   std::to_string(version) + "; expected " +
                                   std::to_string(storage_schema_version));
        }
        validate_schema(database_.get());
        (void)read_index_identity(database_.get());
    }

    sqlite3 *database() const { return database_.get(); }

    void execute_sql(std::string_view sql, std::string_view operation) {
        execute(database_.get(), sql, operation);
    }

    int version() const { return read_schema_version(database_.get()); }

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
};

DefinitionStorage::DefinitionStorage(const std::filesystem::path &path)
    : implementation_(std::make_shared<Implementation>(path)) {}

DefinitionStorage::~DefinitionStorage() = default;
DefinitionStorage::DefinitionStorage(DefinitionStorage &&) noexcept = default;
DefinitionStorage &
DefinitionStorage::operator=(DefinitionStorage &&) noexcept = default;

StorageTransaction DefinitionStorage::begin_transaction() {
    return StorageTransaction(implementation_);
}

void DefinitionStorage::insert(const DefinitionRecord &record) {
    auto *database = implementation_->database();
    DefinitionSavepoint savepoint(database);
    auto statement = prepare(database, insert_definition_sql,
                             "prepare definition insertion");
    int position = 1;
    bind_text(database, statement.get(), position++, record.usr,
              "bind definition USR");
    bind_text(database, statement.get(), position++, kind_name(record.kind),
              "bind definition kind");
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
    savepoint.release();
}

void DefinitionStorage::replace_index(
    const std::vector<DefinitionRecord> &records,
    const IndexIdentity &identity) {
    validate_index_identity(identity);

    auto transaction = begin_transaction();
    auto *database = implementation_->database();
    execute(database, "DELETE FROM definitions", "remove stale definitions");
    execute(database, "DELETE FROM metadata WHERE key <> 'schema_version'",
            "remove stale index identity");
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
    for (const auto &record : records) {
        insert(record);
    }
    transaction.commit();
}

std::vector<DefinitionRecord> DefinitionStorage::definitions() const {
    auto *database = implementation_->database();
    auto statement = prepare(database,
                             "SELECT id, usr, kind, qualified_name, "
                             "unqualified_name, signature, documentation, "
                             "source_file, begin_line, begin_column, "
                             "begin_byte_offset, end_line, end_column, "
                             "end_byte_offset, body FROM definitions "
                             "ORDER BY usr, source_file, begin_byte_offset",
                             "read definitions");
    std::vector<DefinitionRecord> records;
    std::unordered_map<sqlite3_int64, std::size_t> record_indices;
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
        record.body = column_text(database, statement.get(), 14, "read body");
        record_indices.emplace(id, records.size());
        records.push_back(std::move(record));
    }
    statement.reset();

    load_evidence(database, "identifier_tokens", "token", record_indices,
                  records, &DefinitionRecord::identifier_tokens);
    load_evidence(database, "direct_calls", "name", record_indices, records,
                  &DefinitionRecord::direct_calls);
    load_evidence(database, "referenced_fields", "name", record_indices,
                  records, &DefinitionRecord::referenced_fields);
    load_evidence(database, "referenced_types", "name", record_indices, records,
                  &DefinitionRecord::referenced_types);
    return records;
}

std::optional<IndexIdentity> DefinitionStorage::index_identity() const {
    return read_index_identity(implementation_->database());
}

int DefinitionStorage::schema_version() const {
    return implementation_->version();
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

StorageTransaction &
StorageTransaction::operator=(StorageTransaction &&other) noexcept {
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
