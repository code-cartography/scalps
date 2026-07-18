#include "definitions.hxx"

int useInlineDefinitions(fixture::Editor &editor) {
    return editor.wrapMode() + fixture::identity(2) + editor.adjust(3);
}
