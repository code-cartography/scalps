#include <sqlite3.h>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstddef>
#include <optional>
#include <stdexcept>

#include "scalps/storage.hxx"
#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/indexing.hxx"
#include "scalps/search.hxx"

namespace {

scalps::DefinitionRecord make_version1_record(
    std::string usr, scalps::DefinitionKind kind, std::string qualified_name,
    std::string unqualified_name, scalps::SourceRange range) {
    scalps::DefinitionRecord record;
    record.usr = std::move(usr);
    record.kind = kind;
    record.qualified_name = std::move(qualified_name);
    record.unqualified_name = std::move(unqualified_name);
    record.identifier_tokens = {"fixture", "schema"};
    record.signature = "schema get signature";
    record.documentation = "schema get documentation";
    record.source_range = std::move(range);
    record.body = "{ schema_get_body(); }";
    record.direct_calls = {"fixture::schema_get_call"};
    record.referenced_fields = {"fixture::schema_get_field"};
    record.referenced_types = {"fixture::schema_get_type"};
    return record;
}

void prepare_version1_index(const std::filesystem::path &path) {
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:version1-cli-fixture";
    identity.source_revision = "version1-source-revision";

    std::vector<scalps::DefinitionRecord> definitions;
    definitions.push_back(make_version1_record(
        "c:@F@Sch\xC3\xA9ma\\\"Function\\path#\n\t",
        scalps::DefinitionKind::function,
        "fixture::Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction",
        "Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction",
        {"schema/na\xC3\xAFve \"quoted\"\t/function.cxx",
         {static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) +
              2,
          static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) +
              3,
          static_cast<std::size_t>(
              std::numeric_limits<sqlite3_int64>::max()) -
              83},
         {static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) +
              5,
          static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) +
              4,
          static_cast<std::size_t>(
              std::numeric_limits<sqlite3_int64>::max())}}));
    definitions.push_back(make_version1_record(
        "c:@S@SchemaType@F@SchemaMethod#", scalps::DefinitionKind::method,
        "fixture::SchemaType::SchemaMethod", "SchemaMethod",
        {"schema/type.cxx", {6, 3, 101}, {6, 38, 136}}));
    definitions.push_back(make_version1_record(
        "c:@S@SchemaType@F@SchemaType#", scalps::DefinitionKind::constructor,
        "fixture::SchemaType::SchemaType", "SchemaType",
        {"schema/type.cxx", {8, 1, 138}, {10, 2, 190}}));
    definitions.push_back(make_version1_record(
        "c:@S@SchemaType@F@~SchemaType#", scalps::DefinitionKind::destructor,
        "fixture::SchemaType::~SchemaType", "~SchemaType",
        {"schema/type.cxx", {12, 1, 192}, {12, 35, 226}}));
    definitions.push_back(make_version1_record(
        "c:@S@SchemaType@F@operator bool#1",
        scalps::DefinitionKind::conversion_function,
        "fixture::SchemaType::operator bool", "operator bool",
        {"schema/type.cxx", {14, 1, 228}, {16, 2, 275}}));

    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity, {}, {}, definitions});
}

scalps::DefinitionRecord make_context_record(
    std::string usr, std::string qualified_name, std::string_view source,
    std::string_view written, std::size_t line,
    std::size_t context_begin) {
    const auto begin = source.find(written);
    if (begin == std::string_view::npos) {
        throw std::runtime_error("context fixture definition is missing");
    }
    scalps::DefinitionRecord record;
    record.usr = std::move(usr);
    record.qualified_name = std::move(qualified_name);
    const auto separator = record.qualified_name.rfind("::");
    record.unqualified_name = record.qualified_name.substr(separator + 2);
    record.source_range = {
        "context_source.cxx",
        {line, 1, begin},
        {line, written.size() + 1, begin + written.size()},
    };
    record.context_begin = {line, 1, context_begin};
    return record;
}

void prepare_context_index(const std::filesystem::path &path) {
    const std::string source =
        "void previous() {}\n"
        "/// Target documentation.\n"
        "void target() {}\n"
        "int overloaded(int) { return 1; }\n"
        "int overloaded(double) { return 2; }\n"
        "void next() {}\n";
    const auto source_path = path.parent_path() / "context_source.cxx";
    std::ofstream output(source_path, std::ios::binary | std::ios::trunc);
    output << source;
    output.close();
    if (!output) {
        throw std::runtime_error("cannot write context CLI fixture source");
    }

    const auto previous = make_context_record(
        "usr-context-previous", "fixture::previous", source,
        "void previous() {}", 1, 0);
    const auto comment = source.find("/// Target documentation.");
    auto target = make_context_record(
        "usr-context-target", "fixture::target", source, "void target() {}",
        3, comment);
    target.context_begin.line = 2;
    const auto overload_int = make_context_record(
        "usr-context-overload-int", "fixture::overloaded", source,
        "int overloaded(int) { return 1; }", 4,
        source.find("int overloaded(int)"));
    const auto overload_double = make_context_record(
        "usr-context-overload-double", "fixture::overloaded", source,
        "int overloaded(double) { return 2; }", 5,
        source.find("int overloaded(double)"));
    const auto next = make_context_record(
        "usr-context-next", "fixture::next", source, "void next() {}", 6,
        source.find("void next() {}"));
    const std::vector<scalps::DefinitionRecord> definitions{
        previous, target, overload_int, overload_double, next};
    const auto hash = scalps::file_content_hash(source_path);
    scalps::TranslationUnitInput unit;
    unit.project_file = "context_source.cxx";
    unit.command_hash = "sha256:context-command";
    unit.effective_command_hash = "sha256:context-command";
    unit.dependencies = {
        {scalps::InputPathKind::project, "context_source.cxx", hash}};
    const scalps::IndexInputManifest manifest{
        scalps::current_input_manifest_version,
        {std::move(unit)},
    };
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:context-cli-fixture";
    scalps::DefinitionStorage storage(path);
    storage.replace_index(
        {identity,
         manifest,
         {{"context_source.cxx", "sha256:context-command", definitions}},
         definitions});
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: cli_index_prepare INDEX MODE\n";
        return 2;
    }

    const std::filesystem::path path = argv[1];
    std::filesystem::create_directories(path.parent_path());
    const std::string_view mode = argv[2];
    if (mode == "version1") {
        prepare_version1_index(path);
        return 0;
    }
    if (mode == "context") {
        prepare_context_index(path);
        return 0;
    }
    if (mode == "incomplete") {
        scalps::DefinitionStorage storage(path);
        return 0;
    }
    if (!std::filesystem::exists(path) &&
        (mode == "extractor" || mode == "ranking")) {
        scalps::DefinitionStorage storage(path);
        scalps::IndexIdentity identity;
        identity.compilation_database_hash = "sha256:cli-test";
        if (mode == "extractor") {
            --identity.extractor_version;
        } else {
            ++identity.ranking_configuration_version;
        }
        storage.replace_index({identity, {}, {}, {}});
        return 0;
    }

    std::string sql;
    if (mode == "previous-schema") {
        const auto previous =
            std::to_string(scalps::storage_schema_version - 1);
        sql = "UPDATE metadata SET value = '" + previous +
              "' WHERE key = 'schema_version'";
    } else if (mode == "extractor") {
        sql = "UPDATE metadata SET value = '" +
              std::to_string(scalps::current_extractor_version - 1) +
              "' WHERE key = 'extractor_version'";
    } else if (mode == "ranking") {
        sql =
            "UPDATE metadata SET value = '" +
            std::to_string(scalps::current_ranking_configuration_version + 1) +
            "' WHERE key = 'ranking_configuration_version'";
    } else if (mode == "missing-manifest") {
        sql = "DELETE FROM metadata WHERE key = 'input_manifest_version'";
    } else if (mode == "incompatible-manifest") {
        sql = "UPDATE metadata SET value = '" +
              std::to_string(scalps::current_input_manifest_version + 1) +
              "' WHERE key = 'input_manifest_version'";
    } else if (mode == "corrupt-artifacts") {
        sql = "UPDATE translation_unit_appearances SET ordinal = ordinal + 100 "
              "WHERE id = (SELECT id FROM translation_unit_appearances "
              "ORDER BY id LIMIT 1)";
    } else if (mode == "absent-revision") {
        sql = "DELETE FROM metadata WHERE key = 'source_revision'";
    } else {
        std::cerr << "unknown index mode: " << mode << '\n';
        return 2;
    }

    sqlite3 *database = nullptr;
    if (sqlite3_open(path.string().c_str(), &database) != SQLITE_OK) {
        std::cerr << "cannot open index to change metadata\n";
        sqlite3_close(database);
        return 2;
    }
    const auto update =
        sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr);
    const auto close = sqlite3_close(database);
    if (update != SQLITE_OK || close != SQLITE_OK) {
        std::cerr << "cannot change index metadata\n";
        return 2;
    }
}
