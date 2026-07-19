#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace scalps {

// A common operation indicated by the first normalized token. Keeping this
// deliberately small avoids turning text analysis into a synonym system.
enum class OperationForm {
    none,
    set,
    get,
    is,
    add,
    delete_,
    show,
    hide,
};

// The original query is retained for display and diagnostics. Normalized
// tokens remain in input order and retain repetitions.
struct QueryAnalysis {
    std::string original_query;
    std::vector<std::string> normalized_tokens;
    OperationForm operation_form = OperationForm::none;
};

// Split a C++ identifier or qualified name into normalized tokens. Analysis is
// ASCII-only and locale-independent. Non-ASCII bytes delimit tokens. Symbolic
// overloaded-operator spellings are retained as individual tokens.
std::vector<std::string> analyze_identifier(std::string_view identifier);

// Tokenize ordinary words and identifier-shaped text with the same splitting
// and normalization rules used by analyze_identifier(). Unsupported
// punctuation delimits tokens, except after the word "operator", where a
// recognized C++ overloaded-operator spelling is retained.
QueryAnalysis analyze_query(std::string_view query);

// Return the first operation token anywhere in an identifier. This lets a
// compound symbol such as AutoCShow express the same operation as query
// "show" without changing how ordinary query phrases are classified.
OperationForm analyze_identifier_operation(std::string_view identifier);

} // namespace scalps
