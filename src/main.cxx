#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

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

int report_error(std::string_view message) {
    std::cerr << "scalps: error: " << message << "\n"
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

int run_index(const std::vector<std::string_view> &arguments) {
    std::filesystem::path compile_commands{std::string(default_compile_commands)};
    std::filesystem::path index{std::string(default_index)};

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(std::cout);
            return 0;
        }
        if (argument == "--compile-commands") {
            if (!read_option_value(arguments, position, compile_commands)) {
                return report_error("--compile-commands requires a path");
            }
            continue;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error("--index requires a path");
            }
            continue;
        }
        return report_error("unknown index option '" + std::string(argument) + "'");
    }

    std::cout << "index command ready\n"
              << "compilation database: " << compile_commands.string() << "\n"
              << "index: " << index.string() << "\n";
    return 0;
}

int run_search(const std::vector<std::string_view> &arguments) {
    std::filesystem::path index{std::string(default_index)};
    std::vector<std::string_view> query_parts;

    for (std::size_t position = 0; position < arguments.size(); ++position) {
        const auto argument = arguments[position];
        if (argument == "--help") {
            print_help(std::cout);
            return 0;
        }
        if (argument == "--index") {
            if (!read_option_value(arguments, position, index)) {
                return report_error("--index requires a path");
            }
            continue;
        }
        if (argument.size() >= 2 && argument.substr(0, 2) == "--") {
            return report_error("unknown search option '" + std::string(argument) + "'");
        }
        query_parts.push_back(argument);
    }

    if (query_parts.empty()) {
        return report_error("search requires a query");
    }

    std::cout << "search command ready\n"
              << "index: " << index.string() << "\n"
              << "query:";
    for (const auto part : query_parts) {
        std::cout << ' ' << part;
    }
    std::cout << '\n';
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    std::vector<std::string_view> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }

    if (arguments.empty()) {
        return report_error("a command is required");
    }
    if (arguments.front() == "--help" || arguments.front() == "-h") {
        if (arguments.size() != 1) {
            return report_error("--help does not accept arguments");
        }
        print_help(std::cout);
        return 0;
    }

    const auto command = arguments.front();
    const std::vector<std::string_view> command_arguments(arguments.begin() + 1,
                                                          arguments.end());
    if (command == "index") {
        return run_index(command_arguments);
    }
    if (command == "search") {
        return run_search(command_arguments);
    }

    return report_error("unknown command '" + std::string(command) + "'");
}
