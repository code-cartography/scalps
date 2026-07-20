#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "scalps/compilation_database.hxx"
#include "scalps/context.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/storage.hxx"
#include "sha256.hxx"

namespace scalps {
namespace {

namespace fs = std::filesystem;

fs::path resolve_source_file(const fs::path &project_root,
                             std::string_view project_file) {
    std::error_code error;
    const auto root = fs::weakly_canonical(project_root, error);
    if (error) {
        throw DefinitionContextError("cannot resolve project root '" +
                                     project_root.string() +
                                     "': " + error.message());
    }
    if (!fs::is_directory(root, error) || error) {
        throw DefinitionContextError("project root is not a readable "
                                     "directory: " +
                                     root.string());
    }
    const auto source = fs::weakly_canonical(root / project_file, error);
    if (error) {
        throw DefinitionContextError("cannot resolve indexed source file '" +
                                     std::string(project_file) +
                                     "': " + error.message());
    }
    const auto relative = project_relative_path(source, root);
    if (!relative || *relative != project_file) {
        throw DefinitionContextError(
            "indexed source path is outside the project root: " +
            std::string(project_file));
    }
    if (!fs::is_regular_file(source, error) || error) {
        throw DefinitionContextError("indexed source is not a readable file: " +
                                     source.string());
    }
    return source;
}

std::string expected_content_hash(const IndexInputManifest &manifest,
                                  std::string_view project_file) {
    std::optional<std::string> expected;
    for (const auto &translation_unit : manifest.translation_units) {
        for (const auto &dependency : translation_unit.dependencies) {
            if (dependency.path_kind != InputPathKind::project ||
                dependency.path != project_file) {
                continue;
            }
            if (expected && *expected != dependency.content_hash) {
                throw DefinitionContextError(
                    "index records conflicting content hashes for source " +
                    std::string(project_file));
            }
            expected = dependency.content_hash;
        }
    }
    if (!expected) {
        throw DefinitionContextError("index manifest does not record source " +
                                     std::string(project_file));
    }
    return *expected;
}

std::string read_source(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw DefinitionContextError("cannot read indexed source file: " +
                                     path.string());
    }
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

DefinitionContextBlock make_block(DefinitionContextRole role,
                                  const DefinitionRecord &definition,
                                  std::string_view source) {
    const auto range = definition.context_range();
    if (range.begin.byte_offset > definition.source_range.begin.byte_offset ||
        definition.source_range.begin.byte_offset > range.end.byte_offset ||
        range.end.byte_offset > source.size()) {
        throw DefinitionContextError("indexed context range is invalid for " +
                                     definition.qualified_name + " in " +
                                     range.file);
    }
    return {role, definition,
            std::string(source.substr(range.begin.byte_offset,
                                      range.end.byte_offset -
                                          range.begin.byte_offset))};
}

} // namespace

std::vector<DefinitionContextBlock> load_definition_context(
    const DefinitionStorage &storage, const fs::path &project_root,
    const DefinitionRecord &target, std::size_t before, std::size_t after) {
    const auto source_path =
        resolve_source_file(project_root, target.source_range.file);
    const auto expected = expected_content_hash(storage.input_manifest(),
                                                target.source_range.file);
    const auto source = read_source(source_path);
    internal::Sha256 hash;
    hash.update(source);
    const auto actual = hash.finish();
    if (actual != expected) {
        throw DefinitionContextError(
            "indexed source has changed: " + target.source_range.file +
            "; run 'scalps index' before requesting context");
    }
    const auto neighbors =
        storage.definition_neighbors(target.identity(), before, after);

    std::vector<DefinitionContextBlock> blocks;
    blocks.reserve(neighbors.previous.size() + 1 + neighbors.next.size());
    for (const auto &definition : neighbors.previous) {
        blocks.push_back(
            make_block(DefinitionContextRole::previous, definition, source));
    }
    blocks.push_back(make_block(DefinitionContextRole::target, target, source));
    for (const auto &definition : neighbors.next) {
        blocks.push_back(
            make_block(DefinitionContextRole::next, definition, source));
    }
    return blocks;
}

} // namespace scalps
