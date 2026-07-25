#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scalps/context.hxx"
#include "scalps/indexing.hxx"
#include "scalps/storage.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "context test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
    expect(output.good(), "test source file is written");
}

void remove_database(const fs::path &path) {
    fs::remove(path);
    fs::remove(path.string() + "-journal");
    fs::remove(path.string() + "-shm");
    fs::remove(path.string() + "-wal");
}

scalps::DefinitionRecord make_record(std::string usr, std::string name,
                                     std::string_view source,
                                     std::string_view written,
                                     std::size_t context_offset) {
    const auto begin = source.find(written);
    expect(begin != std::string_view::npos,
           "written definition occurs in test source");
    scalps::DefinitionRecord record;
    record.usr = std::move(usr);
    record.qualified_name = "fixture::" + name;
    record.unqualified_name = std::move(name);
    record.source_range = {
        "src/context.cxx",
        {1, 1, begin},
        {1, 1, begin + written.size()},
    };
    record.context_begin = {1, 1, context_offset};
    return record;
}

scalps::CompleteIndexGeneration make_generation(
    const fs::path &source_path,
    const std::vector<scalps::DefinitionRecord> &definitions,
    std::string second_hash = {}) {
    const auto hash = scalps::file_content_hash(source_path);
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:context-database";
    scalps::IndexInputManifest manifest;
    scalps::TranslationUnitInput first_unit;
    first_unit.project_file = "src/context.cxx";
    first_unit.command_hash = "sha256:first-command";
    first_unit.effective_command_hash = "sha256:first-command";
    first_unit.dependencies = {
        {scalps::InputPathKind::project, "src/context.cxx", hash}};
    scalps::TranslationUnitInput second_unit;
    second_unit.project_file = "src/second.cxx";
    second_unit.command_hash = "sha256:second-command";
    second_unit.effective_command_hash = "sha256:second-command";
    second_unit.dependencies = {
        {scalps::InputPathKind::project, "src/context.cxx",
         second_hash.empty() ? hash : std::move(second_hash)}};
    manifest.translation_units = {std::move(first_unit),
                                  std::move(second_unit)};
    return {
        identity,
        manifest,
        {{"src/context.cxx", "sha256:first-command", definitions},
         {"src/second.cxx", "sha256:second-command", {}}},
        definitions,
    };
}

template <typename Function>
void expect_context_error(Function function, std::string_view text,
                          std::string_view message) {
    try {
        function();
    } catch (const scalps::DefinitionContextError &error) {
        expect(std::string_view(error.what()).find(text) !=
                   std::string_view::npos,
               message);
        return;
    }
    expect(false, message);
}

void test_context_blocks_and_source_validation(const fs::path &directory) {
    const auto database = directory / "index.sqlite";
    const auto source_path = directory / "src/context.cxx";
    remove_database(database);
    const std::string source = "void previous() {}\n"
                               "/// Target documentation.\n"
                               "void target() {}\n"
                               "void next() {}\n";
    write_file(source_path, source);
    const auto previous = make_record("usr-previous", "previous", source,
                                      "void previous() {}", 0);
    const auto comment = source.find("/// Target documentation.");
    const auto target = make_record("usr-target", "target", source,
                                    "void target() {}", comment);
    const auto next = make_record("usr-next", "next", source, "void next() {}",
                                  source.find("void next() {}"));

    scalps::DefinitionStorage storage(database);
    storage.replace_index(
        make_generation(source_path, {previous, target, next}));
    const auto blocks =
        scalps::load_definition_context(storage, directory, target, 1, 1);
    expect(blocks.size() == 3 &&
               blocks[0].role == scalps::DefinitionContextRole::previous &&
               blocks[1].role == scalps::DefinitionContextRole::target &&
               blocks[2].role == scalps::DefinitionContextRole::next,
           "context blocks retain their source roles and order");
    expect(blocks[0].source == "void previous() {}" &&
               blocks[1].source ==
                   "/// Target documentation.\nvoid target() {}" &&
               blocks[2].source == "void next() {}",
           "context blocks preserve exact indexed source text");

    write_file(source_path, source + "// changed\n");
    expect_context_error(
        [&] {
            (void)scalps::load_definition_context(storage, directory, target, 0,
                                                  0);
        },
        "source has changed", "changed source is rejected before slicing");

    write_file(source_path, source);
    auto invalid = target;
    invalid.source_range.end.byte_offset = source.size() + 1;
    storage.replace_index(make_generation(source_path, {invalid}));
    expect_context_error(
        [&] {
            (void)scalps::load_definition_context(storage, directory, invalid,
                                                  0, 0);
        },
        "context range is invalid", "out-of-bounds stored ranges are rejected");

    storage.replace_index(
        make_generation(source_path, {target}, "sha256:conflict"));
    expect_context_error(
        [&] {
            (void)scalps::load_definition_context(storage, directory, target, 0,
                                                  0);
        },
        "conflicting content hashes",
        "shared source hashes must agree across translation units");

    fs::remove(source_path);
    expect_context_error(
        [&] {
            (void)scalps::load_definition_context(storage, directory, target, 0,
                                                  0);
        },
        "not a readable file", "missing indexed source files are rejected");
    remove_database(database);
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: scalps_context_test <test-directory>\n";
        return 2;
    }
    const fs::path directory = fs::absolute(argv[1]);
    fs::create_directories(directory);
    test_context_blocks_and_source_validation(directory);
}
