#include "scalps/search.hxx"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "structural ranking test failed: " << message << '\n';
        std::exit(1);
    }
}

void expect_near(double actual, double expected, std::string_view message) {
    expect(std::abs(actual - expected) < 0.000001, message);
}

scalps::SearchCandidate make_candidate(std::string qualified_name,
                                       std::size_t token_matches) {
    scalps::SearchCandidate candidate;
    candidate.definition.qualified_name = std::move(qualified_name);
    const auto separator = candidate.definition.qualified_name.rfind("::");
    candidate.definition.unqualified_name =
        separator == std::string::npos
            ? candidate.definition.qualified_name
            : candidate.definition.qualified_name.substr(separator + 2);
    candidate.definition.identifier_tokens =
        scalps::analyze_identifier(candidate.definition.qualified_name);
    candidate.evidence.identifier_token_matches = token_matches;
    return candidate;
}

void test_exact_names_and_prefixes() {
    const auto query = scalps::analyze_query("set wrap mode");

    auto qualified = make_candidate("Editor::SetWrapMode", 3);
    qualified.evidence.exact_qualified_name = true;
    const auto qualified_score =
        scalps::score_structural_name(query, qualified);
    expect_near(qualified_score.exact_qualified_name, 12.0,
                "an exact qualified name receives its configured weight");
    expect_near(qualified_score.exact_unqualified_name, 0.0,
                "qualified evidence does not imply unqualified evidence");

    auto unqualified = make_candidate("Editor::SetWrapMode", 3);
    unqualified.evidence.exact_unqualified_name = true;
    const auto unqualified_score =
        scalps::score_structural_name(query, unqualified);
    expect_near(unqualified_score.exact_unqualified_name, 10.0,
                "an exact unqualified name receives its configured weight");

    const auto prefix_score = scalps::score_structural_name(
        scalps::analyze_query("set wrap"),
        make_candidate("Editor::SetWrapMode", 2));
    expect_near(prefix_score.name_prefix, 4.0,
                "a proper unqualified-name token prefix is rewarded");
    expect_near(unqualified_score.name_prefix, 0.0,
                "a complete name is not also treated as a prefix");

    const auto qualified_prefix = scalps::score_structural_name(
        scalps::analyze_query("editor set"),
        make_candidate("Editor::SetWrapMode", 2));
    expect_near(qualified_prefix.name_prefix, 0.0,
                "class qualifiers do not create an unqualified-name prefix");
}

void test_coverage_and_unsupported_tokens() {
    const auto query = scalps::analyze_query("set wrap mode");
    const auto full = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::SetWrapMode", 3));
    expect_near(full.identifier_coverage, 8.0,
                "full query coverage receives the complete weight");
    expect_near(full.unsupported_identifier_tokens, -2.0,
                "unsupported namespace and class tokens are penalized");

    const auto partial = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::SetWrapping", 2));
    expect_near(partial.identifier_coverage, 16.0 / 3.0,
                "partial query coverage is proportional");
    expect_near(partial.unsupported_identifier_tokens, -2.0,
                "matched normalized tokens are not penalized");

    const auto none = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::Clear", 0));
    expect_near(none.identifier_coverage, 0.0,
                "a name without query tokens receives no coverage score");
    expect_near(none.unsupported_identifier_tokens, -3.0,
                "all unsupported identifier tokens remain visible");

    const auto repeated = scalps::score_structural_name(
        scalps::analyze_query("set set set"),
        make_candidate("Editor::SetSetMode", 2));
    expect_near(repeated.identifier_coverage, 16.0 / 3.0,
                "coverage preserves multiset token matching");

    const auto empty = scalps::score_structural_name(
        scalps::analyze_query("!!!"), make_candidate("Editor::Set", 0));
    expect_near(empty.identifier_coverage, 0.0,
                "an empty normalized query does not divide by zero");
}

void test_operation_forms() {
    const auto agreement = scalps::score_structural_name(
        scalps::analyze_query("set wrap mode"),
        make_candidate("fixture::Setters::SetWrapMode", 3));
    expect_near(agreement.operation_agreement, 3.0,
                "matching operation forms are rewarded");
    expect_near(agreement.operation_disagreement, 0.0,
                "agreement does not also record disagreement");

    const auto disagreement = scalps::score_structural_name(
        scalps::analyze_query("set wrap mode"),
        make_candidate("fixture::Setters::GetWrapMode", 2));
    expect_near(disagreement.operation_agreement, 0.0,
                "conflicting operation forms receive no agreement reward");
    expect_near(disagreement.operation_disagreement, -3.0,
                "conflicting operation forms receive a visible penalty");

    const auto query_without_operation = scalps::score_structural_name(
        scalps::analyze_query("wrap mode"),
        make_candidate("Editor::SetWrapMode", 2));
    expect_near(query_without_operation.operation_agreement, 0.0,
                "an unclassified query has no operation contribution");

    const auto symbol_without_operation = scalps::score_structural_name(
        scalps::analyze_query("set wrap mode"),
        make_candidate("Editor::ApplyWrapMode", 2));
    expect_near(symbol_without_operation.operation_disagreement, 0.0,
                "an unclassified symbol has no operation contribution");
}

void test_sibling_names() {
    const auto query = scalps::analyze_query("set wrap mode");
    const auto direct = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::SetWrapMode", 3));
    const auto extra = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::SetWrapIndentMode", 3));
    const auto wrong_operation = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::GetWrapMode", 2));
    const auto partial = scalps::score_structural_name(
        query, make_candidate("fixture::Editor::SetWrapping", 2));

    expect_near(direct.operation_agreement, extra.operation_agreement,
                "set siblings receive the same operation reward");
    expect_near(extra.unsupported_identifier_tokens,
                direct.unsupported_identifier_tokens - 1.0,
                "the extra indent token is the visible sibling penalty");
    expect(direct.total() > extra.total(),
           "SetWrapMode outranks SetWrapIndentMode");
    expect(direct.total() > wrong_operation.total(),
           "SetWrapMode outranks a conflicting get operation");
    expect(direct.total() > partial.total(),
           "full query coverage outranks a partial name match");
}

void test_configuration_and_total() {
    scalps::ScoreConfiguration configuration;
    expect(configuration.version ==
               scalps::current_ranking_configuration_version,
           "the default configuration carries the current ranking version");
    configuration.exact_qualified_name_weight = 1.0;
    configuration.exact_unqualified_name_weight = 2.0;
    configuration.name_prefix_weight = 3.0;
    configuration.identifier_coverage_weight = 4.0;
    configuration.unsupported_identifier_token_penalty = 5.0;
    configuration.operation_agreement_weight = 6.0;
    configuration.operation_disagreement_penalty = 7.0;

    auto candidate = make_candidate("Scope::SetWrapMode", 2);
    candidate.evidence.exact_qualified_name = true;
    const auto score = scalps::score_structural_name(
        scalps::analyze_query("set wrap"), candidate, configuration);
    expect_near(score.exact_qualified_name, 1.0,
                "exact scoring uses the supplied configuration");
    expect_near(score.name_prefix, 3.0,
                "prefix scoring uses the supplied configuration");
    expect_near(score.identifier_coverage, 4.0,
                "coverage scoring uses the supplied configuration");
    expect_near(score.unsupported_identifier_tokens, -10.0,
                "penalty scoring uses the supplied configuration");
    expect_near(score.operation_agreement, 6.0,
                "operation scoring uses the supplied configuration");
    expect_near(score.total(), 4.0,
                "the total includes every positive and negative component");
}

} // namespace

int main() {
    test_exact_names_and_prefixes();
    test_coverage_and_unsupported_tokens();
    test_operation_forms();
    test_sibling_names();
    test_configuration_and_total();
}
