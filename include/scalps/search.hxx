#pragma once

#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "scalps/definition.hxx"

namespace scalps {

class DefinitionStorage;
struct QueryAnalysis;

inline constexpr int current_ranking_configuration_version = 4;
inline constexpr std::size_t default_search_candidate_limit = 100;

// Weights for structural and lexical evidence. Penalty weights are positive
// magnitudes; the score record stores their contributions as negative values.
struct ScoreConfiguration {
    int version = current_ranking_configuration_version;
    double exact_qualified_name_weight = 12.0;
    double exact_unqualified_name_weight = 10.0;
    double name_prefix_weight = 4.0;
    double identifier_coverage_weight = 20.0;
    double qualifier_coverage_weight = 1.0;
    double ordered_identifier_coverage_weight = 2.0;
    double unsupported_identifier_token_penalty = 2.0;
    double operation_agreement_weight = 9.0;
    double operation_disagreement_penalty = 12.0;
    // Lexical weights are upper bounds after BM25 strength is saturated and
    // query coverage is applied. Names, documentation, and signatures are the
    // strongest tiers. Resolved relationships are supporting evidence; bodies
    // and paths are incidental.
    double lexical_names_weight = 6.0;
    double lexical_documentation_weight = 4.0;
    double lexical_signature_weight = 3.0;
    double lexical_direct_calls_weight = 2.0;
    double lexical_referenced_fields_weight = 2.0;
    double lexical_referenced_types_weight = 2.0;
    double lexical_body_weight = 0.5;
    double lexical_path_weight = 0.25;
};

// Positive FTS5 BM25 strengths for each stored lexical field. SQLite returns
// better BM25 matches as more-negative values, so retrieval negates them here
// before the ranker assigns field weights.
struct LexicalMatchValues {
    double names = 0.0;
    double documentation = 0.0;
    double signature = 0.0;
    double direct_calls = 0.0;
    double referenced_fields = 0.0;
    double referenced_types = 0.0;
    double body = 0.0;
    double path = 0.0;

    double total() const;
};

// Evidence that caused a definition to enter the candidate pool. Identifier
// matches count the multiset intersection of query and definition tokens, so
// repeated query tokens cannot claim more occurrences than the name contains.
struct CandidateEvidence {
    bool exact_qualified_name = false;
    bool exact_unqualified_name = false;
    std::size_t identifier_token_matches = 0;
    LexicalMatchValues lexical;
};

struct SearchCandidate {
    DefinitionRecord definition;
    CandidateEvidence evidence;
};

// Every structural contribution remains available for result explanations.
// Penalty fields are zero or negative.
struct StructuralNameScore {
    double exact_qualified_name = 0.0;
    double exact_unqualified_name = 0.0;
    double name_prefix = 0.0;
    double identifier_coverage = 0.0;
    double qualifier_coverage = 0.0;
    double ordered_identifier_coverage = 0.0;
    double unsupported_identifier_tokens = 0.0;
    double operation_agreement = 0.0;
    double operation_disagreement = 0.0;

    double total() const;
};

// Every weighted FTS5 field remains separate for result explanations.
struct LexicalFieldScore {
    double names = 0.0;
    double documentation = 0.0;
    double signature = 0.0;
    double direct_calls = 0.0;
    double referenced_fields = 0.0;
    double referenced_types = 0.0;
    double body = 0.0;
    double path = 0.0;

    double total() const;
};

// Complete score for one analyzed query and candidate. Search orchestration
// and result ordering remain separate from scoring.
struct DefinitionScore {
    StructuralNameScore structural;
    LexicalFieldScore lexical;

    double total() const;
};

// One final result after candidate retrieval and weighted ranking. Keeping the
// complete score record makes every contribution available to callers.
struct SearchResult {
    DefinitionRecord definition;
    DefinitionScore score;
};

class SearchError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

StructuralNameScore score_structural_name(
    const QueryAnalysis &query, const SearchCandidate &candidate,
    const ScoreConfiguration &configuration = {});

LexicalFieldScore score_lexical_fields(
    const QueryAnalysis &query, const SearchCandidate &candidate,
    const ScoreConfiguration &configuration = {});

DefinitionScore score_definition(const QueryAnalysis &query,
                                 const SearchCandidate &candidate,
                                 const ScoreConfiguration &configuration = {});

// Analyze, retrieve, score, and rank definitions from one complete index.
// Candidate retrieval considers at least default_search_candidate_limit
// definitions, or display_limit when it is larger, before the display limit is
// applied. Equal totals are ordered by stable DefinitionIdentity.
std::vector<SearchResult> search_definitions(const DefinitionStorage &storage,
                                             std::string_view query,
                                             std::size_t display_limit);

} // namespace scalps
