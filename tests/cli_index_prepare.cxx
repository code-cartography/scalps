#include "scalps/storage.hxx"

#include <sqlite3.h>

#include <filesystem>
#include <iostream>
#include <string_view>

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: cli_index_prepare INDEX MODE\n";
        return 2;
    }

    const std::filesystem::path path = argv[1];
    std::filesystem::create_directories(path.parent_path());
    const std::string_view mode = argv[2];
    {
        scalps::DefinitionStorage storage(path);
        if (mode == "incomplete") {
            return 0;
        }

        scalps::IndexIdentity identity;
        identity.compilation_database_hash = "sha256:cli-test";
        if (mode == "extractor") {
            --identity.extractor_version;
        } else if (mode == "ranking") {
            ++identity.ranking_configuration_version;
        } else if (mode != "previous-schema") {
            std::cerr << "unknown index mode: " << mode << '\n';
            return 2;
        }
        storage.replace_index({}, identity);
    }

    if (mode == "previous-schema") {
        sqlite3 *database = nullptr;
        if (sqlite3_open(path.string().c_str(), &database) != SQLITE_OK) {
            std::cerr << "cannot open index to change its schema version\n";
            sqlite3_close(database);
            return 2;
        }
        const auto previous =
            std::to_string(scalps::storage_schema_version - 1);
        const auto sql = "UPDATE metadata SET value = '" + previous +
                         "' WHERE key = 'schema_version'";
        const auto update =
            sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr);
        const auto close = sqlite3_close(database);
        if (update != SQLITE_OK || close != SQLITE_OK) {
            std::cerr << "cannot change index schema version\n";
            return 2;
        }
    }
}
