#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <optional>
#include <system_error>
#include <vector>

#include "scalps/compilation_database.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "compilation database test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path);
    stream << contents;
    expect(stream.good(), "test file is written");
}

void write_database(const fs::path &path, std::string_view contents) {
    write_file(path, contents);
}

bool load_fails(const fs::path &input, const fs::path &project_root,
                const fs::path &working_directory,
                std::string_view expected_text) {
    try {
        (void)scalps::load_compilation_database(input, project_root,
                                                working_directory);
    } catch (const scalps::CompilationDatabaseError &error) {
        return std::string_view(error.what()).find(expected_text) !=
               std::string_view::npos;
    }
    return false;
}

std::string command(std::string_view directory, std::string_view file,
                    std::string_view arguments = "[\"clang++\", \"-c\"]") {
    return "{\"directory\":\"" + std::string(directory) + "\",\"file\":\"" +
           std::string(file) + "\",\"arguments\":" + std::string(arguments) +
           "}";
}

void test_file_and_directory_inputs(const fs::path &root) {
    const auto project = root / "project";
    write_file(project / "src/main.cxx", "int main() {}\n");
    write_database(project / "build/compile_commands.json",
                   "[" + command("..", "src/./main.cxx") + "]");

    const auto from_file = scalps::load_compilation_database(
        "build/compile_commands.json", ".", project);
    expect(from_file.database_file ==
               fs::weakly_canonical(project / "build/compile_commands.json"),
           "relative database file is resolved against the supplied working "
           "directory");
    expect(from_file.project_root == fs::weakly_canonical(project),
           "relative project root is resolved against the supplied working "
           "directory");
    expect(from_file.total_command_count == 1 && from_file.commands.size() == 1,
           "a valid command is accepted");
    expect(from_file.commands[0].directory == fs::weakly_canonical(project),
           "relative command directory is resolved against the database "
           "directory");
    expect(from_file.commands[0].file ==
               fs::weakly_canonical(project / "src/main.cxx"),
           "translation-unit path is absolute and normalized");
    expect(from_file.commands[0].project_file == "src/main.cxx",
           "translation-unit path is project-relative with forward slashes");

    const auto from_directory =
        scalps::load_compilation_database(project / "build", project, project);
    expect(from_directory.commands.size() == 1,
           "a directory containing compile_commands.json is accepted");
}

void test_absolute_source_and_duplicate_commands(const fs::path &root) {
    const auto project = root / "absolute-project";
    const auto source = fs::absolute(project / "source.cxx");
    write_file(source, "void source() {}\n");
    const auto entry = command(project.string(), source.string());
    write_database(project / "compile_commands.json",
                   "[" + entry + "," + entry + "]");

    const auto loaded = scalps::load_compilation_database(
        project / "compile_commands.json", project, project);
    expect(loaded.commands.size() == 2,
           "multiple commands for one translation unit are preserved");
    expect(loaded.commands[0].file == loaded.commands[1].file,
           "absolute translation-unit paths are accepted");
}

void test_command_diagnostics(const fs::path &root) {
    const auto project = root / "diagnostic-project";
    const auto prefix_neighbor = root / "diagnostic-project-extra";
    write_file(project / "valid.cxx", "void valid() {}\n");
    write_file(prefix_neighbor / "external.cxx", "void external() {}\n");
    write_database(
        project / "compile_commands.json",
        "[" + command(project.string(), "valid.cxx") + "," +
            command(project.string(), "missing.cxx") + "," +
            command(project.string(),
                    prefix_neighbor.string() + "/external.cxx") +
            "," +
            command((project / "missing-directory").string(), "invalid.cxx") +
            "," + command(project.string(), "valid.cxx", "[\"\"]") + "]");

    const auto loaded = scalps::load_compilation_database(
        project / "compile_commands.json", project, project);
    expect(loaded.total_command_count == 5 && loaded.commands.size() == 1,
           "valid commands survive invalid neighbors");
    expect(loaded.diagnostics.size() == 4,
           "every skipped command produces one diagnostic");
    expect(loaded.invalid_command_count == 2 &&
               loaded.missing_source_count == 1 &&
               loaded.external_source_count == 1,
           "skipped command counts retain each failure category");
    expect(loaded.diagnostics[0].command_index == 1 &&
               loaded.diagnostics[0].issue ==
                   scalps::CompilationCommandIssue::missing_source,
           "missing sources are reported in database order");
    expect(loaded.diagnostics[1].command_index == 2 &&
               loaded.diagnostics[1].issue ==
                   scalps::CompilationCommandIssue::external_source,
           "a textual project-root prefix does not pass containment");
    expect(loaded.diagnostics[2].command_index == 3 &&
               loaded.diagnostics[2].issue ==
                   scalps::CompilationCommandIssue::invalid_command,
           "missing working directories are invalid commands");
    expect(loaded.diagnostics[3].command_index == 4 &&
               loaded.diagnostics[3].issue ==
                   scalps::CompilationCommandIssue::invalid_command,
           "empty compiler arguments are invalid commands");
}

void test_fatal_input_errors(const fs::path &root) {
    const auto project = root / "errors-project";
    fs::create_directories(project / "empty-directory");

    expect(load_fails(project / "missing.json", project, project,
                      "does not exist"),
           "a missing database path is rejected");
    expect(load_fails(project / "empty-directory", project, project,
                      "does not contain compile_commands.json"),
           "a database directory without the JSON file is rejected");

    write_database(project / "malformed.json", "not json");
    expect(load_fails(project / "malformed.json", project, project,
                      "cannot load compilation database"),
           "malformed JSON is rejected");

    write_database(project / "empty.json", "[]");
    expect(load_fails(project / "empty.json", project, project,
                      "contains no commands"),
           "an empty database is rejected");

    write_database(project / "unusable.json",
                   "[" + command(project.string(), "missing.cxx") + "]");
    expect(load_fails(project / "unusable.json", project, project,
                      "contains no usable commands"),
           "a database without usable project commands is rejected");
    try {
        (void)scalps::load_compilation_database(project / "unusable.json",
                                                project, project);
        expect(false, "an unusable database throws");
    } catch (const scalps::CompilationDatabaseError &error) {
        expect(error.diagnostics().size() == 1 &&
                   error.diagnostics()[0].issue ==
                       scalps::CompilationCommandIssue::missing_source,
               "fatal unusable-database errors retain command diagnostics");
    }
    expect(load_fails(project / "empty.json", project, ".",
                      "working directory must be absolute"),
           "the caller must pass an absolute working directory");
    expect(load_fails(project / "empty.json", project / "missing-root", project,
                      "project root is not a directory"),
           "a missing project root is rejected");
}

void test_project_relative_paths_resolve_symlinks(const fs::path &root) {
    const auto project = root / "symlink-project";
    const auto external = root / "symlink-external/source.cxx";
    write_file(external, "void external() {}\n");
    fs::create_directories(project);
    std::error_code error;
    fs::create_symlink(external, project / "linked.cxx", error);
    if (error) {
        std::cerr << "compilation database test note: symlink test skipped: "
                  << error.message() << '\n';
        return;
    }
    expect(!scalps::project_relative_path(project / "linked.cxx", project),
           "a symlink to an external file is not treated as project source");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr
            << "usage: scalps_compilation_database_test <test-directory>\n";
        return 2;
    }

    const auto root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root);
    test_file_and_directory_inputs(root);
    test_absolute_source_and_duplicate_commands(root);
    test_command_diagnostics(root);
    test_fatal_input_errors(root);
    test_project_relative_paths_resolve_symlinks(root);
    fs::remove_all(root);
}
