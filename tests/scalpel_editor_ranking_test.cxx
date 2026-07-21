#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scalps/search.hxx"
#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "scalpel-editor ranking test failed: " << message << '\n';
        std::exit(1);
    }
}

scalps::DefinitionRecord record(
    std::string usr, std::string qualified_name, std::string signature,
    std::string path, std::string documentation = {}, std::string body = {},
    std::vector<std::string> direct_calls = {},
    std::vector<std::string> referenced_fields = {},
    std::vector<std::string> referenced_types = {}) {
    scalps::DefinitionRecord result;
    result.usr = std::move(usr);
    result.kind = scalps::DefinitionKind::method;
    result.qualified_name = std::move(qualified_name);
    const auto separator = result.qualified_name.rfind("::");
    result.unqualified_name = result.qualified_name.substr(separator + 2);
    result.identifier_tokens =
        scalps::analyze_identifier(result.qualified_name);
    result.signature = std::move(signature);
    result.documentation = std::move(documentation);
    result.source_range.file = std::move(path);
    result.source_range.begin = {1, 1, result.usr.size()};
    result.source_range.end = {1, 2, result.usr.size() + 1};
    result.body = std::move(body);
    result.direct_calls = std::move(direct_calls);
    result.referenced_fields = std::move(referenced_fields);
    result.referenced_types = std::move(referenced_types);
    return result;
}

std::vector<scalps::DefinitionRecord> editor_records() {
    // These are compact copies of the fields that matched the three motivating
    // searches in the 4,434-definition scalpel-editor index.
    return {
        record("set-wrap", "Scintilla::Internal::Editor::SetWrapMode",
               "void Editor::SetWrapMode(Wrap wrapMode)",
               "scintilla/src/EditorWrapping.cxx",
               "Sets how lines wider than the window wrap: Word breaks on "
               "word or style boundaries, Char between any characters, "
               "Whitespace on whitespace, and None disables wrapping. Char "
               "wrapping suits languages that do not separate words with "
               "spaces. When a single word is wider than the window the "
               "break falls after the last character that fits. The "
               "horizontal scroll bar is hidden while wrapping is on.",
               "vs.SetWrapState(wrapMode); ReconfigureScrollBars();",
               {"Scintilla::Internal::ViewStyle::SetWrapState"},
               {"Scintilla::Internal::Editor::vs"},
               {"Scintilla::Wrap", "void"}),
        record("get-wrap", "Scintilla::Internal::Editor::GetWrapMode",
               "Wrap Editor::GetWrapMode() const noexcept",
               "scintilla/src/EditorWrapping.cxx", {}, "return vs.wrap.state;",
               {}, {"Scintilla::Internal::ViewStyle::wrap"},
               {"Scintilla::Wrap"}),
        record("set-print-wrap",
               "Scintilla::Internal::Editor::SetPrintWrapMode",
               "void Editor::SetPrintWrapMode(Wrap wrapMode)",
               "scintilla/src/EditorPrinting.cxx",
               "Print layout wrap: Word or None (other wrap values collapse "
               "to None).",
               "view.printParameters.wrapState = wrapMode;", {},
               {"Scintilla::Internal::PrintParameters::wrapState"},
               {"Scintilla::Wrap", "void"}),
        record("set-wrap-state", "Scintilla::Internal::ViewStyle::SetWrapState",
               "bool ViewStyle::SetWrapState(Wrap wrapState_) noexcept",
               "scintilla/src/ViewStyle.cxx", {},
               "wrap.state = wrapState_; return changed;", {},
               {"Scintilla::Internal::WrapAppearance::state"},
               {"Scintilla::Wrap", "bool"}),
        record("set-margin-sensitive",
               "Scintilla::Internal::Editor::SetMarginSensitiveN",
               "void Editor::SetMarginSensitiveN(size_t margin, bool "
               "sensitive)",
               "scintilla/src/EditorMargins.cxx",
               "Sensitive margins send MarginClick / MarginRightClick; "
               "insensitive ones select lines (or a wrap sub-line when "
               "MarginOption::SubLineSelect is set). Default is insensitive.",
               "if (ValidMargin(margin)) { vs.ms[margin].sensitive = "
               "sensitive; InvalidateStyleRedraw(); }",
               {"Scintilla::Internal::Editor::InvalidateStyleRedraw",
                "Scintilla::Internal::Editor::ValidMargin"},
               {"Scintilla::Internal::Editor::vs",
                "Scintilla::Internal::MarginStyle::sensitive"},
               {"bool", "size_t", "void"}),
        record("view-set-wrap-indent",
               "Scintilla::Internal::ViewStyle::SetWrapIndentMode",
               "bool ViewStyle::SetWrapIndentMode(WrapIndentMode "
               "wrapIndentMode_) noexcept",
               "scintilla/src/ViewStyle.cxx", {},
               "const bool changed = wrap.indentMode != wrapIndentMode_; "
               "wrap.indentMode = wrapIndentMode_; return changed;", {},
               {"Scintilla::Internal::ViewStyle::wrap",
                "Scintilla::Internal::WrapAppearance::indentMode"},
               {"Scintilla::WrapIndentMode", "bool"}),
        record("editor-set-wrap-indent",
               "Scintilla::Internal::Editor::SetWrapIndentMode",
               "void Editor::SetWrapIndentMode(WrapIndentMode "
               "wrapIndentMode)",
               "scintilla/src/EditorWrapping.cxx",
               "Selects how wrapped sublines are indented: Fixed aligns them "
               "to the left of the window plus the amount from "
               "SetWrapStartIndent, Same aligns to the first subline's "
               "indent, Indent adds one more indent level, and DeepIndent "
               "adds two. The default is Fixed.",
               "if (vs.SetWrapIndentMode(wrapIndentMode)) { "
               "InvalidateStyleRedraw(); ReconfigureScrollBars(); }",
               {"Scintilla::Internal::Editor::InvalidateStyleRedraw",
                "Scintilla::Internal::Editor::ReconfigureScrollBars",
                "Scintilla::Internal::ViewStyle::SetWrapIndentMode"},
               {"Scintilla::Internal::Editor::vs"},
               {"Scintilla::WrapIndentMode", "void"}),
        record("set-line-state", "Scintilla::Internal::Editor::SetLineState",
               "int Editor::SetLineState(Sci::Line line, int state)",
               "scintilla/src/EditorLexing.cxx",
               "Set per-line lexer state and notify listeners when it "
               "changes. Return the previous state.",
               "return pdoc->SetLineState(line, state);",
               {"Scintilla::Internal::Document::SetLineState"},
               {"Scintilla::Internal::EditModel::pdoc"},
               {"Sci::Line", "int"}),
        record("set-selection-mode",
               "Scintilla::Internal::Editor::SetSelectionMode",
               "void Editor::SetSelectionMode(SelectionMode mode, bool "
               "setMoveExtends)",
               "scintilla/src/EditorSelection.cxx",
               "Set stream/rectangle/lines/thin mode; may convert the "
               "current selection. When macro recording is on and "
               "setMoveExtends is true (SetSelectionMode path), emits "
               "RecordedSetSelectionMode. ChangeSelectionMode "
               "(setMoveExtends false) is not recorded, matching the former "
               "numeric allowlist. Replay uses setMoveExtends true to match "
               "the path that was recorded.",
               "sel.selType = SelTypeFromMode(mode); "
               "InvalidateWholeSelection();", {},
               {"Scintilla::Internal::EditModel::sel"},
               {"Scintilla::SelectionMode", "bool", "void"}),
        record("set-edge-mode", "Scintilla::Internal::Editor::SetEdgeMode",
               "void Editor::SetEdgeMode(EdgeVisualStyle edgeMode)",
               "scintilla/src/EditorStyling.cxx",
               "Long-line marker mode: None, Line (vertical line at the edge "
               "column), Background, or MultiLine.",
               "vs.edgeState = edgeMode; InvalidateStyleRedraw();",
               {"Scintilla::Internal::Editor::InvalidateStyleRedraw"},
               {"Scintilla::Internal::Editor::vs",
                "Scintilla::Internal::ViewStyle::edgeState"},
               {"Scintilla::EdgeVisualStyle", "void"}),
        record("draw-set-mode", "Scintilla::Internal::DrawSurface::SetMode",
               "void DrawSurface::SetMode(SurfaceMode mode_)",
               "scintilla/src/DrawSurface.cxx", {}, "mode = mode_;", {},
               {"Scintilla::Internal::DrawSurface::mode"},
               {"Scintilla::Internal::SurfaceMode", "void"}),
        record("measure-set-mode",
               "Scintilla::Internal::MeasureSurface::SetMode",
               "void MeasureSurface::SetMode(SurfaceMode mode_)",
               "scintilla/src/MeasureSurface.cxx", {}, "mode = mode_;", {},
               {"Scintilla::Internal::MeasureSurface::mode"},
               {"Scintilla::Internal::SurfaceMode", "void"}),

        record("search-target-view",
               "Scintilla::Internal::Editor::SearchInTarget",
               "Sci::Position Editor::SearchInTarget(std::string_view text)",
               "scintilla/src/EditorSearch.cxx",
               "Search for text between the current target endpoints using "
               "searchFlags. A target start before its end searches forward; "
               "the opposite order searches backward. On success moves the "
               "target to the match and returns its start; on failure returns "
               "-1. Invalid regular expressions set Status::RegEx and return "
               "-1.",
               "return SearchInTarget(text.data(), text.size());",
               {"Scintilla::Internal::Editor::SearchInTarget"}, {},
               {"Sci::Position", "std::string_view"}),
        record("search-target-buffer",
               "Scintilla::Internal::Editor::SearchInTarget",
               "Sci::Position Editor::SearchInTarget(const char *text, "
               "Sci::Position length)",
               "scintilla/src/EditorSearch.cxx",
               "C-string form of SearchInTarget; length is the byte count of "
               "text.",
               "pdoc->FindText(targetRange.start.Position(), "
               "targetRange.end.Position(), text, searchFlags, &lengthFound);",
               {"Scintilla::Internal::Document::FindText"},
               {"Scintilla::Internal::Editor::targetRange"},
               {"Sci::Position", "char"}),
        record("find-text", "Scintilla::Internal::Document::FindText",
               "Sci::Position Document::FindText(Sci::Position minPos, "
               "Sci::Position maxPos, const char *search, FindOption flags, "
               "Sci::Position *length)",
               "scintilla/src/Document.cxx",
               "Find text in document, supporting both forward and backward "
               "searches (just pass minPos > maxPos to do a backward search).",
               "Search document text and return the matching position."),
        record("font-text", "(anonymous namespace)::FakeScreenLine::Text",
               "std::string_view Text() const override",
               "scintilla/test/font/FontTest.cxx", {}, "return text;", {},
               {"(anonymous namespace)::FakeScreenLine::text"},
               {"std::string_view"}),
        record("layout-text", "(anonymous namespace)::FakeScreenLine::Text",
               "std::string_view Text() const override",
               "scintilla/test/layout/LayoutTest.cxx", {}, "return text;", {},
               {"(anonymous namespace)::FakeScreenLine::text"},
               {"std::string_view"}),
        record("editor-text", "Scintilla::Internal::TestEditor::Text",
               "std::string TestEditor::Text() const",
               "scintilla/test/editor/TestEditor.cxx", {}, "return GetText();",
               {"Scintilla::Internal::Editor::GetText"}, {}, {"std::string"}),

        record("autoc-show", "Scintilla::Internal::ScintillaBase::AutoCShow",
               "void ScintillaBase::AutoCShow(Sci::Position lengthEntered, "
               "const char *itemList)",
               "scintilla/src/EditorAutocomplete.cxx",
               "Displays a completion list. lengthEntered is how many "
               "characters of the word are already typed; itemList is words "
               "separated by the current separator (space by default). "
               "Showing a list cancels any active call tip. With "
               "choose-single on and one list item, that item is inserted "
               "without showing the list and AutoCCompleted is sent.",
               "listType = 0; AutoCompleteStart(lengthEntered, itemList);",
               {"Scintilla::Internal::ScintillaBase::AutoCompleteStart"},
               {"Scintilla::Internal::ScintillaBase::listType"},
               {"Sci::Position", "char", "void"}),
        record("autocomplete-show", "Scintilla::Internal::AutoComplete::Show",
               "void AutoComplete::Show(bool show)",
               "scintilla/src/AutoComplete.cxx", {},
               "lb->Show(show); lb->Select(0);",
               {"Scintilla::Internal::Window::Show"},
               {"Scintilla::Internal::AutoComplete::lb"}, {"bool", "void"}),
        record("menu-show", "Scintilla::Internal::Menu::Show",
               "void Menu::Show(Point pt, const Window &)",
               "scintilla/src/PlatformPopups.cxx", {},
               "popup stub Menu::Show at pt.x pt.y", {},
               {"Scintilla::Internal::Point::x"},
               {"Scintilla::Internal::Point", "void"}),
        record("test-menu-show", "Scintilla::Internal::Menu::Show",
               "void Menu::Show(Point pt, const Window &)",
               "scintilla/test/editor/TestPlatform.cxx", {},
               "RecordInto PopupRequests Menu::Show at pt.x pt.y", {},
               {"Scintilla::Internal::Point::x"},
               {"Scintilla::Internal::Point", "void"}),
        record("window-show", "Scintilla::Internal::Window::Show",
               "void Window::Show(bool show)",
               "scintilla/test/editor/TestPlatform.cxx", {},
               "window visible show callTip visible show listBoxWindow", {},
               {"Scintilla::Internal::TestWindow::visible"}, {"bool", "void"}),
        record("user-list-show",
               "Scintilla::Internal::ScintillaBase::UserListShow",
               "void ScintillaBase::UserListShow(int listType_, "
               "const char *itemList)",
               "scintilla/src/EditorAutocomplete.cxx",
               "Same list machinery as AutoCShow, but listType_ must be "
               "greater than zero so completion reports UserListSelection "
               "instead of AutoCSelection and does not insert text. "
               "Choose-single has no effect on user lists.",
               "listType = listType_; AutoCompleteStart(0, itemList);",
               {"Scintilla::Internal::ScintillaBase::AutoCompleteStart"},
               {"Scintilla::Internal::ScintillaBase::listType"},
               {"char", "int", "void"}),
        record(
            "catch-list", "Catch::list",
            "Option<std::size_t> list(std::shared_ptr<Config> const &config)",
            "scintilla/test/unit/catch.hpp", {},
            "listTests listTestNamesOnly listTags listReporters"),
        record("autocomplete-constructor",
               "Scintilla::Internal::AutoComplete::AutoComplete",
               "AutoComplete::AutoComplete() : active(false), "
               "autoHide(true)",
               "scintilla/src/AutoComplete.cxx", {},
               "lb = ListBox::Allocate();"),
        record("autocomplete-move-constructor",
               "Scintilla::Internal::AutoComplete::AutoComplete",
               "AutoComplete(AutoComplete &&) = delete",
               "scintilla/src/AutoComplete.h"),
        record("autocomplete-copy-constructor",
               "Scintilla::Internal::AutoComplete::AutoComplete",
               "AutoComplete(const AutoComplete &) = delete",
               "scintilla/src/AutoComplete.h"),
    };
}

std::size_t rank_of(const std::vector<scalps::SearchResult> &results,
                    std::string_view unqualified_name) {
    for (std::size_t index = 0; index < results.size(); ++index) {
        if (results[index].definition.unqualified_name == unqualified_name) {
            return index + 1;
        }
    }
    return results.size() + 1;
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 2, "the test requires a temporary database path");
    const std::filesystem::path path = argv[1];
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::remove(path);

    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:scalpel-editor-ranking";
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity, {}, {}, editor_records()});

    const auto wrap =
        scalps::search_definitions(storage, "set line wrap mode", 22);
    expect(rank_of(wrap, "SetWrapMode") == 1,
           "SetWrapMode ranks first for the wrap-mode query");

    const auto search =
        scalps::search_definitions(storage, "find text in target", 22);
    expect(rank_of(search, "SearchInTarget") <= 3,
           "SearchInTarget ranks in the top three for the target query");

    const auto autocomplete =
        scalps::search_definitions(storage, "show an autocomplete list", 22);
    expect(rank_of(autocomplete, "AutoCShow") <= 5,
           "AutoCShow ranks in the top five for the autocomplete query");
}
