#include "scalps/search.hxx"

namespace scalps {

double LexicalMatchValues::total() const {
    return names + documentation + signature + direct_calls +
           referenced_fields + referenced_types + body + path;
}

} // namespace scalps
