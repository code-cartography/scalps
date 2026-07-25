#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "scalps/compilation_database.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/extraction.hxx"
#include "scalps/merge.hxx"
#include "scalps/query_driver.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "wrapper agreement test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "temporary file can be opened for write");
    output << contents;
    expect(output.good(), "temporary file can be written");
}

scalps::CompilationCommand make_command(const fs::path &directory,
                                        const fs::path &file,
                                        std::vector<std::string> arguments) {
    scalps::CompilationCommand command;
    command.directory = directory;
    command.file = file;
    command.project_file = file.filename().string();
    command.arguments = std::move(arguments);
    return command;
}

scalps::LoadedCompilationDatabase
make_database(const fs::path &project_root,
              std::vector<scalps::CompilationCommand> commands) {
    scalps::LoadedCompilationDatabase database;
    database.database_file = project_root / "compile_commands.json";
    database.project_root = project_root;
    database.commands = std::move(commands);
    database.total_command_count = database.commands.size();
    return database;
}

bool same_definitions(const scalps::ExtractionResult &left,
                      const scalps::ExtractionResult &right) {
    if (left.successful_translation_units !=
            right.successful_translation_units ||
        left.failed_translation_units != right.failed_translation_units ||
        left.appearances.size() != right.appearances.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.appearances.size(); ++index) {
        if (!(left.appearances[index].definition ==
              right.appearances[index].definition)) {
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 4,
           "expected work directory, query-driver, and resource-directory "
           "arguments");
    const fs::path root = fs::absolute(argv[1]);
    const fs::path query_driver = fs::absolute(argv[2]);
    const std::string resource_directory = argv[3];
    fs::remove_all(root);
    fs::create_directories(root);

    const auto source = root / "unit.cxx";
    write_file(source,
               "#include <vector>\n"
               "\n"
               "/// Sum wrapper-discovered standard library elements.\n"
               "int wrapper_sum(const std::vector<int> &values) {\n"
               "    int total = 0;\n"
               "    for (int value : values) {\n"
               "        total += value;\n"
               "    }\n"
               "    return total;\n"
               "}\n");

    // Path A: recorded command names only the wrapper; discovery recovers
    // target and system includes.
    auto wrapped_command =
        make_command(root, source,
                     {query_driver.string(), "-std=c++17", "-c",
                      source.string()});
    auto wrapped_database = make_database(root, {wrapped_command});
    scalps::CompilerQueryService query_service(
        {scalps::parse_query_driver_pattern(query_driver.string())});
    const auto wrapped =
        scalps::extract_definitions(wrapped_database, {}, &query_service);
    expect(wrapped.successful_translation_units == 1 &&
               wrapped.failed_translation_units == 0,
           "wrapper-dependent extraction succeeds");
    expect(wrapped.appearances.size() == 1 &&
               wrapped.appearances.front().definition.qualified_name ==
                   "wrapper_sum",
           "wrapper-dependent extraction finds wrapper_sum");

    const auto prepared = scalps::prepare_compilation_command(
        wrapped_command, &query_service, resource_directory);
    expect(prepared.query_result.has_value(),
           "wrapper query produces a configuration result");
    expect(!prepared.query_result->target.empty(),
           "wrapper query reports a target");
    expect(!prepared.query_result->system_includes.empty(),
           "wrapper query reports system includes");

    // Path B: the same source with explicit toolchain arguments taken from
    // the query result, without authorizing the driver again.
    std::vector<std::string> explicit_arguments;
    explicit_arguments.push_back(query_driver.string());
    explicit_arguments.push_back("-std=c++17");
    explicit_arguments.push_back("-target");
    explicit_arguments.push_back(prepared.query_result->target);
    for (const auto &include : prepared.query_result->system_includes) {
        explicit_arguments.push_back("-isystem");
        explicit_arguments.push_back(include.string());
    }
    explicit_arguments.push_back("-c");
    explicit_arguments.push_back(source.string());

    auto explicit_command =
        make_command(root, source, std::move(explicit_arguments));
    auto explicit_database = make_database(root, {explicit_command});
    const auto explicit_extraction =
        scalps::extract_definitions(explicit_database);
    expect(explicit_extraction.successful_translation_units == 1 &&
               explicit_extraction.failed_translation_units == 0,
           "explicit-toolchain extraction succeeds");

    expect(same_definitions(wrapped, explicit_extraction),
           "wrapper-discovered and explicit toolchain commands produce the "
           "same definitions");

    const auto wrapped_merge =
        scalps::merge_definitions(wrapped.appearances);
    const auto explicit_merge =
        scalps::merge_definitions(explicit_extraction.appearances);
    expect(wrapped_merge.definitions == explicit_merge.definitions &&
               wrapped_merge.conflicting_definitions == 0 &&
               explicit_merge.conflicting_definitions == 0,
           "merged definition sets agree");

    // CLI-level check: indexes built both ways search for the same symbol.
    expect(wrapped_merge.definitions.front().qualified_name == "wrapper_sum" &&
               explicit_merge.definitions.front().qualified_name ==
                   "wrapper_sum",
           "both paths index wrapper_sum");

    std::cout << "wrapper agreement tests passed\n";
    return 0;
}
