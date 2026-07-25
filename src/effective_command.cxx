#include "scalps/effective_command.hxx"

#include <llvm/ADT/SmallVector.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/StringSaver.h>
#include <llvm/Support/Allocator.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scalps {
namespace {

bool is_separate_target_flag(std::string_view argument) {
    return argument == "-target" || argument == "--target";
}

// Insert position for derived arguments: before the first `--` terminator, or
// at the end when the command has none.
std::size_t derived_insert_position(
    const std::vector<std::string> &arguments) {
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        if (arguments[index] == "--") {
            return index;
        }
    }
    return arguments.size();
}

void insert_pair(std::vector<std::string> &arguments, std::size_t &position,
                 std::string flag, std::string value) {
    arguments.insert(arguments.begin() +
                         static_cast<std::ptrdiff_t>(position),
                     std::move(flag));
    ++position;
    arguments.insert(arguments.begin() +
                         static_cast<std::ptrdiff_t>(position),
                     std::move(value));
    ++position;
}

void insert_one(std::vector<std::string> &arguments, std::size_t &position,
                std::string value) {
    arguments.insert(arguments.begin() +
                         static_cast<std::ptrdiff_t>(position),
                     std::move(value));
    ++position;
}

} // namespace

std::vector<std::string>
expand_response_files(const CompilationCommand &command) {
    llvm::BumpPtrAllocator allocator;
    llvm::StringSaver saver{allocator};
    llvm::SmallVector<const char *, 16> arguments;
    arguments.reserve(command.arguments.size());
    for (const auto &argument : command.arguments) {
        arguments.push_back(saver.save(argument).data());
    }

    // CurrentDir is stored as StringRef; keep the path string alive for the
    // duration of expansion.
    const std::string current_directory = command.directory.string();
    llvm::cl::ExpansionContext expansion{allocator,
                                         llvm::cl::TokenizeGNUCommandLine};
    expansion.setCurrentDir(current_directory).setRelativeNames(true);
    if (auto error = expansion.expandResponseFiles(arguments)) {
        throw std::runtime_error("cannot expand response files for '" +
                                 command.project_file + "': " +
                                 llvm::toString(std::move(error)));
    }

    std::vector<std::string> expanded;
    expanded.reserve(arguments.size());
    for (const auto *argument : arguments) {
        expanded.emplace_back(argument);
    }
    return expanded;
}

bool has_explicit_target(const std::vector<std::string> &arguments) {
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const std::string_view argument = arguments[index];
        if (argument == "--") {
            break;
        }
        if (argument.rfind("--target=", 0) == 0) {
            return true;
        }
        if (argument.rfind("-target=", 0) == 0) {
            return true;
        }
        if (is_separate_target_flag(argument)) {
            return true;
        }
    }
    return false;
}

std::vector<std::string>
build_clang_arguments(const std::vector<std::string> &expanded_arguments,
                      const CompilerQueryResult *query,
                      std::string_view resource_directory) {
    std::vector<std::string> arguments = expanded_arguments;
    std::size_t position = derived_insert_position(arguments);

    if (query != nullptr) {
        if (!query->target.empty() && !has_explicit_target(expanded_arguments)) {
            insert_pair(arguments, position, "-target", query->target);
        }
        for (const auto &include : query->system_includes) {
            insert_pair(arguments, position, "-isystem", include.string());
        }
    }

    if (!resource_directory.empty()) {
        insert_one(arguments, position,
                   std::string("-resource-dir=") +
                       std::string(resource_directory));
    }
    return arguments;
}

PreparedCompilationCommand prepare_compilation_command(
    const CompilationCommand &command, CompilerQueryService *query_service,
    std::string_view resource_directory) {
    PreparedCompilationCommand prepared;
    prepared.expanded_arguments = expand_response_files(command);

    if (query_service != nullptr && !query_service->patterns().empty() &&
        !prepared.expanded_arguments.empty()) {
        const auto authorization = authorize_compiler_driver(
            prepared.expanded_arguments.front(), command.directory,
            query_service->patterns());
        if (authorization.status == DriverAuthorization::authorized) {
            auto key = make_compiler_query_key(prepared.expanded_arguments,
                                               command.directory, command.file);
            if (key) {
                key->resolved_driver = authorization.resolved_driver;
                prepared.resolved_driver = authorization.resolved_driver;
                prepared.query_key = *key;
                auto result = query_service->query(*key);
                if (result) {
                    prepared.query_result = std::move(*result);
                }
            }
        }
    }

    const CompilerQueryResult *query_pointer =
        prepared.query_result ? &*prepared.query_result : nullptr;
    prepared.clang_arguments = build_clang_arguments(
        prepared.expanded_arguments, query_pointer, resource_directory);
    return prepared;
}

} // namespace scalps
