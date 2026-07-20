#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scalps/search.hxx"
#include "scalps/definition.hxx"
#include "scalps/text_analysis.hxx"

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

scalps::SearchCandidate make_candidate(const scalps::QueryAnalysis &query,
                                       std::string qualified_name) {
    scalps::SearchCandidate candidate;
    candidate.definition.qualified_name = std::move(qualified_name);
    const auto separator = candidate.definition.qualified_name.rfind("::");
    candidate.definition.unqualified_name =
        separator == std::string::npos
            ? candidate.definition.qualified_name
            : candidate.definition.qualified_name.substr(separator + 2);
    candidate.definition.identifier_tokens =
        scalps::analyze_identifier(candidate.definition.qualified_name);
    std::map<std::string, std::size_t> available;
    for (const auto &token : candidate.definition.identifier_tokens) {
        ++available[token];
    }
    for (const auto &token : query.normalized_tokens) {
        auto match = available.find(token);
        if (match != available.end() && match->second > 0) {
            ++candidate.evidence.identifier_token_matches;
            --match->second;
        }
    }
    return candidate;
}

void test_exact_names_and_prefixes() {
    const auto query = scalps::analyze_query("set wrap mode");

    auto qualified = make_candidate(query, "Editor::SetWrapMode");
    qualified.evidence.exact_qualified_name = true;
    const auto qualified_score =
        scalps::score_structural_name(query, qualified);
    expect_near(qualified_score.exact_qualified_name, 12.0,
                "an exact qualified name receives its configured weight");
    expect_near(qualified_score.exact_unqualified_name, 0.0,
                "qualified evidence does not imply unqualified evidence");

    auto unqualified = make_candidate(query, "Editor::SetWrapMode");
    unqualified.evidence.exact_unqualified_name = true;
    const auto unqualified_score =
        scalps::score_structural_name(query, unqualified);
    expect_near(unqualified_score.exact_unqualified_name, 10.0,
                "an exact unqualified name receives its configured weight");

    auto unscoped = make_candidate(query, "SetWrapMode");
    unscoped.evidence.exact_qualified_name = true;
    unscoped.evidence.exact_unqualified_name = true;
    const auto unscoped_score = scalps::score_structural_name(query, unscoped);
    expect_near(unscoped_score.exact_qualified_name, 12.0,
                "an unscoped exact name receives the qualified tier");
    expect_near(unscoped_score.exact_unqualified_name, 0.0,
                "overlapping exact flags do not receive both bonuses");

    const auto prefix_query = scalps::analyze_query("set wrap");
    const auto prefix_score = scalps::score_structural_name(
        prefix_query, make_candidate(prefix_query, "Editor::SetWrapMode"));
    expect_near(prefix_score.name_prefix, 4.0,
                "a proper unqualified-name token prefix is rewarded");
    expect_near(unqualified_score.name_prefix, 0.0,
                "a complete name is not also treated as a prefix");

    const auto qualified_prefix_query = scalps::analyze_query("editor set");
    const auto qualified_prefix = scalps::score_structural_name(
        qualified_prefix_query,
        make_candidate(qualified_prefix_query, "Editor::SetWrapMode"));
    expect_near(qualified_prefix.name_prefix, 0.0,
                "class qualifiers do not create an unqualified-name prefix");
}

void test_coverage_and_unsupported_tokens() {
    const auto query = scalps::analyze_query("set wrap mode");
    const auto full = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::SetWrapMode"));
    expect_near(full.identifier_coverage, 20.0,
                "full query coverage receives the complete weight");
    expect_near(full.qualifier_coverage, 0.0,
                "unmatched namespace and class tokens are neutral");
    expect_near(full.ordered_identifier_coverage, 2.0,
                "in-order unqualified-name tokens receive the complete weight");
    expect_near(full.unsupported_identifier_tokens, 0.0,
                "namespace and class tokens are not extra name tokens");

    const auto partial = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::SetWrapping"));
    expect_near(partial.identifier_coverage, 40.0 / 3.0,
                "partial query coverage is proportional");
    expect_near(partial.unsupported_identifier_tokens, 0.0,
                "matched unqualified tokens are not penalized");

    const auto none = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::Clear"));
    expect_near(none.identifier_coverage, 0.0,
                "a name without query tokens receives no coverage score");
    expect_near(none.unsupported_identifier_tokens, -2.0,
                "only unsupported unqualified-name tokens are penalized");

    const auto qualifier_query = scalps::analyze_query("editor wrap mode");
    const auto qualifier = scalps::score_structural_name(
        qualifier_query,
        make_candidate(qualifier_query, "fixture::Editor::SetWrapMode"));
    expect_near(qualifier.qualifier_coverage, 1.0 / 3.0,
                "a matching class name provides weaker separate evidence");

    const auto repeated_query = scalps::analyze_query("set set set");
    const auto repeated = scalps::score_structural_name(
        repeated_query, make_candidate(repeated_query, "Editor::SetSetMode"));
    expect_near(repeated.identifier_coverage, 40.0 / 3.0,
                "coverage preserves multiset token matching");

    const auto empty_query = scalps::analyze_query("!!!");
    const auto empty = scalps::score_structural_name(
        empty_query, make_candidate(empty_query, "Editor::Set"));
    expect_near(empty.identifier_coverage, 0.0,
                "an empty normalized query does not divide by zero");
}

void test_operation_forms() {
    const auto set_query = scalps::analyze_query("set wrap mode");
    const auto agreement = scalps::score_structural_name(
        set_query, make_candidate(set_query, "fixture::Setters::SetWrapMode"));
    expect_near(agreement.operation_agreement, 9.0,
                "matching operation forms are rewarded");
    expect_near(agreement.operation_disagreement, 0.0,
                "agreement does not also record disagreement");

    const auto disagreement = scalps::score_structural_name(
        set_query, make_candidate(set_query, "fixture::Setters::GetWrapMode"));
    expect_near(disagreement.operation_agreement, 0.0,
                "conflicting operation forms receive no agreement reward");
    expect_near(disagreement.operation_disagreement, -12.0,
                "conflicting operation forms receive a visible penalty");

    const auto show_query = scalps::analyze_query("show list");
    const auto embedded_operation = scalps::score_structural_name(
        show_query,
        make_candidate(show_query,
                       "Scintilla::Internal::ScintillaBase::AutoCShow"));
    expect_near(embedded_operation.operation_agreement, 9.0,
                "an operation anywhere in the unqualified name agrees");

    const auto no_operation_query = scalps::analyze_query("wrap mode");
    const auto query_without_operation = scalps::score_structural_name(
        no_operation_query,
        make_candidate(no_operation_query, "Editor::SetWrapMode"));
    expect_near(query_without_operation.operation_agreement, 0.0,
                "an unclassified query has no operation contribution");

    const auto symbol_without_operation = scalps::score_structural_name(
        set_query, make_candidate(set_query, "Editor::ApplyWrapMode"));
    expect_near(symbol_without_operation.operation_disagreement, 0.0,
                "an unclassified symbol has no operation contribution");
}

void test_sibling_names() {
    const auto query = scalps::analyze_query("set wrap mode");
    const auto direct = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::SetWrapMode"));
    const auto extra = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::SetWrapIndentMode"));
    const auto wrong_operation = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::GetWrapMode"));
    const auto partial = scalps::score_structural_name(
        query, make_candidate(query, "fixture::Editor::SetWrapping"));

    expect_near(direct.operation_agreement, extra.operation_agreement,
                "set siblings receive the same operation reward");
    expect_near(extra.unsupported_identifier_tokens,
                direct.unsupported_identifier_tokens - 2.0,
                "the extra indent token is the visible sibling penalty");
    expect(direct.total() > extra.total(),
           "SetWrapMode outranks SetWrapIndentMode");
    expect(direct.total() > wrong_operation.total(),
           "SetWrapMode outranks a conflicting get operation");
    expect(direct.total() > partial.total(),
           "full query coverage outranks a partial name match");

    const auto ordered_query = scalps::analyze_query("set wrap mode");
    const auto ordered = scalps::score_structural_name(
        ordered_query, make_candidate(ordered_query, "Editor::SetWrapMode"));
    const auto reordered = scalps::score_structural_name(
        ordered_query, make_candidate(ordered_query, "Editor::ModeWrapSet"));
    expect(ordered.ordered_identifier_coverage >
               reordered.ordered_identifier_coverage,
           "query tokens in symbol-name order receive more evidence");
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
    configuration.qualifier_coverage_weight = 5.0;
    configuration.ordered_identifier_coverage_weight = 6.0;
    configuration.unsupported_identifier_token_penalty = 7.0;
    configuration.operation_agreement_weight = 8.0;
    configuration.operation_disagreement_penalty = 9.0;

    const auto query = scalps::analyze_query("set wrap");
    auto candidate = make_candidate(query, "Scope::SetWrapMode");
    candidate.evidence.exact_qualified_name = true;
    const auto score =
        scalps::score_structural_name(query, candidate, configuration);
    expect_near(score.exact_qualified_name, 1.0,
                "exact scoring uses the supplied configuration");
    expect_near(score.name_prefix, 3.0,
                "prefix scoring uses the supplied configuration");
    expect_near(score.identifier_coverage, 4.0,
                "coverage scoring uses the supplied configuration");
    expect_near(score.qualifier_coverage, 0.0,
                "qualifier scoring uses the supplied configuration");
    expect_near(score.ordered_identifier_coverage, 6.0,
                "ordered scoring uses the supplied configuration");
    expect_near(score.unsupported_identifier_tokens, -7.0,
                "penalty scoring uses the supplied configuration");
    expect_near(score.operation_agreement, 8.0,
                "operation scoring uses the supplied configuration");
    expect_near(score.total(), 15.0,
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
