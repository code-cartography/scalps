#pragma once

#include <filesystem>
#include <iosfwd>

namespace scalps {

int run(int argc, char **argv, const std::filesystem::path &working_directory,
        std::ostream &output, std::ostream &error);

} // namespace scalps
