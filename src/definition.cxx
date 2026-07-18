#include "scalps/definition.hxx"

#include <algorithm>

namespace scalps {
namespace {

void sort_and_remove_duplicates(std::vector<std::string> &names) {
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
}

} // namespace

void DefinitionRecord::normalize_relationships() {
    sort_and_remove_duplicates(direct_calls);
    sort_and_remove_duplicates(referenced_fields);
    sort_and_remove_duplicates(referenced_types);
}

} // namespace scalps
