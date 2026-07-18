#include "definitions.hxx"

namespace fixture {

void Editor::setWrapMode(int mode) {
    wrap_mode_ = mode;
}

void Editor::setWrapIndentMode(int mode) {
    wrap_mode_ = mode + 1;
}

void Editor::setWrapVisualFlags(int flags) {
    wrap_mode_ = flags;
}

void Editor::search(std::string_view text) {
    search(text, false);
}

void Editor::search(std::string_view, bool match_case) {
    wrap_mode_ = match_case ? 1 : 0;
}

void resetEditor(Editor &editor) {
    editor.setWrapMode(0);
}

} // namespace fixture
