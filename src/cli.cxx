#include "scalps/cli.hxx"

#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace scalps {
namespace {

constexpr std::string_view default_compile_commands = "build/compile_commands.json";
constexpr std::string_view default_index = ".scalps/index.sqlite";

void print_help(std::ostream &output) {
    output << "Usage:\n"
              "  scalps index [--compile-commands <path>] [--index <path>]\n"
              "  scalps search [--index <path>] <query>\n"
              "  scalps --help\n"
              "\n"
              "Commands:\n"
              "  index   Index C++ definitions from a compilation database.\n"
              "  search  Search the indexed definitions.\n"
              "\n"
              "Defaults:\n"
              "  compilation database: "
           << default_compile_commands << "\n"
           << "  index: " << default_index << "\n";
}

int report_error(std::ostream &error, std::string_view message) {
    error << "scalps: error: " << message << "\n"
          << "Try 'scalps --help' for usage.\n";
    return 2;
}

bool read_option_value(const std::vector<std::string_view> &arguments,
                       std::size_t &position,
                       std::filesystem::path &value) {
    if (position + 1 >= arguments.size()) {
        return false;
    }

    value = std::string(arguments[++position]);
    return true;
}

int run_index(const std::vector<std::string_view> &arguments,
              std::ostream &output,
              std::ostream &error) {
    std::filesystem::path compile_commands{std::string(default_compile_commands)};
    std::filesystem::path index{std::string(default_index)};

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return 0;
        }
        if (argument == "--compile-commands") {
            if (!read_option_value(arguments, position, compile_commands)) {
                return report_error(error, "--compile-commands requires a path");
            }
            continue;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        return report_error(error, "unknown index option '" + std::string(argument) + "'");
    }

    output << "index command ready\n"
           << "compilation database: " << compile_commands.string() << "\n"
           << "index: " << index.string() << "\n";
    return 0;
}

int run_search(const std::vector<std::string_view> &arguments,
               std::ostream &output,
               std::ostream &error) {
    std::filesystem::path index{std::string(default_index)};
    std::vector<std::string_view> query_parts;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(output);
            return 0;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error(error, "--index requires a path");
            }
            continue;
        }
        if (argument.size() >= 2 && argument.substr(0, 2) == "--") {
            return report_error(error, "unknown search option '" + std::string(argument) + "'");
        }
        query_parts.push_back(argument);
    }

    if (query_parts.empty()) {
        return report_error(error, "search requires a query");
    }

    output << "search command ready\n"
           << "index: " << index.string() << "\n"
           << "query:";
    for (const auto part : query_parts) {
        output << ' ' << part;
    }
    output << '\n';
    return 0;
}

} // namespace

int run(int argc, char **argv, std::ostream &output, std::ostream &error) {
    std::vector<std::string_view> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }

    if (arguments.empty()) {
        return report_error(error, "a command is required");
    }
    if (arguments.front() == "--help" || arguments.front() == "-h") {
        if (arguments.size() != 1) {
            return report_error(error, "--help does not accept arguments");
        }
        print_help(output);
        return 0;
    }

    const auto command = arguments.front();
    const std::vector<std::string_view> command_arguments(arguments.begin() + 1,
                                                          arguments.end());
    if (command == "index") {
        return run_index(command_arguments, output, error);
    }
    if (command == "search") {
        return run_search(command_arguments, output, error);
    }

    return report_error(error, "unknown command '" + std::string(command) + "'");
}

} // namespace scalps
