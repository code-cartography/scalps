#pragma once

#include "scalps/definition.hxx"

#include <cstddef>

namespace scalps {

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

} // namespace scalps
