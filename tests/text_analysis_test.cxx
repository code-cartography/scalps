#include "scalps/text_analysis.hxx"

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "text analysis test failed: " << message << '\n';
        std::exit(1);
    }
}

void expect_tokens(std::string_view input, std::vector<std::string> expected,
                   std::string_view message) {
    expect(scalps::analyze_identifier(input) == expected, message);
}

void test_plain_query_analysis() {
    const auto analysis = scalps::analyze_query("  Set line WRAPPING mode!  ");
    expect(analysis.original_query == "  Set line WRAPPING mode!  ",
           "the original query is preserved exactly");
    expect(analysis.normalized_tokens ==
               std::vector<std::string>({"set", "line", "wrap", "mode"}),
           "plain words are lowercased, tokenized, and normalized");
    expect(analysis.operation_form == scalps::OperationForm::set,
           "the first normalized token identifies the operation");

    const auto empty = scalps::analyze_query(" \t:: !!! ");
    expect(empty.normalized_tokens.empty(),
           "punctuation-only input has no normalized tokens");
    expect(empty.operation_form == scalps::OperationForm::none,
           "an empty normalized query has no operation");
}

void test_cpp_name_splitting() {
    expect_tokens("fixture::Editor::SetWrapMode",
                  {"fixture", "editor", "set", "wrap", "mode"},
                  "qualified CamelCase names are split");
    expect_tokens("set_wrap_mode", {"set", "wrap", "mode"},
                  "snake_case names are split");
    expect_tokens("XMLParser::parseHTTPResponse",
                  {"xml", "parser", "parse", "http", "response"},
                  "acronym boundaries are split predictably");
    expect_tokens("UTF8Text::Vector2D",
                  {"utf", "8", "text", "vector", "2", "d"},
                  "letter and digit boundaries are split");
    expect_tokens("__Set__Wrap__", {"set", "wrap"},
                  "empty underscore pieces are discarded");
    expect_tokens("ScintillaBase::AutoCShow",
                  {"scintilla", "base", "autocomplete", "show"},
                  "the AutoC abbreviation matches autocomplete queries");
}

void test_cpp_special_names() {
    expect_tokens("fixture::Editor::~Editor", {"fixture", "editor", "editor"},
                  "destructor punctuation delimits the class name");
    expect_tokens("fixture::Value::operator bool",
                  {"fixture", "value", "operator", "bool"},
                  "conversion operators retain their target type");
    expect_tokens("fixture::Value::operator<<",
                  {"fixture", "value", "operator", "<<"},
                  "symbolic operators retain their spelling");
    expect_tokens("operator<<=", {"operator", "<<="},
                  "the longest shift-assignment spelling wins");
    expect_tokens("operator->*", {"operator", "->*"},
                  "the longest member-access spelling wins");
    expect_tokens("operator()", {"operator", "()"},
                  "call operators remain distinguishable");
    expect_tokens("operator[]", {"operator", "[]"},
                  "subscript operators remain distinguishable");
    expect_tokens("operator new[]", {"operator", "new[]"},
                  "array allocation operators remain distinguishable");
    expect_tokens("operator delete[]", {"operator", "delete[]"},
                  "array deallocation operators remain distinguishable");
    expect_tokens("operator New[]", {"operator", "new[]"},
                  "array allocation operators are case-insensitive in queries");
    expect_tokens("operator DELETE[]", {"operator", "delete[]"},
                  "array deletion operators are case-insensitive in queries");
    expect_tokens("operator^=", {"operator", "^="},
                  "compound assignment operators retain their spelling");
    expect_tokens("operator\"\"_tag", {"operator", "\"\"", "tag"},
                  "literal operators retain their suffix separately");
    expect_tokens("operator=", {"operator", "="},
                  "single-character assignment operators are retained");
    expect_tokens("operator+", {"operator", "+"},
                  "single-character arithmetic operators are retained");
    expect_tokens("operator,", {"operator", ","},
                  "single-character comma operators are retained");
}

void test_normalization_and_repetition() {
    expect_tokens("WrapWrappingWrap", {"wrap", "wrap", "wrap"},
                  "the explicit normalization table is applied per token");
    expect_tokens("runner", {"runner"}, "unlisted words are not stemmed");
    expect_tokens("FindSearch", {"search", "search"},
                  "find and search use one narrow normalized form");

    expect(
        scalps::analyze_query("show an autocomplete list").normalized_tokens ==
            std::vector<std::string>({"show", "an", "autocomplete", "list"}),
        "the full autocomplete word remains searchable");

    const auto repeated = scalps::analyze_query("set set mode");
    expect(repeated.normalized_tokens ==
               std::vector<std::string>({"set", "set", "mode"}),
           "token order and repetitions are retained");
}

void test_operation_forms() {
    using scalps::OperationForm;
    expect(scalps::analyze_query("set value").operation_form ==
               OperationForm::set,
           "set is classified");
    expect(scalps::analyze_query("get value").operation_form ==
               OperationForm::get,
           "get is classified");
    expect(scalps::analyze_query("is visible").operation_form ==
               OperationForm::is,
           "is is classified");
    expect(scalps::analyze_query("add item").operation_form ==
               OperationForm::add,
           "add is classified");
    expect(scalps::analyze_query("delete item").operation_form ==
               OperationForm::delete_,
           "delete is classified");
    expect(scalps::analyze_query("show window").operation_form ==
               OperationForm::show,
           "show is classified");
    expect(scalps::analyze_query("hide window").operation_form ==
               OperationForm::hide,
           "hide is classified");
    expect(scalps::analyze_query("please set value").operation_form ==
               OperationForm::none,
           "only the first normalized token determines the operation");
}

void test_query_and_identifier_share_rules() {
    const auto identifier = scalps::analyze_identifier("SetWrapMode");
    expect(identifier == scalps::analyze_query("SetWrapMode").normalized_tokens,
           "identifier-shaped queries use the shared splitting path");
    expect(identifier == scalps::analyze_identifier("set_wrap_mode"),
           "CamelCase and snake_case names produce compatible tokens");
    expect(identifier ==
               scalps::analyze_query("set wrap mode").normalized_tokens,
           "identifier and plain query forms produce compatible tokens");
}

void test_non_ascii_bytes_delimit_tokens() {
    expect_tokens("caféMode", {"caf", "mode"},
                  "non-ASCII bytes delimit ASCII tokens");
}

} // namespace

int main() {
    test_plain_query_analysis();
    test_cpp_name_splitting();
    test_cpp_special_names();
    test_normalization_and_repetition();
    test_operation_forms();
    test_query_and_identifier_share_rules();
    test_non_ascii_bytes_delimit_tokens();
}
