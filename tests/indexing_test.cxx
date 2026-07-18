#include "scalps/indexing.hxx"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "indexing test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "test file can be opened");
    output << contents;
    expect(output.good(), "test file can be written");
}

void test_completeness() {
    scalps::LoadedCompilationDatabase database;
    scalps::ExtractionResult extraction;
    scalps::MergeResult merge;

    expect(scalps::indexing_is_complete(database, extraction, merge),
           "an error-free result is complete");

    database.external_source_count = 1;
    expect(scalps::indexing_is_complete(database, extraction, merge),
           "an intentionally external command does not make the index "
           "incomplete");
    database.invalid_command_count = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "an invalid command makes the index incomplete");
    database.invalid_command_count = 0;
    database.missing_source_count = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a missing project source makes the index incomplete");
    database.missing_source_count = 0;

    extraction.failed_translation_units = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a parse failure makes the index incomplete");
    extraction.failed_translation_units = 0;
    extraction.skipped_definitions = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a skipped definition makes the index incomplete");
    extraction.skipped_definitions = 0;

    merge.conflicting_definitions = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a merge conflict makes the index incomplete");
}

void test_identity(const fs::path &directory) {
    fs::remove_all(directory);
    fs::create_directories(directory / ".git/refs/heads");
    const auto database = directory / "compile_commands.json";
    write_file(database, "abc");
    write_file(directory / ".git/HEAD", "ref: refs/heads/main\n");
    constexpr std::string_view revision =
        "0123456789abcdef0123456789abcdef01234567";
    write_file(directory / ".git/refs/heads/main", revision);

    const auto identity = scalps::make_index_identity(database, directory);
    expect(identity.compilation_database_hash ==
               "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9c"
               "b410ff61f20015ad",
           "identity stores the SHA-256 of the exact database bytes");
    expect(identity.source_revision == revision,
           "identity discovers a loose Git HEAD revision");

    fs::remove(directory / ".git/refs/heads/main");
    write_file(directory / ".git/packed-refs",
               std::string(revision) + " refs/heads/main\r\n");
    const auto packed_identity =
        scalps::make_index_identity(database, directory);
    expect(packed_identity.source_revision == revision,
           "identity discovers a CRLF packed Git revision");

    fs::remove_all(directory / ".git");
    fs::create_directory(directory / ".git");
    const auto without_git = scalps::make_index_identity(database, directory);
    expect(!without_git.source_revision,
           "an unavailable source revision is represented explicitly");
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 2, "expected a test directory argument");
    test_completeness();
    test_identity(fs::absolute(argv[1]));
}
