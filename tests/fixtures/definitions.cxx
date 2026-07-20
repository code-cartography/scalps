#include <vector>

#include "definitions.hxx"

namespace fixture {

auto compilerGeneratedCallback = +[] { return 1; };

Editor::Editor(int mode) : wrap_mode_(mode) {}

Editor::~Editor() = default;

/// Set the line wrapping mode.
void Editor::setWrapMode(int mode) { wrap_mode_ = mode; }

/** Set the line wrapping indentation mode. */
void Editor::setWrapIndentMode(int mode) { wrap_mode_ = mode + 1; }

void Editor::setWrapVisualFlags(int flags) { wrap_mode_ = flags; }

void Editor::search(std::string_view text) { search(text, false); }

void Editor::search(std::string_view, bool match_case) {
    wrap_mode_ = match_case ? 1 : 0;
}

Editor::operator int() const { return wrap_mode_; }

int Editor::operator()(int adjustment) const { return wrap_mode_ + adjustment; }

template <> int specialized<int>(int value) { return value + 1; }

template <> int TemplateWorker<int>::calculate(int value) const {
    return value + 2;
}

template class TemplateWorker<short>;

void instantiateTemplateMembers() {
    TemplateWorker<long> project_worker;
    (void)project_worker.calculate(1);
    TemplateWorker<int> specialized_worker;
    (void)specialized_worker.calculate(1);
    std::vector<int> standard_values{1};
    (void)standard_values.size();
}

void resetEditor(Editor &editor) {
    struct LocalWorker {
        int calculate() const { return 1; }
    };

    editor.setWrapMode(0);
    (void)identity(1);
    LocalWorker worker;
    (void)worker.calculate();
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

#define FIXTURE_INT int
#define FIXTURE_BODY                                                           \
    {                                                                          \
        return 4;                                                              \
    }
FIXTURE_INT normalMacroBoundaries() FIXTURE_BODY;

#define ADD_ONE(value) ((value) + 1)
int normalMacroExpression(int value) { return ADD_ONE(value); }

#define CATCH_STYLE_TEST_CASE(label)                                           \
    [[maybe_unused]] static void catchStyleTest();                             \
    static void catchStyleTest()
CATCH_STYLE_TEST_CASE("generated test") { (void)0; }

} // namespace fixture
