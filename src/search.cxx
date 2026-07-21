#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <optional>
#include <cstddef>
#include <vector>

#include "scalps/search.hxx"
#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"

namespace scalps {
namespace {

bool is_proper_token_prefix(const std::vector<std::string> &prefix,
                            const std::vector<std::string> &tokens) {
    return !prefix.empty() && prefix.size() < tokens.size() &&
           std::equal(prefix.begin(), prefix.end(), tokens.begin());
}

std::size_t multiset_matches(const std::vector<std::string> &query,
                             const std::vector<std::string> &name) {
    std::map<std::string, std::size_t> available;
    for (const auto &token : name) {
        ++available[token];
    }

    std::size_t matches = 0;
    for (const auto &token : query) {
        auto found = available.find(token);
        if (found != available.end() && found->second > 0) {
            ++matches;
            --found->second;
        }
    }
    return matches;
}

std::size_t ordered_matches(const std::vector<std::string> &query,
                            const std::vector<std::string> &name) {
    std::vector<std::size_t> previous(name.size() + 1);
    std::vector<std::size_t> current(name.size() + 1);
    for (const auto &query_token : query) {
        for (std::size_t index = 0; index < name.size(); ++index) {
            current[index + 1] =
                query_token == name[index]
                    ? previous[index] + 1
                    : std::max(current[index], previous[index + 1]);
        }
        std::swap(previous, current);
        std::fill(current.begin(), current.end(), 0);
    }
    return previous.back();
}

std::vector<std::string> qualifier_tokens(const DefinitionRecord &definition) {
    const auto separator = definition.qualified_name.rfind("::");
    if (separator == std::string::npos) {
        return {};
    }
    return analyze_identifier(
        std::string_view(definition.qualified_name).substr(0, separator));
}

bool is_fts_token_character(char character) {
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9');
}

char ascii_lower(char character) {
    return character >= 'A' && character <= 'Z'
               ? static_cast<char>(character - 'A' + 'a')
               : character;
}

void append_fts_tokens(std::set<std::string> &tokens, std::string_view text) {
    std::string token;
    for (std::size_t position = 0; position <= text.size(); ++position) {
        if (position < text.size() && is_fts_token_character(text[position])) {
            token.push_back(ascii_lower(text[position]));
            continue;
        }
        if (!token.empty()) {
            tokens.insert(std::move(token));
            token.clear();
        }
    }
}

void append_fts_tokens(std::set<std::string> &tokens,
                       const std::vector<std::string> &values) {
    for (const auto &value : values) {
        append_fts_tokens(tokens, value);
    }
}

double distinct_query_coverage(const QueryAnalysis &query,
                               const std::set<std::string> &field_tokens) {
    const std::set<std::string> query_tokens(query.normalized_tokens.begin(),
                                             query.normalized_tokens.end());
    if (query_tokens.empty()) {
        return 0.0;
    }

    const auto matches =
        std::count_if(query_tokens.begin(), query_tokens.end(),
                      [&field_tokens](const auto &token) {
                          return field_tokens.find(token) != field_tokens.end();
                      });
    return static_cast<double>(matches) /
           static_cast<double>(query_tokens.size());
}

double field_coverage(const QueryAnalysis &query, std::string_view text) {
    std::set<std::string> tokens;
    append_fts_tokens(tokens, text);
    return distinct_query_coverage(query, tokens);
}

double field_coverage(const QueryAnalysis &query,
                      const std::vector<std::string> &values) {
    std::set<std::string> tokens;
    append_fts_tokens(tokens, values);
    return distinct_query_coverage(query, tokens);
}

double bounded_lexical_strength(double strength) {
    return strength > 0.0 ? strength / (1.0 + strength) : 0.0;
}

} // namespace

double LexicalMatchValues::total() const {
    return names + documentation + signature + direct_calls +
           referenced_fields + referenced_types + body + path;
}

double StructuralNameScore::total() const {
    return exact_qualified_name + exact_unqualified_name + name_prefix +
           identifier_coverage + qualifier_coverage +
           ordered_identifier_coverage + unsupported_identifier_tokens +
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
        multiset_matches(query.normalized_tokens, unqualified_tokens);
    if (!query.normalized_tokens.empty()) {
        score.identifier_coverage =
            configuration.identifier_coverage_weight *
            static_cast<double>(matches) /
            static_cast<double>(query.normalized_tokens.size());
        score.qualifier_coverage =
            configuration.qualifier_coverage_weight *
            static_cast<double>(
                multiset_matches(query.normalized_tokens,
                                 qualifier_tokens(candidate.definition))) /
            static_cast<double>(query.normalized_tokens.size());
        score.ordered_identifier_coverage =
            configuration.ordered_identifier_coverage_weight *
            static_cast<double>(
                ordered_matches(query.normalized_tokens, unqualified_tokens)) /
            static_cast<double>(query.normalized_tokens.size());
    }

    const auto unsupported = unqualified_tokens.size() > matches
                                 ? unqualified_tokens.size() - matches
                                 : 0;
    score.unsupported_identifier_tokens =
        -configuration.unsupported_identifier_token_penalty *
        static_cast<double>(unsupported);

    const auto symbol_operation =
        analyze_identifier_operation(candidate.definition.unqualified_name);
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
    const QueryAnalysis &query, const SearchCandidate &candidate,
    const ScoreConfiguration &configuration) {
    const auto &match = candidate.evidence.lexical;
    const auto &definition = candidate.definition;
    LexicalFieldScore score;
    score.names =
        bounded_lexical_strength(match.names) *
        configuration.lexical_names_weight *
        field_coverage(query,
                       std::vector<std::string>{definition.qualified_name,
                                                definition.unqualified_name});
    score.documentation = bounded_lexical_strength(match.documentation) *
                          configuration.lexical_documentation_weight *
                          field_coverage(query, definition.documentation);
    score.signature = bounded_lexical_strength(match.signature) *
                      configuration.lexical_signature_weight *
                      field_coverage(query, definition.signature);
    score.direct_calls = bounded_lexical_strength(match.direct_calls) *
                         configuration.lexical_direct_calls_weight *
                         field_coverage(query, definition.direct_calls);
    score.referenced_fields =
        bounded_lexical_strength(match.referenced_fields) *
        configuration.lexical_referenced_fields_weight *
        field_coverage(query, definition.referenced_fields);
    score.referenced_types = bounded_lexical_strength(match.referenced_types) *
                             configuration.lexical_referenced_types_weight *
                             field_coverage(query, definition.referenced_types);
    score.body = bounded_lexical_strength(match.body) *
                 configuration.lexical_body_weight *
                 field_coverage(query, definition.body);
    score.path = bounded_lexical_strength(match.path) *
                 configuration.lexical_path_weight *
                 field_coverage(query, definition.source_range.file);
    return score;
}

DefinitionScore score_definition(const QueryAnalysis &query,
                                 const SearchCandidate &candidate,
                                 const ScoreConfiguration &configuration) {
    return {
        score_structural_name(query, candidate, configuration),
        score_lexical_fields(query, candidate, configuration),
    };
}

std::vector<SearchResult> search_definitions(const DefinitionStorage &storage,
                                             std::string_view query,
                                             std::size_t display_limit) {
    const auto analysis = analyze_query(query);
    if (analysis.normalized_tokens.empty()) {
        throw SearchError("search query has no searchable tokens");
    }

    const auto identity = storage.index_identity();
    if (!identity) {
        throw SearchError("index is incomplete: identity metadata is missing");
    }
    if (identity->extractor_version != current_extractor_version) {
        throw SearchError("index extractor version is incompatible: found " +
                          std::to_string(identity->extractor_version) +
                          ", expected " +
                          std::to_string(current_extractor_version));
    }
    if (identity->ranking_configuration_version !=
        current_ranking_configuration_version) {
        throw SearchError(
            "index ranking configuration version is incompatible: found " +
            std::to_string(identity->ranking_configuration_version) +
            ", expected " +
            std::to_string(current_ranking_configuration_version));
    }

    if (display_limit == 0) {
        return {};
    }

    const auto candidate_limit =
        std::max(display_limit, default_search_candidate_limit);
    auto candidates = storage.candidates(analysis, candidate_limit);
    std::vector<SearchResult> results;
    results.reserve(candidates.size());
    for (auto &candidate : candidates) {
        auto score = score_definition(analysis, candidate);
        results.push_back({std::move(candidate.definition), std::move(score)});
    }

    std::sort(results.begin(), results.end(),
              [](const SearchResult &left, const SearchResult &right) {
                  if (left.score.total() != right.score.total()) {
                      return left.score.total() > right.score.total();
                  }
                  return left.definition.identity() <
                         right.definition.identity();
              });
    if (results.size() > display_limit) {
        results.resize(display_limit);
    }
    return results;
}

} // namespace scalps
