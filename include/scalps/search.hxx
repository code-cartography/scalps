#pragma once

#include "scalps/definition.hxx"
#include "scalps/text_analysis.hxx"

#include <cstddef>

namespace scalps {

inline constexpr int current_ranking_configuration_version = 1;

// Weights for structural name evidence. Penalty weights are positive
// magnitudes; the score record stores their contributions as negative values.
struct ScoreConfiguration {
    int version = current_ranking_configuration_version;
    double exact_qualified_name_weight = 12.0;
    double exact_unqualified_name_weight = 10.0;
    double name_prefix_weight = 4.0;
    double identifier_coverage_weight = 8.0;
    double unsupported_identifier_token_penalty = 1.0;
    double operation_agreement_weight = 3.0;
    double operation_disagreement_penalty = 3.0;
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
    double unsupported_identifier_tokens = 0.0;
    double operation_agreement = 0.0;
    double operation_disagreement = 0.0;

    double total() const;
};

// Scores only structural name evidence. Lexical field strengths remain
// untouched for the later weighted-lexical-ranking stage.
StructuralNameScore score_structural_name(
    const QueryAnalysis &query,
    const SearchCandidate &candidate,
    const ScoreConfiguration &configuration = {});

} // namespace scalps
