#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "scalps/compilation_database.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/query_driver.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "effective command test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "temporary file can be opened");
    output << contents;
    expect(output.good(), "temporary file can be written");
}

void write_executable(const fs::path &path, std::string_view contents) {
    write_file(path, contents);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                              fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec);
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

void test_response_file_expansion(const fs::path &root) {
    const auto work = root / "response";
    fs::create_directories(work);
    const auto source = work / "main.cxx";
    write_file(source, "int main() { return 0; }\n");
    const auto response = work / "flags.rsp";
    write_file(response, "-DFROM_RSP\n-Iinclude\n");

    const auto command =
        make_command(work, source,
                     {"clang++", "@flags.rsp", "-c", source.string()});
    const auto expanded = scalps::expand_response_files(command);
    expect(expanded.size() == 5, "response file contributes two arguments");
    expect(expanded[0] == "clang++", "driver remains first");
    expect(expanded[1] == "-DFROM_RSP", "response contents are expanded");
    expect(expanded[2] == "-Iinclude", "response order is preserved");
    expect(expanded[3] == "-c", "arguments after @file remain");
}

void test_build_clang_arguments_without_query() {
    const std::vector<std::string> expanded = {
        "g++", "-c", "main.cxx", "--", "ignored"};
    const auto clang_args =
        scalps::build_clang_arguments(expanded, nullptr, "/clang/resource");
    expect(clang_args.size() == 6, "resource directory is the only addition");
    expect(clang_args[3] == "-resource-dir=/clang/resource",
           "resource directory is inserted before --");
    expect(clang_args[4] == "--", "terminator stays after derived arguments");
    expect(clang_args[5] == "ignored",
           "arguments after -- remain trailing");
    expect(!contains_pair(clang_args, "-target", "x86_64-unknown-linux-gnu"),
           "no target is invented without a query");
    expect(!contains_pair(clang_args, "-isystem", "/sys/include"),
           "no system includes are invented without a query");
}

void test_build_clang_arguments_with_query() {
    scalps::CompilerQueryResult query;
    query.target = "aarch64-unknown-linux-gnu";
    query.system_includes = {fs::path("/first/include"),
                             fs::path("/second/include")};

    const std::vector<std::string> expanded = {"g++", "-c", "main.cxx"};
    const auto clang_args =
        scalps::build_clang_arguments(expanded, &query, "/res");

    expect(contains_pair(clang_args, "-target", "aarch64-unknown-linux-gnu"),
           "queried target is inserted when the command has none");
    expect(contains_pair(clang_args, "-isystem", "/first/include"),
           "first system include is inserted");
    expect(contains_pair(clang_args, "-isystem", "/second/include"),
           "second system include is inserted");

    const auto target_index =
        index_of(clang_args, "-target");
    const auto first_isystem = index_of(clang_args, "-isystem");
    const auto resource_index =
        index_of(clang_args, "-resource-dir=/res");
    expect(target_index < first_isystem,
           "queried target precedes system includes");
    expect(first_isystem < resource_index,
           "system includes precede the resource directory");
    expect(index_of(clang_args, "/first/include") <
               index_of(clang_args, "/second/include"),
           "system include order matches the query result");
}

void test_explicit_target_precedence() {
    scalps::CompilerQueryResult query;
    query.target = "aarch64-unknown-linux-gnu";
    query.system_includes = {fs::path("/sys/include")};

    {
        const std::vector<std::string> expanded = {
            "g++", "-target", "x86_64-linux", "-c", "main.cxx"};
        const auto clang_args =
            scalps::build_clang_arguments(expanded, &query, "/res");
        expect(contains_pair(clang_args, "-target", "x86_64-linux"),
               "recorded -target is retained");
        expect(!contains_pair(clang_args, "-target",
                              "aarch64-unknown-linux-gnu"),
               "queried target does not override an explicit -target");
        expect(contains_pair(clang_args, "-isystem", "/sys/include"),
               "system includes are still applied with an explicit target");
    }
    {
        const std::vector<std::string> expanded = {
            "g++", "--target=x86_64-linux", "-c", "main.cxx"};
        const auto clang_args =
            scalps::build_clang_arguments(expanded, &query, "/res");
        expect(std::find(clang_args.begin(), clang_args.end(),
                         "--target=x86_64-linux") != clang_args.end(),
               "recorded --target= is retained");
        expect(!contains_pair(clang_args, "-target",
                              "aarch64-unknown-linux-gnu"),
               "queried target does not override --target=");
    }
    {
        const std::vector<std::string> expanded = {
            "g++", "-target=x86_64-linux", "-c", "main.cxx"};
        const auto clang_args =
            scalps::build_clang_arguments(expanded, &query, "/res");
        expect(std::find(clang_args.begin(), clang_args.end(),
                         "-target=x86_64-linux") != clang_args.end(),
               "recorded -target= is retained");
        expect(!contains_pair(clang_args, "-target",
                              "aarch64-unknown-linux-gnu"),
               "queried target does not override -target=");
    }
}

void test_insertion_before_terminator() {
    scalps::CompilerQueryResult query;
    query.target = "x86_64-unknown-linux-gnu";
    query.system_includes = {fs::path("/sys/include")};

    const std::vector<std::string> expanded = {
        "g++", "-c", "main.cxx", "--", "passthrough"};
    const auto clang_args =
        scalps::build_clang_arguments(expanded, &query, "/res");
    const auto terminator = index_of(clang_args, "--");
    expect(terminator != clang_args.size(), "terminator is preserved");
    expect(index_of(clang_args, "-target") < terminator,
           "derived target is inserted before --");
    expect(index_of(clang_args, "-isystem") < terminator,
           "derived includes are inserted before --");
    expect(index_of(clang_args, "-resource-dir=/res") < terminator,
           "resource directory is inserted before --");
    expect(clang_args.back() == "passthrough",
           "arguments after -- remain trailing");
}

void test_prepare_without_query_service(const fs::path &root) {
    const auto work = root / "no-query";
    fs::create_directories(work);
    const auto source = work / "main.cxx";
    write_file(source, "void f() {}\n");

    const auto command =
        make_command(work, source, {"clang++", "-c", source.string()});
    const auto prepared =
        scalps::prepare_compilation_command(command, nullptr, "/res");
    expect(prepared.expanded_arguments == command.arguments,
           "without response files expansion is identity");
    expect(!prepared.query_result.has_value(),
           "no query runs without a service");
    expect(prepared.resolved_driver == std::nullopt,
           "no driver is recorded without a service");
    expect(std::find(prepared.clang_arguments.begin(),
                     prepared.clang_arguments.end(),
                     "-resource-dir=/res") != prepared.clang_arguments.end(),
           "resource directory is always applied");
}

void test_prepare_with_authorized_query(const fs::path &root) {
    const auto work = root / "query";
    fs::create_directories(work);
    const auto source = work / "main.cxx";
    write_file(source, "void f() {}\n");

    const auto driver = work / "wrappers" / "bin" / "g++";
    write_executable(driver,
                     "#!/bin/sh\n"
                     "for arg in \"$@\"; do\n"
                     "  if [ \"$arg\" = '-print-file-name=include' ]; then\n"
                     "    printf '%s\\n' '/builtin/include'\n"
                     "    exit 0\n"
                     "  fi\n"
                     "done\n"
                     "cat <<'EOF'\n"
                     "Target: x86_64-unknown-linux-gnu\n"
                     "#include <...> search starts here:\n"
                     " /hidden/include\n"
                     " /builtin/include\n"
                     "End of search list.\n"
                     "EOF\n"
                     "exit 0\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "wrappers" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);

    const auto command =
        make_command(work, source, {driver.string(), "-c", source.string()});
    const auto prepared =
        scalps::prepare_compilation_command(command, &service, "/res");

    expect(prepared.query_result.has_value(),
           "authorized drivers produce a prepared query result");
    expect(prepared.query_result->target == "x86_64-unknown-linux-gnu",
           "prepared command carries the queried target");
    expect(prepared.query_result->system_includes ==
               std::vector<fs::path>({fs::path("/hidden/include")}),
           "prepared command carries queried includes without builtins");
    expect(prepared.resolved_driver.has_value(),
           "prepared command records the resolved driver");
    expect(contains_pair(prepared.clang_arguments, "-target",
                         "x86_64-unknown-linux-gnu"),
           "clang arguments include the queried target");
    expect(contains_pair(prepared.clang_arguments, "-isystem",
                         "/hidden/include"),
           "clang arguments include queried system includes");
    expect(service.execution_count() == 2,
           "prepare runs the discovery probes once");

    const auto again =
        scalps::prepare_compilation_command(command, &service, "/res");
    expect(service.execution_count() == 2,
           "prepare reuses the per-run query cache");
    expect(again.clang_arguments == prepared.clang_arguments,
           "cached prepare yields identical clang arguments");
}

void test_prepare_skips_unauthorized_driver(const fs::path &root) {
    const auto work = root / "unauthorized";
    fs::create_directories(work);
    const auto source = work / "main.cxx";
    write_file(source, "void f() {}\n");

    const auto log = work / "driver.log";
    const auto driver = work / "bin" / "g++";
    write_executable(driver, "#!/bin/sh\necho ran >> '" + log.string() +
                                 "'\nexit 0\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern("/other/path/**"),
    };
    scalps::CompilerQueryService service(patterns);

    const auto command =
        make_command(work, source, {driver.string(), "-c", source.string()});
    const auto prepared =
        scalps::prepare_compilation_command(command, &service, "/res");
    expect(!prepared.query_result.has_value(),
           "unauthorized drivers produce no query result");
    expect(!fs::exists(log), "unauthorized drivers are never executed");
    expect(!contains_pair(prepared.clang_arguments, "-isystem", "/any"),
           "unauthorized commands keep recorded arguments only");
    expect(service.execution_count() == 0,
           "unauthorized prepare does not run probes");
}

void test_has_explicit_target() {
    expect(scalps::has_explicit_target({"g++", "-target", "x86_64", "-c"}),
           "-target is detected");
    expect(scalps::has_explicit_target(
               {"g++", "--target=aarch64-linux", "-c"}),
           "--target= is detected");
    expect(scalps::has_explicit_target(
               {"g++", "-target=aarch64-linux", "-c"}),
           "-target= is detected");
    expect(!scalps::has_explicit_target({"g++", "-c", "main.cxx"}),
           "commands without a target are reported");
    expect(!scalps::has_explicit_target(
               {"g++", "--", "-target", "should-not-count"}),
           "targets after -- are ignored");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <test-directory>\n";
        return 2;
    }

    const fs::path root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root);

    test_response_file_expansion(root);
    test_build_clang_arguments_without_query();
    test_build_clang_arguments_with_query();
    test_explicit_target_precedence();
    test_insertion_before_terminator();
    test_has_explicit_target();
    test_prepare_without_query_service(root);
    test_prepare_with_authorized_query(root);
    test_prepare_skips_unauthorized_driver(root);

    std::cout << "effective command tests passed\n";
    return 0;
}
