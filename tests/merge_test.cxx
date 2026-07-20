#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scalps/merge.hxx"
#include "scalps/extraction.hxx"
#include "scalps/definition.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "merge test failed: " << message << '\n';
        std::exit(1);
    }
}

scalps::DefinitionRecord make_record(std::string usr = "usr-b",
                                     std::size_t offset = 42) {
    return {
        std::move(usr),
        scalps::DefinitionKind::method,
        "fixture::Editor::setWrapMode",
        "setWrapMode",
        {},
        "void fixture::Editor::setWrapMode(int mode)",
        "Set the line wrapping mode.",
        {"tests/fixtures/definitions.cxx", {5, 1, offset}, {7, 2, offset + 59}},
        "{\n    wrap_mode_ = mode;\n}",
        {"fixture::notify"},
        {"fixture::Editor::wrap_mode_"},
        {"int"},
        {4, 1, offset - 10},
    };
}

scalps::ExtractedDefinition appearance(std::string translation_unit,
                                       scalps::DefinitionRecord definition) {
    return {std::move(translation_unit), std::move(definition)};
}

void test_single_appearance_passes_through() {
    const auto record = make_record();
    const auto result = scalps::merge_definitions(
        {appearance("tests/fixtures/definitions.cxx", record)});

    expect(result.input_appearances == 1 && result.repeated_appearances == 0 &&
               result.conflicting_definitions == 0,
           "a single appearance is counted without a repeat or conflict");
    expect(result.definitions == std::vector<scalps::DefinitionRecord>{record},
           "a single appearance passes through unchanged");
    expect(result.diagnostics.empty(),
           "a single appearance has no merge diagnostic");
}

void test_relationships_are_combined_stably() {
    auto first = make_record();
    first.direct_calls = {"fixture::z", "fixture::shared"};
    first.referenced_fields = {"fixture::Editor::z_"};
    first.referenced_types = {"long", "int"};

    auto second = make_record();
    second.direct_calls = {"fixture::a", "fixture::shared"};
    second.referenced_fields = {"fixture::Editor::a_", "fixture::Editor::z_"};
    second.referenced_types = {"int", "char"};

    std::vector<scalps::ExtractedDefinition> appearances{
        appearance("z.cxx", first),
        appearance("a.cxx", second),
    };
    const auto forward = scalps::merge_definitions(appearances);
    std::reverse(appearances.begin(), appearances.end());
    const auto reversed = scalps::merge_definitions(appearances);

    expect(forward.repeated_appearances == 1 &&
               forward.definitions.size() == 1 && forward.diagnostics.empty(),
           "repeated compatible appearances collapse to one definition");
    const auto &merged = forward.definitions.front();
    expect(merged.direct_calls ==
               std::vector<std::string>(
                   {"fixture::a", "fixture::shared", "fixture::z"}),
           "direct calls are combined, sorted, and deduplicated");
    expect(merged.referenced_fields ==
               std::vector<std::string>(
                   {"fixture::Editor::a_", "fixture::Editor::z_"}),
           "referenced fields are combined, sorted, and deduplicated");
    expect(merged.referenced_types ==
               std::vector<std::string>({"char", "int", "long"}),
           "referenced types are combined, sorted, and deduplicated");
    expect(forward.definitions == reversed.definitions,
           "merged evidence is independent of appearance order");
}

void test_conflicts_are_diagnosed_and_omitted() {
    auto first = make_record();
    auto second = make_record();
    second.signature = "void fixture::Editor::setWrapMode(long mode)";
    second.body = "{\n    wrap_mode_ = static_cast<int>(mode);\n}";

    std::vector<scalps::ExtractedDefinition> appearances{
        appearance("z.cxx", first),
        appearance("a.cxx", second),
    };
    const auto forward = scalps::merge_definitions(appearances);
    std::reverse(appearances.begin(), appearances.end());
    const auto reversed = scalps::merge_definitions(appearances);

    expect(forward.repeated_appearances == 1 &&
               forward.conflicting_definitions == 1,
           "a repeated identity with different evidence is a conflict");
    expect(forward.definitions.empty(),
           "a conflicting definition is omitted instead of selected");
    expect(forward.diagnostics.size() == 1,
           "one conflict produces one diagnostic");
    const auto &diagnostic = forward.diagnostics.front();
    expect(diagnostic.issue == scalps::MergeIssue::conflicting_definition &&
               diagnostic.identity == first.identity(),
           "the diagnostic identifies the conflicting written definition");
    expect(diagnostic.translation_units ==
               std::vector<std::string>({"a.cxx", "z.cxx"}),
           "the diagnostic names contributing translation units stably");
    expect(diagnostic.differing_fields ==
               std::vector<std::string>({"signature", "body"}),
           "the diagnostic identifies every differing evidence field");
    expect(forward.diagnostics == reversed.diagnostics,
           "conflict diagnostics are independent of appearance order");
}

void test_identity_boundaries_and_output_order() {
    auto later = make_record("usr-b", 42);
    auto earlier = make_record("usr-a", 42);
    auto other_site = make_record("usr-b", 142);

    const auto result = scalps::merge_definitions(
        {appearance("later.cxx", later), appearance("other.cxx", other_site),
         appearance("earlier.cxx", earlier)});

    expect(result.definitions.size() == 3 && result.repeated_appearances == 0,
           "the same USR at a different written site remains separate");
    expect(result.definitions[0].identity() == earlier.identity() &&
               result.definitions[1].identity() == later.identity() &&
               result.definitions[2].identity() == other_site.identity(),
           "merged definitions use stable identity order");
}

void test_removing_appearances_removes_relationship_evidence() {
    auto retained = make_record("usr-header");
    retained.direct_calls = {"fixture::retainedCall"};
    auto removed = retained;
    removed.direct_calls = {"fixture::removedCall"};

    const auto both = scalps::merge_definitions(
        {appearance("retained.cxx", retained),
         appearance("removed.cxx", removed)});
    const auto one = scalps::merge_definitions(
        {appearance("retained.cxx", retained)});
    const auto none = scalps::merge_definitions({});

    expect(both.definitions.size() == 1 &&
               both.definitions[0].direct_calls ==
                   std::vector<std::string>(
                       {"fixture::removedCall", "fixture::retainedCall"}),
           "a shared header definition combines contributor evidence");
    expect(one.definitions.size() == 1 &&
               one.definitions[0].direct_calls ==
                   std::vector<std::string>{"fixture::retainedCall"},
           "removing one header appearance removes only its evidence");
    expect(none.definitions.empty(),
           "removing the last appearance removes the merged definition");
}

void test_conflict_appears_and_resolves_with_replacement() {
    const auto retained = make_record("usr-replaced");
    auto conflicting = retained;
    conflicting.body = "{\n    wrap_mode_ = mode + 1;\n}";

    const auto compatible = scalps::merge_definitions(
        {appearance("retained.cxx", retained),
         appearance("replaced.cxx", retained)});
    const auto disagreement = scalps::merge_definitions(
        {appearance("retained.cxx", retained),
         appearance("replaced.cxx", conflicting)});
    const auto resolved = scalps::merge_definitions(
        {appearance("retained.cxx", retained),
         appearance("replaced.cxx", retained)});

    expect(compatible.conflicting_definitions == 0 &&
               compatible.definitions.size() == 1,
           "compatible contributors begin with one merged definition");
    expect(disagreement.conflicting_definitions == 1 &&
               disagreement.definitions.empty(),
           "replacement evidence can introduce a merge conflict");
    expect(resolved.input_appearances == compatible.input_appearances &&
               resolved.repeated_appearances ==
                   compatible.repeated_appearances &&
               resolved.conflicting_definitions == 0 &&
               resolved.definitions == compatible.definitions &&
               resolved.diagnostics.empty(),
           "a compatible replacement resolves the merge conflict");
}

} // namespace

int main() {
    test_single_appearance_passes_through();
    test_relationships_are_combined_stably();
    test_conflicts_are_diagnosed_and_omitted();
    test_identity_boundaries_and_output_order();
    test_removing_appearances_removes_relationship_evidence();
    test_conflict_appears_and_resolves_with_replacement();
}
