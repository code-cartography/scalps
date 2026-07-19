#include "scalps/storage.hxx"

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
    scalps::DefinitionStorage storage(path);
    const std::string_view mode = argv[2];
    if (mode == "incomplete") {
        return 0;
    }

    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:cli-test";
    if (mode == "extractor") {
        --identity.extractor_version;
    } else if (mode == "ranking") {
        ++identity.ranking_configuration_version;
    } else {
        std::cerr << "unknown index mode: " << mode << '\n';
        return 2;
    }
    storage.replace_index({}, identity);
}
