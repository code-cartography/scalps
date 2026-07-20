#pragma once

#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "scalps/definition.hxx"

namespace scalps {

class DefinitionStorage;

class DefinitionContextError : public std::runtime_error {
public:
    explicit DefinitionContextError(const std::string &message)
        : std::runtime_error(message) {}
};

enum class DefinitionContextRole {
    previous,
    target,
    next,
};

struct DefinitionContextBlock {
    DefinitionContextRole role = DefinitionContextRole::target;
    DefinitionRecord definition;
    std::string source;
};

// Reads the target and requested file-local neighbors from the indexed source
// file. The file must still match the content hash stored during indexing.
std::vector<DefinitionContextBlock> load_definition_context(
    const DefinitionStorage &storage, const std::filesystem::path &project_root,
    const DefinitionRecord &target, std::size_t before, std::size_t after);

} // namespace scalps
