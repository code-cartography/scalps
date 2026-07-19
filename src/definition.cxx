#include "scalps/definition.hxx"

#include <algorithm>
#include <stdexcept>

namespace scalps {
namespace {

void sort_and_remove_duplicates(std::vector<std::string> &names) {
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
}

} // namespace

std::string_view definition_kind_name(DefinitionKind kind) {
    switch (kind) {
    case DefinitionKind::function:
        return "function";
    case DefinitionKind::method:
        return "method";
    case DefinitionKind::constructor:
        return "constructor";
    case DefinitionKind::destructor:
        return "destructor";
    case DefinitionKind::conversion_function:
        return "conversion_function";
    }
    throw std::invalid_argument("unknown definition kind");
}

void DefinitionRecord::normalize_relationships() {
    sort_and_remove_duplicates(direct_calls);
    sort_and_remove_duplicates(referenced_fields);
    sort_and_remove_duplicates(referenced_types);
}

} // namespace scalps
