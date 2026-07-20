#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>

#include "scalps/cli.hxx"

int main(int argc, char **argv) {
    std::error_code error;
    const auto working_directory = std::filesystem::current_path(error);
    if (error) {
        std::cerr << "scalps: error: cannot determine the working directory: "
                  << error.message() << '\n';
        return 2;
    }
    return scalps::run(argc, argv, working_directory, std::cout, std::cerr);
}
