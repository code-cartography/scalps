#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace scalps {

enum class CompilationCommandIssue {
    invalid_command,
    missing_source,
    external_source,
};

struct CompilationCommandDiagnostic {
    std::size_t command_index = 0;
    CompilationCommandIssue issue = CompilationCommandIssue::invalid_command;
    std::string file;
    std::string message;
};

// A validated command with paths made absolute. project_file uses forward
// slashes and is relative to the project root.
struct CompilationCommand {
    std::filesystem::path directory;
    std::filesystem::path file;
    std::string project_file;
    std::vector<std::string> arguments;
    std::string output;
};

struct LoadedCompilationDatabase {
    std::filesystem::path database_file;
    std::filesystem::path project_root;
    std::size_t total_command_count = 0;
    std::size_t invalid_command_count = 0;
    std::size_t missing_source_count = 0;
    std::size_t external_source_count = 0;
    std::vector<CompilationCommand> commands;
    std::vector<CompilationCommandDiagnostic> diagnostics;
};

class CompilationDatabaseError : public std::runtime_error {
  public:
    explicit CompilationDatabaseError(const std::string &message);
    CompilationDatabaseError(
        const std::string &message,
        std::vector<CompilationCommandDiagnostic> diagnostics);

    const std::vector<CompilationCommandDiagnostic> &diagnostics() const {
        return diagnostics_;
    }

  private:
    std::vector<CompilationCommandDiagnostic> diagnostics_;
};

// input may name compile_commands.json or its containing directory. Relative
// input and project-root paths are resolved against the absolute
// working_directory supplied by the caller.
LoadedCompilationDatabase
load_compilation_database(const std::filesystem::path &input,
                          const std::filesystem::path &project_root,
                          const std::filesystem::path &working_directory);

// Returns a normalized, forward-slash path for a file within project_root.
// Existing symlinks are resolved before the containment check.
std::optional<std::string>
project_relative_path(const std::filesystem::path &file,
                      const std::filesystem::path &project_root);

} // namespace scalps
