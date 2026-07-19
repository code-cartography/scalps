#include "scalps/search.hxx"

#include <algorithm>

namespace scalps {
namespace {

bool is_proper_token_prefix(const std::vector<std::string> &prefix,
                            const std::vector<std::string> &tokens) {
    return !prefix.empty() && prefix.size() < tokens.size() &&
           std::equal(prefix.begin(), prefix.end(), tokens.begin());
}

} // namespace

double LexicalMatchValues::total() const {
    return names + documentation + signature + direct_calls +
           referenced_fields + referenced_types + body + path;
}

double StructuralNameScore::total() const {
    return exact_qualified_name + exact_unqualified_name + name_prefix +
           identifier_coverage + unsupported_identifier_tokens +
           operation_agreement + operation_disagreement;
}

double LexicalFieldScore::total() const {
    return names + documentation + signature + direct_calls +
           referenced_fields + referenced_types + body + path;
}

double DefinitionScore::total() const {
    return structural.total() + lexical.total();
}

StructuralNameScore score_structural_name(
    const QueryAnalysis &query, const SearchCandidate &candidate,
    const ScoreConfiguration &configuration) {
    StructuralNameScore score;
    if (candidate.evidence.exact_qualified_name) {
        score.exact_qualified_name = configuration.exact_qualified_name_weight;
    } else if (candidate.evidence.exact_unqualified_name) {
        score.exact_unqualified_name =
            configuration.exact_unqualified_name_weight;
    }

    const auto unqualified_tokens =
        analyze_identifier(candidate.definition.unqualified_name);
    if (is_proper_token_prefix(query.normalized_tokens, unqualified_tokens)) {
        score.name_prefix = configuration.name_prefix_weight;
    }

    const auto matches =
        std::min({candidate.evidence.identifier_token_matches,
                  query.normalized_tokens.size(),
                  candidate.definition.identifier_tokens.size()});
    if (!query.normalized_tokens.empty()) {
        score.identifier_coverage =
            configuration.identifier_coverage_weight *
            static_cast<double>(matches) /
            static_cast<double>(query.normalized_tokens.size());
    }

    const auto unsupported =
        candidate.definition.identifier_tokens.size() > matches
            ? candidate.definition.identifier_tokens.size() - matches
            : 0;
    score.unsupported_identifier_tokens =
        -configuration.unsupported_identifier_token_penalty *
        static_cast<double>(unsupported);

    const auto symbol_operation =
        analyze_query(candidate.definition.unqualified_name).operation_form;
    if (query.operation_form != OperationForm::none &&
        symbol_operation != OperationForm::none) {
        if (query.operation_form == symbol_operation) {
            score.operation_agreement =
                configuration.operation_agreement_weight;
        } else {
            score.operation_disagreement =
                -configuration.operation_disagreement_penalty;
        }
    }
    return score;
}

LexicalFieldScore score_lexical_fields(
    const SearchCandidate &candidate, const ScoreConfiguration &configuration) {
    const auto &match = candidate.evidence.lexical;
    LexicalFieldScore score;
    score.names = match.names * configuration.lexical_names_weight;
    score.documentation =
        match.documentation * configuration.lexical_documentation_weight;
    score.signature = match.signature * configuration.lexical_signature_weight;
    score.direct_calls =
        match.direct_calls * configuration.lexical_direct_calls_weight;
    score.referenced_fields = match.referenced_fields *
                              configuration.lexical_referenced_fields_weight;
    score.referenced_types =
        match.referenced_types * configuration.lexical_referenced_types_weight;
    score.body = match.body * configuration.lexical_body_weight;
    score.path = match.path * configuration.lexical_path_weight;
    return score;
}

DefinitionScore score_definition(const QueryAnalysis &query,
                                 const SearchCandidate &candidate,
                                 const ScoreConfiguration &configuration) {
    return {
        score_structural_name(query, candidate, configuration),
        score_lexical_fields(candidate, configuration),
    };
}

} // namespace scalps
