#include <cstdlib>
#include <iostream>
#include <string_view>
#include <string>
#include <vector>

#include "scalps/search.hxx"
#include "scalps/definition.hxx"
#include "scalps/text_analysis.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "lexical ranking test failed: " << message << '\n';
        std::exit(1);
    }
}

void expect_near(double actual, double expected, std::string_view message) {
    expect(std::abs(actual - expected) < 0.000001, message);
}

void set_all_fields(scalps::SearchCandidate &candidate, std::string_view text) {
    candidate.definition.qualified_name = std::string(text);
    candidate.definition.unqualified_name = std::string(text);
    candidate.definition.documentation = std::string(text);
    candidate.definition.signature = std::string(text);
    candidate.definition.direct_calls = {std::string(text)};
    candidate.definition.referenced_fields = {std::string(text)};
    candidate.definition.referenced_types = {std::string(text)};
    candidate.definition.body = std::string(text);
    candidate.definition.source_range.file = std::string(text);
}

void test_each_field_uses_its_weight() {
    scalps::ScoreConfiguration configuration;
    configuration.lexical_names_weight = 1.0;
    configuration.lexical_documentation_weight = 2.0;
    configuration.lexical_signature_weight = 3.0;
    configuration.lexical_direct_calls_weight = 4.0;
    configuration.lexical_referenced_fields_weight = 5.0;
    configuration.lexical_referenced_types_weight = 6.0;
    configuration.lexical_body_weight = 7.0;
    configuration.lexical_path_weight = 8.0;

    scalps::SearchCandidate candidate;
    set_all_fields(candidate, "alpha beta");
    candidate.evidence.lexical = {2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0};
    const auto score = scalps::score_lexical_fields(
        scalps::analyze_query("alpha beta"), candidate, configuration);

    expect_near(score.names, 2.0 / 3.0,
                "name strength uses the name weight");
    expect_near(score.documentation, 4.0 / 3.0,
                "documentation strength uses the documentation weight");
    expect_near(score.signature, 2.0,
                "signature strength uses the signature weight");
    expect_near(score.direct_calls, 8.0 / 3.0,
                "direct-call strength uses the direct-call weight");
    expect_near(score.referenced_fields, 10.0 / 3.0,
                "referenced-field strength uses its weight");
    expect_near(score.referenced_types, 4.0,
                "referenced-type strength uses its weight");
    expect_near(score.body, 14.0 / 3.0,
                "body strength uses the body weight");
    expect_near(score.path, 16.0 / 3.0,
                "path strength uses the path weight");
    expect_near(score.total(), 24.0,
                "the lexical total contains every field exactly once");
}

void test_absent_and_isolated_fields() {
    scalps::SearchCandidate candidate;
    set_all_fields(candidate, "alpha");
    const auto query = scalps::analyze_query("alpha");
    const auto absent = scalps::score_lexical_fields(query, candidate);
    expect_near(absent.total(), 0.0,
                "absent lexical evidence has no contribution");

    using Field = double scalps::LexicalMatchValues::*;
    using ScoreField = double scalps::LexicalFieldScore::*;
    struct FieldCase {
        Field match;
        ScoreField score;
        double expected;
    };
    const FieldCase fields[] = {
        {&scalps::LexicalMatchValues::names, &scalps::LexicalFieldScore::names,
         3.0},
        {&scalps::LexicalMatchValues::documentation,
         &scalps::LexicalFieldScore::documentation, 2.0},
        {&scalps::LexicalMatchValues::signature,
         &scalps::LexicalFieldScore::signature, 1.5},
        {&scalps::LexicalMatchValues::direct_calls,
         &scalps::LexicalFieldScore::direct_calls, 1.0},
        {&scalps::LexicalMatchValues::referenced_fields,
         &scalps::LexicalFieldScore::referenced_fields, 1.0},
        {&scalps::LexicalMatchValues::referenced_types,
         &scalps::LexicalFieldScore::referenced_types, 1.0},
        {&scalps::LexicalMatchValues::body, &scalps::LexicalFieldScore::body,
         0.25},
        {&scalps::LexicalMatchValues::path, &scalps::LexicalFieldScore::path,
         0.125},
    };
    for (const auto &field : fields) {
        candidate.evidence.lexical = {};
        candidate.evidence.lexical.*field.match = 1.0;
        const auto score = scalps::score_lexical_fields(query, candidate);
        expect_near(score.*field.score, field.expected,
                    "an isolated field receives its default weight");
        expect_near(score.total(), field.expected,
                    "an isolated field is the complete lexical total");
    }
}

void test_weight_priorities() {
    scalps::SearchCandidate candidate;
    set_all_fields(candidate, "alpha");
    const auto query = scalps::analyze_query("alpha");
    candidate.evidence.lexical.names = 1.0;
    const auto name = scalps::score_lexical_fields(query, candidate);

    candidate.evidence.lexical = {};
    candidate.evidence.lexical.documentation = 1.0;
    const auto documentation = scalps::score_lexical_fields(query, candidate);

    candidate.evidence.lexical = {};
    candidate.evidence.lexical.signature = 1.0;
    const auto signature = scalps::score_lexical_fields(query, candidate);

    candidate.evidence.lexical = {};
    candidate.evidence.lexical.direct_calls = 1.0;
    const auto relationship = scalps::score_lexical_fields(query, candidate);

    candidate.evidence.lexical = {};
    candidate.evidence.lexical.body = 1.0;
    const auto body = scalps::score_lexical_fields(query, candidate);

    candidate.evidence.lexical = {};
    candidate.evidence.lexical.path = 1.0;
    const auto path = scalps::score_lexical_fields(query, candidate);

    expect(name.total() > documentation.total(),
           "lexical name evidence outweighs documentation");
    expect(documentation.total() > signature.total(),
           "documentation outweighs signature evidence");
    expect(signature.total() > relationship.total(),
           "signature evidence outweighs relationship evidence");
    expect(relationship.total() > body.total(),
           "relationship evidence outweighs body evidence");
    expect(body.total() > path.total(),
           "body evidence outweighs path evidence");
}

void test_distinct_query_coverage_scales_each_field() {
    const auto query = scalps::analyze_query("alpha beta beta gamma");
    scalps::SearchCandidate candidate;
    candidate.definition.documentation = "alpha";
    candidate.definition.signature = "alpha beta";
    candidate.evidence.lexical.documentation = 3.0;
    candidate.evidence.lexical.signature = 3.0;

    scalps::ScoreConfiguration configuration;
    configuration.lexical_documentation_weight = 1.0;
    configuration.lexical_signature_weight = 1.0;
    const auto score =
        scalps::score_lexical_fields(query, candidate, configuration);

    expect_near(
        score.documentation, 0.25,
        "one of three distinct query tokens scales a field to one third");
    expect_near(
        score.signature, 0.5,
        "two of three distinct query tokens scale a field to two thirds");
}

void test_lexical_strength_is_bounded() {
    const auto query = scalps::analyze_query("alpha");
    scalps::SearchCandidate candidate;
    candidate.definition.documentation = "alpha";

    candidate.evidence.lexical.documentation = 1.0;
    const auto ordinary = scalps::score_lexical_fields(query, candidate);
    candidate.evidence.lexical.documentation = 1000.0;
    const auto strong = scalps::score_lexical_fields(query, candidate);

    expect(strong.documentation > ordinary.documentation,
           "stronger BM25 evidence still increases the field score");
    expect(strong.documentation <
               scalps::ScoreConfiguration{}.lexical_documentation_weight,
           "a lexical field remains below its configured weight");
}

void test_documentation_cannot_overwhelm_structural_name() {
    const auto query = scalps::analyze_query("set line wrap mode");
    scalps::SearchCandidate desired;
    desired.definition.qualified_name =
        "Scintilla::Internal::Editor::SetWrapMode";
    desired.definition.unqualified_name = "SetWrapMode";
    desired.definition.documentation =
        "Sets how lines wider than the window wrap: Word breaks on word or "
        "style boundaries, Char between any characters, Whitespace on "
        "whitespace, and None disables wrapping.";
    desired.evidence.lexical.documentation = 3.35;

    scalps::SearchCandidate incidental;
    incidental.definition.qualified_name =
        "Scintilla::Internal::Editor::SetMarginSensitiveN";
    incidental.definition.unqualified_name = "SetMarginSensitiveN";
    incidental.definition.documentation =
        "Sensitive margins send MarginClick / MarginRightClick; insensitive "
        "ones select lines (or a wrap sub-line when "
        "MarginOption::SubLineSelect is set).";
    incidental.evidence.lexical.documentation = 9.89;

    const auto desired_score = scalps::score_definition(query, desired);
    const auto incidental_score = scalps::score_definition(query, incidental);
    expect(desired_score.total() > incidental_score.total(),
           "incidental documentation cannot outweigh the stronger name");
}

void test_complete_definition_score() {
    const auto query = scalps::analyze_query("set wrap mode");
    scalps::SearchCandidate candidate;
    candidate.definition.qualified_name = "Editor::SetWrapMode";
    candidate.definition.unqualified_name = "SetWrapMode";
    candidate.definition.identifier_tokens = {"editor", "set", "wrap", "mode"};
    candidate.evidence.identifier_token_matches = 3;
    candidate.definition.documentation = "set wrap mode";
    candidate.definition.body = "set wrap mode";
    candidate.evidence.lexical.documentation = 0.5;
    candidate.evidence.lexical.body = 2.0;

    const auto score = scalps::score_definition(query, candidate);
    expect_near(score.structural.total(), 31.0,
                "the complete score preserves structural contributions");
    expect_near(score.lexical.documentation, 4.0 / 3.0,
                "the complete score preserves documentation contribution");
    expect_near(score.lexical.body, 1.0 / 3.0,
                "the complete score preserves body contribution");
    expect_near(score.total(), 98.0 / 3.0,
                "the complete total combines structural and lexical scores");
}

void test_ranking_configuration_version() {
    const scalps::ScoreConfiguration configuration;
    expect(configuration.version ==
               scalps::current_ranking_configuration_version,
           "the score configuration carries the current version");
    expect(configuration.version == 4,
           "bounded lexical scoring changes the ranking configuration");
}

} // namespace

int main() {
    test_each_field_uses_its_weight();
    test_absent_and_isolated_fields();
    test_weight_priorities();
    test_distinct_query_coverage_scales_each_field();
    test_lexical_strength_is_bounded();
    test_documentation_cannot_overwhelm_structural_name();
    test_complete_definition_score();
    test_ranking_configuration_version();
}
