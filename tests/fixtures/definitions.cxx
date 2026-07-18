#include "definitions.hxx"

namespace fixture {

Editor::Editor(int mode) : wrap_mode_(mode) {}

Editor::~Editor() = default;

/// Set the line wrapping mode.
void Editor::setWrapMode(int mode) {
    wrap_mode_ = mode;
}

void Editor::setWrapIndentMode(int mode) { wrap_mode_ = mode + 1; }

void Editor::setWrapVisualFlags(int flags) { wrap_mode_ = flags; }

void Editor::search(std::string_view text) { search(text, false); }

void Editor::search(std::string_view, bool match_case) {
    wrap_mode_ = match_case ? 1 : 0;
}

Editor::operator int() const { return wrap_mode_; }

int Editor::operator()(int adjustment) const { return wrap_mode_ + adjustment; }

void resetEditor(Editor &editor) {
    editor.setWrapMode(0);
    (void)identity(1);
    auto deferred = [&editor] { editor.search("later"); };
    (void)deferred;
}

int overloaded(int value) { return value; }

int overloaded(int value, int adjustment) {
    return overloaded(value) + adjustment;
}

#define DEFINE_MACRO_FUNCTION(name)                                            \
    int name() { return 0; }
DEFINE_MACRO_FUNCTION(generatedByMacro)

} // namespace fixture
