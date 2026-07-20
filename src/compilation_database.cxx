#include <clang/Tooling/JSONCompilationDatabase.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <system_error>
#include <utility>
#include <memory>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "scalps/compilation_database.hxx"

namespace scalps {
namespace {

namespace fs = std::filesystem;

fs::path absolute_normalized(const fs::path &path, const fs::path &base) {
    const auto absolute = path.is_absolute() ? path : base / path;
    std::error_code error;
    const auto normalized = fs::weakly_canonical(absolute, error);
    if (error) {
        throw CompilationDatabaseError("cannot normalize path '" +
                                       absolute.string() +
                                       "': " + error.message());
    }
    return normalized;
}

bool checked_exists(const fs::path &path) {
    std::error_code error;
    const bool exists = fs::exists(path, error);
    if (error) {
        throw CompilationDatabaseError("cannot inspect path '" + path.string() +
                                       "': " + error.message());
    }
    return exists;
}

bool checked_is_directory(const fs::path &path) {
    std::error_code error;
    const bool directory = fs::is_directory(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        error == std::errc::not_a_directory) {
        return false;
    }
    if (error) {
        throw CompilationDatabaseError("cannot inspect path '" + path.string() +
                                       "': " + error.message());
    }
    return directory;
}

bool checked_is_regular_file(const fs::path &path) {
    std::error_code error;
    const bool regular = fs::is_regular_file(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        error == std::errc::not_a_directory) {
        return false;
    }
    if (error) {
        throw CompilationDatabaseError("cannot inspect path '" + path.string() +
                                       "': " + error.message());
    }
    return regular;
}

fs::path resolve_database_file(const fs::path &input,
                               const fs::path &working_directory) {
    const auto resolved = absolute_normalized(input, working_directory);
    if (!checked_exists(resolved)) {
        throw CompilationDatabaseError("compilation database path does not "
                                       "exist: " +
                                       resolved.string());
    }
    if (checked_is_directory(resolved)) {
        const auto database_file = resolved / "compile_commands.json";
        if (!checked_is_regular_file(database_file)) {
            throw CompilationDatabaseError(
                "directory does not contain compile_commands.json: " +
                resolved.string());
        }
        return absolute_normalized(database_file, working_directory);
    }
    if (!checked_is_regular_file(resolved)) {
        throw CompilationDatabaseError(
            "compilation database path is not a regular file or directory: " +
            resolved.string());
    }
    return resolved;
}

std::string diagnostic_file(const clang::tooling::CompileCommand &command) {
    return command.Filename.empty() ? "<unknown>" : command.Filename;
}

void add_diagnostic(LoadedCompilationDatabase &result,
                    std::size_t command_index, CompilationCommandIssue issue,
                    const clang::tooling::CompileCommand &command,
                    std::string message) {
    switch (issue) {
    case CompilationCommandIssue::invalid_command:
        ++result.invalid_command_count;
        break;
    case CompilationCommandIssue::missing_source:
        ++result.missing_source_count;
        break;
    case CompilationCommandIssue::external_source:
        ++result.external_source_count;
        break;
    }
    result.diagnostics.push_back(
        {command_index, issue, diagnostic_file(command), std::move(message)});
}

} // namespace

CompilationDatabaseError::CompilationDatabaseError(const std::string &message)
    : std::runtime_error(message) {}

CompilationDatabaseError::CompilationDatabaseError(
    const std::string &message,
    std::vector<CompilationCommandDiagnostic> diagnostics)
    : std::runtime_error(message), diagnostics_(std::move(diagnostics)) {}

std::optional<std::string> project_relative_path(const fs::path &file,
                                                 const fs::path &project_root) {
    if (!project_root.is_absolute()) {
        throw CompilationDatabaseError("project root must be absolute: " +
                                       project_root.string());
    }
    const auto normalized_root =
        absolute_normalized(project_root, project_root);
    const auto normalized_file = absolute_normalized(file, normalized_root);
    const auto relative = normalized_file.lexically_relative(normalized_root);
    if (relative.empty() || relative.is_absolute()) {
        return std::nullopt;
    }
    const auto first = relative.begin();
    if (first != relative.end() && *first == "..") {
        return std::nullopt;
    }
    return relative.generic_string();
}

LoadedCompilationDatabase load_compilation_database(
    const fs::path &input, const fs::path &project_root,
    const fs::path &working_directory) {
    if (!working_directory.is_absolute()) {
        throw CompilationDatabaseError("working directory must be absolute: " +
                                       working_directory.string());
    }
    const auto normalized_working_directory =
        absolute_normalized(working_directory, working_directory);
    if (!checked_is_directory(normalized_working_directory)) {
        throw CompilationDatabaseError(
            "working directory is not a directory: " +
            normalized_working_directory.string());
    }

    LoadedCompilationDatabase result;
    result.database_file =
        resolve_database_file(input, normalized_working_directory);
    result.project_root =
        absolute_normalized(project_root, normalized_working_directory);
    if (!checked_is_directory(result.project_root)) {
        throw CompilationDatabaseError("project root is not a directory: " +
                                       result.project_root.string());
    }

    std::string load_error;
    auto database = clang::tooling::JSONCompilationDatabase::loadFromFile(
        result.database_file.string(), load_error,
        clang::tooling::JSONCommandLineSyntax::AutoDetect);
    if (!database) {
        throw CompilationDatabaseError("cannot load compilation database '" +
                                       result.database_file.string() +
                                       "': " + load_error);
    }

    const auto commands = database->getAllCompileCommands();
    result.total_command_count = commands.size();
    if (commands.empty()) {
        throw CompilationDatabaseError(
            "compilation database contains no commands: " +
            result.database_file.string());
    }

    result.commands.reserve(commands.size());
    for (std::size_t index = 0; index < commands.size(); ++index) {
        const auto &command = commands[index];
        try {
            if (command.Directory.empty()) {
                add_diagnostic(result, index,
                               CompilationCommandIssue::invalid_command,
                               command, "command has no working directory");
                continue;
            }

            const auto directory = absolute_normalized(
                command.Directory, result.database_file.parent_path());
            if (!checked_is_directory(directory)) {
                add_diagnostic(
                    result, index, CompilationCommandIssue::invalid_command,
                    command,
                    "working directory does not exist: " + directory.string());
                continue;
            }
            if (command.CommandLine.empty() ||
                command.CommandLine.front().empty()) {
                add_diagnostic(result, index,
                               CompilationCommandIssue::invalid_command,
                               command, "command line is empty");
                continue;
            }
            if (command.Filename.empty()) {
                add_diagnostic(result, index,
                               CompilationCommandIssue::invalid_command,
                               command, "command has no translation-unit file");
                continue;
            }

            const auto source =
                absolute_normalized(command.Filename, directory);
            if (!checked_is_regular_file(source)) {
                add_diagnostic(
                    result, index, CompilationCommandIssue::missing_source,
                    command,
                    "translation-unit file does not exist or is not a "
                    "regular file: " +
                        source.string());
                continue;
            }
            const auto relative =
                project_relative_path(source, result.project_root);
            if (!relative) {
                add_diagnostic(
                    result, index, CompilationCommandIssue::external_source,
                    command,
                    "translation-unit file is outside project root: " +
                        source.string());
                continue;
            }

            result.commands.push_back({directory, source, *relative,
                                       command.CommandLine, command.Output});
        } catch (const CompilationDatabaseError &error) {
            add_diagnostic(result, index,
                           CompilationCommandIssue::invalid_command, command,
                           error.what());
        }
    }

    if (result.commands.empty()) {
        throw CompilationDatabaseError(
            "compilation database contains no usable "
            "commands within project root: " +
                result.project_root.string(),
            std::move(result.diagnostics));
    }
    return result;
}

} // namespace scalps
