#include <algorithm>
#include <map>
#include <string_view>
#include <utility>
#include <cstddef>
#include <string>
#include <vector>

#include "scalps/merge.hxx"
#include "scalps/extraction.hxx"
#include "scalps/definition.hxx"

namespace scalps {
namespace {

void add_field(std::vector<std::string> &fields, std::string_view field) {
    if (std::find(fields.begin(), fields.end(), field) == fields.end()) {
        fields.emplace_back(field);
    }
}

void find_differences(const DefinitionRecord &expected,
                      const DefinitionRecord &appearance,
                      std::vector<std::string> &fields) {
    if (expected.kind != appearance.kind) {
        add_field(fields, "kind");
    }
    if (expected.qualified_name != appearance.qualified_name) {
        add_field(fields, "qualified_name");
    }
    if (expected.unqualified_name != appearance.unqualified_name) {
        add_field(fields, "unqualified_name");
    }
    if (expected.identifier_tokens != appearance.identifier_tokens) {
        add_field(fields, "identifier_tokens");
    }
    if (expected.signature != appearance.signature) {
        add_field(fields, "signature");
    }
    if (expected.documentation != appearance.documentation) {
        add_field(fields, "documentation");
    }
    if (!(expected.source_range == appearance.source_range)) {
        add_field(fields, "source_range");
    }
    if (!(expected.context_begin == appearance.context_begin)) {
        add_field(fields, "context_begin");
    }
    if (expected.body != appearance.body) {
        add_field(fields, "body");
    }
}

std::string conflict_message(const std::vector<std::string> &fields) {
    std::string message = "definition appearances disagree in fields: ";
    for (std::size_t index = 0; index < fields.size(); ++index) {
        if (index != 0) {
            message += ", ";
        }
        message += fields[index];
    }
    return message;
}

} // namespace

MergeResult merge_definitions(
    const std::vector<ExtractedDefinition> &appearances) {
    MergeResult result;
    result.input_appearances = appearances.size();

    std::map<DefinitionIdentity, std::vector<const ExtractedDefinition *>>
        groups;
    for (const auto &appearance : appearances) {
        groups[appearance.definition.identity()].push_back(&appearance);
    }

    for (const auto &[identity, group] : groups) {
        result.repeated_appearances += group.size() - 1;

        const auto &first = group.front()->definition;
        std::vector<std::string> differing_fields;
        for (std::size_t index = 1; index < group.size(); ++index) {
            find_differences(first, group[index]->definition, differing_fields);
        }

        if (!differing_fields.empty()) {
            MergeDiagnostic diagnostic;
            diagnostic.identity = identity;
            diagnostic.differing_fields = std::move(differing_fields);
            for (const auto *appearance : group) {
                diagnostic.translation_units.push_back(
                    appearance->translation_unit);
            }
            std::sort(diagnostic.translation_units.begin(),
                      diagnostic.translation_units.end());
            diagnostic.translation_units.erase(
                std::unique(diagnostic.translation_units.begin(),
                            diagnostic.translation_units.end()),
                diagnostic.translation_units.end());
            diagnostic.message = conflict_message(diagnostic.differing_fields);
            result.diagnostics.push_back(std::move(diagnostic));
            ++result.conflicting_definitions;
            continue;
        }

        auto merged = first;
        for (std::size_t index = 1; index < group.size(); ++index) {
            const auto &appearance = group[index]->definition;
            merged.direct_calls.insert(merged.direct_calls.end(),
                                       appearance.direct_calls.begin(),
                                       appearance.direct_calls.end());
            merged.referenced_fields.insert(
                merged.referenced_fields.end(),
                appearance.referenced_fields.begin(),
                appearance.referenced_fields.end());
            merged.referenced_types.insert(merged.referenced_types.end(),
                                           appearance.referenced_types.begin(),
                                           appearance.referenced_types.end());
        }
        merged.normalize_relationships();
        result.definitions.push_back(std::move(merged));
    }

    return result;
}

} // namespace scalps
