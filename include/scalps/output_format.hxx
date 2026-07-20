#pragma once

#include "scalps/search.hxx"
#include "scalps/storage.hxx"

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scalps {

inline constexpr int current_search_output_schema_version = 1;

class OutputFormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Return one compact version 1 JSON search document followed by one newline.
// Throws OutputFormatError when a score is not finite.
std::string serialize_search_response_json(
    std::string_view query, const IndexIdentity &index,
    const std::vector<SearchResult> &results);

} // namespace scalps
