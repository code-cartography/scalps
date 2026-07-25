#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <optional>
#include <vector>

#include "scalps/indexing.hxx"
#include "scalps/merge.hxx"
#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"
#include "scalps/extraction.hxx"
#include "scalps/index_manifest.hxx"

namespace {

void fail(std::string_view message) {
    std::cerr << "CLI index inspection failed: " << message << '\n';
    std::exit(1);
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 5) {
        fail("expected index, revision, count, and definition names");
    }

    scalps::DefinitionStorage storage(std::filesystem::absolute(argv[1]));
    const auto identity = storage.index_identity();
    if (!identity) {
        fail("index identity is missing");
    }
    const std::string expected_revision = argv[2];
    if (identity->source_revision != expected_revision) {
        fail("source revision does not match");
    }
    if (identity->compilation_database_hash.rfind("sha256:", 0) != 0 ||
        identity->compilation_database_hash.size() != 71) {
        fail("compilation database hash is not a SHA-256 value");
    }
    if (identity->extractor_version != scalps::current_extractor_version) {
        fail("extractor version does not match");
    }
    const auto manifest = storage.input_manifest();
    if (manifest.translation_units.size() != 2 ||
        std::any_of(manifest.translation_units.begin(),
                    manifest.translation_units.end(), [](const auto &input) {
                        return input.command_hash.rfind("sha256:", 0) != 0 ||
                               input.effective_command_hash.rfind("sha256:",
                                                                 0) != 0 ||
                               input.query_protocol_version != 0 ||
                               !input.resolved_driver.empty() ||
                               !input.query_configuration_hash.empty() ||
                               input.dependencies.empty();
                    })) {
        fail("complete translation-unit input manifests were not stored");
    }
    const auto artifacts = storage.translation_unit_artifacts();
    if (artifacts.size() != manifest.translation_units.size()) {
        fail("every translation-unit manifest is backed by an artifact");
    }
    std::size_t appearance_count = 0;
    for (std::size_t index = 0; index < artifacts.size(); ++index) {
        if (artifacts[index].project_file !=
                manifest.translation_units[index].project_file ||
            artifacts[index].command_hash !=
                manifest.translation_units[index].command_hash) {
            fail("artifact ownership does not match manifest order");
        }
        appearance_count += artifacts[index].appearances.size();
    }
    if (appearance_count != 11) {
        fail("raw translation-unit appearances were not stored");
    }

    const auto definitions = storage.definitions();
    auto reopened_merge = scalps::merge_definitions(
        scalps::appearances_from_translation_unit_artifacts(artifacts));
    if (!reopened_merge.diagnostics.empty()) {
        fail("reopened raw appearances do not merge cleanly");
    }
    scalps::populate_identifier_tokens(reopened_merge.definitions);
    if (reopened_merge.definitions != definitions) {
        fail("reopened raw appearances do not reproduce searchable records");
    }
    const auto expected_count = static_cast<std::size_t>(std::stoul(argv[3]));
    if (definitions.size() != expected_count) {
        fail("definition count does not match");
    }
    for (int index = 4; index < argc; ++index) {
        const auto found = std::find_if(
            definitions.begin(), definitions.end(), [&](const auto &record) {
                return record.qualified_name == argv[index] &&
                       record.identifier_tokens ==
                           scalps::analyze_identifier(record.qualified_name) &&
                       !record.source_range.file.empty() &&
                       record.source_range.begin.line != 0 &&
                       record.source_range.end.byte_offset >
                           record.source_range.begin.byte_offset;
            });
        if (found == definitions.end()) {
            fail("expected definition, tokens, and source range were not "
                 "stored");
        }
    }
}
