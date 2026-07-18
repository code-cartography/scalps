#pragma once

#include <string_view>

namespace fixture {

class Editor {
public:
    void setWrapMode(int mode);
    void setWrapIndentMode(int mode);
    void setWrapVisualFlags(int flags);

    void search(std::string_view text);
    void search(std::string_view text, bool match_case);

    int wrapMode() const { return wrap_mode_; }

private:
    int wrap_mode_ = 0;
};

void resetEditor(Editor &editor);

} // namespace fixture
