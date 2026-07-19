#pragma once

#include <string_view>
#include <vector>

namespace fixture {

template <typename T> T identity(T value) { return value; }

template <typename T> T specialized(T value);

template <typename T> class TemplateWorker {
public:
    T calculate(T value) const { return value + T{1}; }
};

template <> int TemplateWorker<int>::calculate(int value) const;

class Editor {
public:
    explicit Editor(int mode);
    Editor(const Editor &) = delete;
    ~Editor();

    void setWrapMode(int mode);
    void setWrapIndentMode(int mode);
    void setWrapVisualFlags(int flags);

    void search(std::string_view text);
    void search(std::string_view text, bool match_case);

    int wrapMode() const { return wrap_mode_; }
    explicit operator int() const;
    int operator()(int adjustment) const;

    template <typename T> T adjust(T value) const { return value + wrap_mode_; }

private:
    int wrap_mode_ = 0;
};

void resetEditor(Editor &editor);
void instantiateTemplateMembers();
void declarationOnly();
int overloaded(int value);
int overloaded(int value, int adjustment);

#define DEFINE_HEADER_MACRO_FUNCTION(name)                                     \
    inline int name() { return 0; }
DEFINE_HEADER_MACRO_FUNCTION(headerGeneratedByMacro)

} // namespace fixture
