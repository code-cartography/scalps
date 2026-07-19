#include "scalps/text_analysis.hxx"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace scalps {
namespace {

bool is_ascii_lower(char character) {
    return character >= 'a' && character <= 'z';
}

bool is_ascii_upper(char character) {
    return character >= 'A' && character <= 'Z';
}

bool is_ascii_letter(char character) {
    return is_ascii_lower(character) || is_ascii_upper(character);
}

bool is_ascii_digit(char character) {
    return character >= '0' && character <= '9';
}

bool is_identifier_character(char character) {
    return is_ascii_letter(character) || is_ascii_digit(character) ||
           character == '_';
}

char ascii_lower(char character) {
    if (is_ascii_upper(character)) {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

std::string normalize(std::string token) {
    // This intentionally small table is shared by indexed identifiers and
    // queries. Additions should be justified by concrete search cases.
    if (token == "wrapping") {
        return "wrap";
    }
    if (token == "find") {
        return "search";
    }
    return token;
}

void append_normalized(std::vector<std::string> &tokens,
                       std::string_view token) {
    if (token.empty()) {
        return;
    }

    std::string lowered;
    lowered.reserve(token.size());
    for (const char character : token) {
        lowered.push_back(ascii_lower(character));
    }
    tokens.push_back(normalize(std::move(lowered)));
}

bool starts_new_identifier_token(std::string_view piece, std::size_t index) {
    if (index == 0) {
        return false;
    }

    const char previous = piece[index - 1];
    const char current = piece[index];
    const bool previous_is_digit = is_ascii_digit(previous);
    const bool current_is_digit = is_ascii_digit(current);
    if (previous_is_digit != current_is_digit) {
        return true;
    }

    if (is_ascii_lower(previous) && is_ascii_upper(current)) {
        return true;
    }

    return is_ascii_upper(previous) && is_ascii_upper(current) &&
           index + 1 < piece.size() && is_ascii_lower(piece[index + 1]);
}

void append_identifier_piece(std::vector<std::string> &tokens,
                             std::string_view piece) {
    const auto first_piece_token = tokens.size();
    std::size_t token_begin = 0;
    for (std::size_t index = 0; index <= piece.size(); ++index) {
        const bool at_end = index == piece.size();
        const bool at_underscore = !at_end && piece[index] == '_';
        const bool at_boundary = !at_end && !at_underscore &&
                                 starts_new_identifier_token(piece, index);
        if (!at_end && !at_underscore && !at_boundary) {
            continue;
        }

        append_normalized(tokens,
                          piece.substr(token_begin, index - token_begin));
        token_begin = index + (at_underscore ? 1 : 0);
    }

    for (std::size_t index = first_piece_token; index + 1 < tokens.size();
         ++index) {
        if (tokens[index] == "auto" && tokens[index + 1] == "c") {
            tokens[index] = "autocomplete";
            tokens.erase(tokens.begin() +
                         static_cast<std::ptrdiff_t>(index + 1));
        }
    }
}

constexpr std::string_view symbolic_operators[]{
    "delete[]", "new[]", "<=>", "<<=", ">>=", "->*", "()", "[]",   "->", "++",
    "--",       "<<",    ">>",  "<=",  ">=",  "==",  "!=", "&&",   "||", "+=",
    "-=",       "*=",    "/=",  "%=",  "^=",  "&=",  "|=", "\"\"",
};

bool is_single_character_operator(char character) {
    constexpr std::string_view operators = "+-*/%<>=!&|^~,";
    return operators.find(character) != std::string_view::npos;
}

bool operator_spelling_matches(std::string_view text, std::size_t position,
                               std::string_view spelling) {
    if (text.size() - position < spelling.size()) {
        return false;
    }

    for (std::size_t index = 0; index < spelling.size(); ++index) {
        const char expected = spelling[index];
        const char actual = text[position + index];
        if (is_ascii_letter(expected)) {
            if (ascii_lower(actual) != expected) {
                return false;
            }
        } else if (actual != expected) {
            return false;
        }
    }
    return true;
}

std::string_view symbolic_operator_at(std::string_view text,
                                      std::size_t position) {
    std::string_view longest_match;
    for (const auto spelling : symbolic_operators) {
        if (spelling.size() > longest_match.size() &&
            operator_spelling_matches(text, position, spelling)) {
            longest_match = spelling;
        }
    }

    if (!longest_match.empty()) {
        return longest_match;
    }
    if (position < text.size() &&
        is_single_character_operator(text[position])) {
        return text.substr(position, 1);
    }
    return {};
}

bool last_token_is_operator(const std::vector<std::string> &tokens) {
    return !tokens.empty() && tokens.back() == "operator";
}

void analyze_text(std::string_view text, std::vector<std::string> &tokens) {
    std::size_t position = 0;
    while (position < text.size()) {
        // Check this before ordinary identifier text because the array forms
        // of operator new and operator delete begin with letters.
        if (last_token_is_operator(tokens)) {
            const auto spelling = symbolic_operator_at(text, position);
            if (!spelling.empty()) {
                tokens.emplace_back(spelling);
                position += spelling.size();
                continue;
            }
        }

        if (is_identifier_character(text[position])) {
            const std::size_t begin = position;
            while (position < text.size() &&
                   is_identifier_character(text[position])) {
                ++position;
            }
            append_identifier_piece(tokens,
                                    text.substr(begin, position - begin));
            continue;
        }

        ++position;
    }
}

OperationForm classify_operation_token(std::string_view token) {
    if (token == "set") {
        return OperationForm::set;
    }
    if (token == "get") {
        return OperationForm::get;
    }
    if (token == "is") {
        return OperationForm::is;
    }
    if (token == "add") {
        return OperationForm::add;
    }
    if (token == "delete") {
        return OperationForm::delete_;
    }
    if (token == "show") {
        return OperationForm::show;
    }
    if (token == "hide") {
        return OperationForm::hide;
    }
    return OperationForm::none;
}

OperationForm classify_leading_operation(
    const std::vector<std::string> &tokens) {
    return tokens.empty() ? OperationForm::none
                          : classify_operation_token(tokens.front());
}

} // namespace

std::vector<std::string> analyze_identifier(std::string_view identifier) {
    std::vector<std::string> tokens;
    analyze_text(identifier, tokens);
    return tokens;
}

QueryAnalysis analyze_query(std::string_view query) {
    QueryAnalysis analysis;
    analysis.original_query = std::string(query);
    analyze_text(query, analysis.normalized_tokens);
    analysis.operation_form =
        classify_leading_operation(analysis.normalized_tokens);
    return analysis;
}

OperationForm analyze_identifier_operation(std::string_view identifier) {
    const auto tokens = analyze_identifier(identifier);
    for (const auto &token : tokens) {
        const auto operation = classify_operation_token(token);
        if (operation != OperationForm::none) {
            return operation;
        }
    }
    return OperationForm::none;
}

} // namespace scalps
