#include "definitions.hxx"

#define DEFINE_LOCAL_MACRO(name)                                               \
    int name() { return 0; }
DEFINE_LOCAL_MACRO(discardedMacroDefinition)

int malformedDefinition( {
