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
#include "scalps/query_driver.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "query extraction test failed: " << message << '\n';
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

void write_executable(const fs::path &path, std::string_view contents) {
    write_file(path, contents);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                              fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec);
}

std::string shell_quote(const fs::path &path) {
    return "'" + path.string() + "'";
}

// GCC-compatible driver that reports target and ordered system includes.
// The hidden include directory is only discoverable through this query path.
std::string make_wrapper_script(const fs::path &log_file,
                                const std::string &target,
                                const std::vector<fs::path> &system_includes,
                                const fs::path &builtin_include,
                                int exit_code = 0,
                                unsigned sleep_seconds = 0) {
    std::string script = "#!/bin/sh\n";
    script += "printf '%s\\n' \"$0 $*\" >> " + shell_quote(log_file) + "\n";
    if (sleep_seconds > 0) {
        script += "sleep " + std::to_string(sleep_seconds) + "\n";
    }
    script += "for arg in \"$@\"; do\n";
    script += "  if [ \"$arg\" = '-print-file-name=include' ]; then\n";
    script += "    printf '%s\\n' " + shell_quote(builtin_include) + "\n";
    script += "    exit 0\n";
    script += "  fi\n";
    script += "done\n";
    if (exit_code != 0) {
        script += "exit " + std::to_string(exit_code) + "\n";
        return script;
    }
    script += "cat <<'EOF'\n";
    script += "Target: " + target + "\n";
    script += "#include <...> search starts here:\n";
    for (const auto &include : system_includes) {
        script += " " + include.string() + "\n";
    }
    script += " " + builtin_include.string() + "\n";
    script += "End of search list.\n";
    script += "EOF\n";
    script += "exit 0\n";
    return script;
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

bool contains_pair(const std::vector<std::string> &arguments,
                   std::string_view flag, std::string_view value) {
    for (std::size_t index = 0; index + 1 < arguments.size(); ++index) {
        if (arguments[index] == flag && arguments[index + 1] == value) {
            return true;
        }
    }
    return false;
}

std::size_t index_of(const std::vector<std::string> &arguments,
                     std::string_view value) {
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        if (arguments[index] == value) {
            return index;
        }
    }
    return arguments.size();
}

void test_hidden_include_requires_query(const fs::path &root,
                                        std::string_view resource_directory) {
    const auto work = root / "hidden" / "project";
    // Keep discovered system headers outside the project root so they are not
    // treated as project definitions.
    const auto toolchain = root / "hidden" / "toolchain";
    const auto source = work / "unit.cxx";
    const auto hidden_include = toolchain / "include";
    const auto builtin_include = toolchain / "builtin";
    const auto driver = toolchain / "wrappers" / "bin" / "g++";
    const auto log = toolchain / "driver.log";

    write_file(source,
               "#include <hidden_api.h>\n"
               "\n"
               "/// Entry exposed only through the wrapper include path.\n"
               "void hidden_entry() { hidden_helper(); }\n");
    write_file(hidden_include / "hidden_api.h",
               "#pragma once\n"
               "inline void hidden_helper() {}\n");
    fs::create_directories(builtin_include);

    write_executable(driver,
                     make_wrapper_script(log, "x86_64-unknown-linux-gnu",
                                         {hidden_include}, builtin_include));

    auto command =
        make_command(work, source, {driver.string(), "-c", source.string()});
    auto database = make_database(work, {command});

    const auto without_query =
        scalps::extract_translation_unit(database, command, nullptr);
    expect(!without_query.successful,
           "hidden headers are unavailable without compiler querying");
    expect(!without_query.diagnostics.empty(),
           "failed extraction without query reports diagnostics");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (toolchain / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto with_query =
        scalps::extract_translation_unit(database, command, &service);
    if (!with_query.successful) {
        for (const auto &diagnostic : with_query.diagnostics) {
            std::cerr << diagnostic.file << ':' << diagnostic.line << ':'
                      << diagnostic.column << ' ' << diagnostic.message
                      << '\n';
        }
    }
    expect(with_query.successful,
           "queried wrapper includes make the hidden header available");
    expect(with_query.appearances.size() == 1,
           "the hidden entry definition is extracted");
    expect(with_query.appearances.front().qualified_name == "hidden_entry",
           "the extracted definition keeps its written name");
    expect(service.execution_count() == 2,
           "successful extraction queries the driver once");

    const auto prepared =
        scalps::prepare_compilation_command(command, &service, resource_directory);
    expect(contains_pair(prepared.clang_arguments, "-isystem",
                         hidden_include.string()),
           "prepared arguments include the discovered system header path");
    expect(service.execution_count() == 2,
           "prepare reuses the cached query for the same driver key");
}

void test_include_order_and_target(const fs::path &root,
                                   std::string_view resource_directory) {
    const auto work = root / "order-target" / "project";
    const auto toolchain = root / "order-target" / "toolchain";
    const auto source = work / "unit.cxx";
    const auto first_include = toolchain / "includes" / "first";
    const auto second_include = toolchain / "includes" / "second";
    const auto builtin_include = toolchain / "includes" / "builtin";
    const auto driver = toolchain / "wrappers" / "bin" / "g++";
    const auto log = toolchain / "driver.log";

    write_file(first_include / "order_marker.h",
               "#pragma once\n"
               "inline int order_marker() { return 1; }\n");
    write_file(second_include / "order_marker.h",
               "#pragma once\n"
               "#error wrong include order\n");
    fs::create_directories(builtin_include);

    write_file(source,
               "#include <order_marker.h>\n"
               "#if !defined(__x86_64__)\n"
               "#error wrong target triple\n"
               "#endif\n"
               "int use_order() { return order_marker(); }\n");

    write_executable(
        driver, make_wrapper_script(log, "x86_64-unknown-linux-gnu",
                                    {first_include, second_include},
                                    builtin_include));

    auto command =
        make_command(work, source, {driver.string(), "-c", source.string()});
    auto database = make_database(work, {command});

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (toolchain / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);

    const auto prepared =
        scalps::prepare_compilation_command(command, &service, resource_directory);
    expect(contains_pair(prepared.clang_arguments, "-target",
                         "x86_64-unknown-linux-gnu"),
           "queried target is applied when the recorded command has none");
    const auto first_isystem = index_of(prepared.clang_arguments, "-isystem");
    expect(first_isystem + 1 < prepared.clang_arguments.size() &&
               prepared.clang_arguments[first_isystem + 1] ==
                   first_include.string(),
           "first discovered include remains first among -isystem pairs");
    expect(index_of(prepared.clang_arguments, first_include.string()) <
               index_of(prepared.clang_arguments, second_include.string()),
           "discovered include order is preserved in prepared arguments");

    const auto result =
        scalps::extract_translation_unit(database, command, &service);
    if (!result.successful) {
        for (const auto &diagnostic : result.diagnostics) {
            std::cerr << diagnostic.message << '\n';
        }
    }
    expect(result.successful,
           "include order and target make the translation unit extractable");
    expect(result.appearances.size() == 1 &&
               result.appearances.front().qualified_name == "use_order",
           "order-sensitive definition is extracted");
}

void test_standard_include_suppression_forwarded(const fs::path &root) {
    const auto work = root / "nostdinc";
    const auto source = work / "unit.cxx";
    const auto driver = work / "wrappers" / "bin" / "g++";
    const auto log = work / "driver.log";
    const auto builtin_include = work / "builtin";
    fs::create_directories(builtin_include);
    write_file(source, "void f() {}\n");
    write_executable(driver,
                     make_wrapper_script(log, "x86_64-unknown-linux-gnu",
                                         {work / "sys"}, builtin_include));

    auto command = make_command(
        work, source,
        {driver.string(), "-nostdinc", "-nostdinc++", "-c", source.string()});
    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto prepared =
        scalps::prepare_compilation_command(command, &service, "/res");
    expect(prepared.query_key.has_value(), "nostdinc commands still query");
    expect(!prepared.query_key->standard_includes,
           "-nostdinc is recorded on the query key");
    expect(!prepared.query_key->standard_cxx_includes,
           "-nostdinc++ is recorded on the query key");

    expect(fs::exists(log), "the authorized driver was executed");
    std::ifstream stream(log);
    std::string first_line;
    std::getline(stream, first_line);
    expect(first_line.find("-nostdinc") != std::string::npos,
           "discovery forwards standard-include suppression");
    expect(first_line.find("-nostdinc++") != std::string::npos,
           "discovery forwards C++ standard-include suppression");
}

void test_query_failures_do_not_extract(const fs::path &root,
                                        std::string_view resource_directory) {
    const auto work = root / "failures";
    const auto source = work / "unit.cxx";
    write_file(source, "void f() {}\n");
    const auto builtin_include = work / "builtin";
    fs::create_directories(builtin_include);

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "wrappers" / "**").generic_string()),
    };

    {
        const auto driver = work / "wrappers" / "bin" / "malformed";
        const auto log = work / "malformed.log";
        write_executable(driver, "#!/bin/sh\necho 'not gcc output'\nexit 0\n");
        auto command =
            make_command(work, source, {driver.string(), "-c", source.string()});
        auto database = make_database(work, {command});
        scalps::CompilerQueryService service(patterns);
        const auto result =
            scalps::extract_translation_unit(database, command, &service);
        expect(!result.successful, "malformed driver output fails extraction");
        expect(!result.diagnostics.empty() &&
                   std::string_view(result.diagnostics.front().message)
                           .find("include") != std::string_view::npos,
               "malformed output produces a parse diagnostic");
    }

    {
        const auto driver = work / "wrappers" / "bin" / "exit-fail";
        write_executable(driver, "#!/bin/sh\nexit 7\n");
        auto command =
            make_command(work, source, {driver.string(), "-c", source.string()});
        auto database = make_database(work, {command});
        scalps::CompilerQueryService service(patterns);
        const auto result =
            scalps::extract_translation_unit(database, command, &service);
        expect(!result.successful, "nonzero driver exit fails extraction");
        expect(!result.diagnostics.empty() &&
                   std::string_view(result.diagnostics.front().message)
                           .find("exit code 7") != std::string_view::npos,
               "process failures report the driver exit code");
    }

    {
        const auto driver = work / "wrappers" / "bin" / "timeout";
        const auto log = work / "timeout.log";
        write_executable(driver, make_wrapper_script(
                                     log, "x86_64-unknown-linux-gnu",
                                     {work / "sys"}, builtin_include, 0, 5));
        auto command =
            make_command(work, source, {driver.string(), "-c", source.string()});
        auto database = make_database(work, {command});
        scalps::CompilerQueryService service(patterns);

        // Use the low-level process helper with a tight bound to prove timeout
        // handling remains available to the prepare path.
        auto capture = scalps::run_compiler_query_process(
            driver, {driver.string(), "-E", "-v", "-x", "c++", "-"}, work, 1);
        expect(capture.timed_out, "slow drivers are bounded by timeout");
        expect(!capture.error_message.empty(),
               "timeouts produce a distinct diagnostic");
        (void)resource_directory;
    }
}

void test_prepare_failure_caching(const fs::path &root) {
    const auto work = root / "cache";
    const auto source = work / "unit.cxx";
    write_file(source, "void f() {}\n");
    const auto driver = work / "wrappers" / "bin" / "failing";
    write_executable(driver, "#!/bin/sh\nexit 4\n");

    auto command =
        make_command(work, source, {driver.string(), "-c", source.string()});
    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);

    try {
        (void)scalps::prepare_compilation_command(command, &service, "/res");
        expect(false, "failing authorized drivers must throw from prepare");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("exit code 4") !=
                   std::string_view::npos,
               "prepare surfaces the query failure");
    }
    const auto executions = service.execution_count();
    try {
        (void)scalps::prepare_compilation_command(command, &service, "/res");
        expect(false, "cached query failures must still throw");
    } catch (const scalps::QueryDriverError &) {
    }
    expect(service.execution_count() == executions,
           "failed queries are cached for the rest of the run");
}

void test_explicit_target_not_overridden(const fs::path &root,
                                         std::string_view resource_directory) {
    const auto work = root / "explicit-target";
    const auto source = work / "unit.cxx";
    const auto hidden_include = work / "sys" / "include";
    const auto builtin_include = work / "sys" / "builtin";
    const auto driver = work / "wrappers" / "bin" / "g++";
    const auto log = work / "driver.log";

    write_file(source, "void f() {}\n");
    write_file(hidden_include / "unused.h", "#pragma once\n");
    fs::create_directories(builtin_include);
    write_executable(driver,
                     make_wrapper_script(log, "aarch64-unknown-linux-gnu",
                                         {hidden_include}, builtin_include));

    auto command = make_command(
        work, source,
        {driver.string(), "-target", "x86_64-unknown-linux-gnu", "-c",
         source.string()});
    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto prepared =
        scalps::prepare_compilation_command(command, &service, resource_directory);
    expect(contains_pair(prepared.clang_arguments, "-target",
                         "x86_64-unknown-linux-gnu"),
           "recorded -target is retained");
    expect(!contains_pair(prepared.clang_arguments, "-target",
                          "aarch64-unknown-linux-gnu"),
           "queried target does not override an explicit recorded target");
    expect(contains_pair(prepared.clang_arguments, "-isystem",
                         hidden_include.string()),
           "queried includes are still applied with an explicit target");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: " << argv[0]
                  << " <test-directory> <clang-resource-directory>\n";
        return 2;
    }

    const fs::path root = fs::absolute(argv[1]);
    const std::string_view resource_directory = argv[2];
    fs::remove_all(root);
    fs::create_directories(root);

    test_hidden_include_requires_query(root, resource_directory);
    test_include_order_and_target(root, resource_directory);
    test_standard_include_suppression_forwarded(root);
    test_query_failures_do_not_extract(root, resource_directory);
    test_prepare_failure_caching(root);
    test_explicit_target_not_overridden(root, resource_directory);

    std::cout << "query extraction tests passed\n";
    return 0;
}
