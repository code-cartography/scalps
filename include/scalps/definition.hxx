#pragma once

#include <cstddef>
#include <string>
#include <tuple>
#include <vector>

namespace scalps {

// The declaration category written at the definition site. Function templates
// use the category of their templated declaration.
enum class DefinitionKind {
    function,
    method,
    constructor,
    destructor,
    conversion_function,
};

// A position in a file as it was spelled, before macro expansion. Lines and
// columns are one-based for display; byte_offset is zero-based for slicing the
// file contents. Columns and offsets count bytes, not Unicode characters.
struct SourcePosition {
    std::size_t line = 0;
    std::size_t column = 0;
    std::size_t byte_offset = 0;

    friend bool operator==(const SourcePosition &left,
                           const SourcePosition &right) {
        return std::tie(left.line, left.column, left.byte_offset) ==
               std::tie(right.line, right.column, right.byte_offset);
    }
};

// A half-open [begin, end) range in one normalized, project-relative spelled
// source file. The end position is immediately after the definition's final
// token, so byte_offset can be used directly with string::substr.
struct SourceRange {
    std::string file;
    SourcePosition begin;
    SourcePosition end;

    friend bool operator==(const SourceRange &left, const SourceRange &right) {
        return std::tie(left.file, left.begin, left.end) ==
               std::tie(right.file, right.begin, right.end);
    }
};

// Stable identity for merging the same written definition seen through more
// than one translation unit. A path uses forward slashes and has no '.' or '..'
// components. The USR identifies the declaration; file and begin_byte_offset
// distinguish written definition sites.
struct DefinitionIdentity {
    std::string usr;
    std::string file;
    std::size_t begin_byte_offset = 0;

    friend bool operator==(const DefinitionIdentity &left,
                           const DefinitionIdentity &right) {
        return std::tie(left.usr, left.file, left.begin_byte_offset) ==
               std::tie(right.usr, right.file, right.begin_byte_offset);
    }

    friend bool operator<(const DefinitionIdentity &left,
                          const DefinitionIdentity &right) {
        return std::tie(left.usr, left.file, left.begin_byte_offset) <
               std::tie(right.usr, right.file, right.begin_byte_offset);
    }
};

// All text is copied from the written definition or resolved by Clang.
// Signature includes any written template parameter lists and ends before the
// function body. The relationship lists contain qualified names, sorted
// bytewise with duplicates removed. Keeping evidence in separate fields lets
// the ranker weight it later.
struct DefinitionRecord {
    std::string usr;
    DefinitionKind kind = DefinitionKind::function;
    std::string qualified_name;
    std::string unqualified_name;
    std::vector<std::string> identifier_tokens;
    std::string signature;
    std::string documentation;
    SourceRange source_range;
    std::string body;
    std::vector<std::string> direct_calls;
    std::vector<std::string> referenced_fields;
    std::vector<std::string> referenced_types;

    void normalize_relationships();

    DefinitionIdentity identity() const {
        return {usr, source_range.file, source_range.begin.byte_offset};
    }
};

} // namespace scalps
