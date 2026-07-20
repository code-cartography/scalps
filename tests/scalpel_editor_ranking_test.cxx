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
               "scintilla/src/EditorWrapping.cxx", {},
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
               "scintilla/src/EditorPrinting.cxx", {},
               "view.printParameters.wrapState = wrapMode;", {},
               {"Scintilla::Internal::PrintParameters::wrapState"},
               {"Scintilla::Wrap", "void"}),
        record("set-wrap-state", "Scintilla::Internal::ViewStyle::SetWrapState",
               "bool ViewStyle::SetWrapState(Wrap wrapState_) noexcept",
               "scintilla/src/ViewStyle.cxx", {},
               "wrap.state = wrapState_; return changed;", {},
               {"Scintilla::Internal::WrapAppearance::state"},
               {"Scintilla::Wrap", "bool"}),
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
               "scintilla/src/EditorSearch.cxx", {},
               "return SearchInTarget(text.data(), text.size());",
               {"Scintilla::Internal::Editor::SearchInTarget"}, {},
               {"Sci::Position", "std::string_view"}),
        record("search-target-buffer",
               "Scintilla::Internal::Editor::SearchInTarget",
               "Sci::Position Editor::SearchInTarget(const char *text, "
               "Sci::Position length)",
               "scintilla/src/EditorSearch.cxx", {},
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
               "Find text in document, supporting forward and backward "
               "searches.",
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
               "scintilla/src/EditorAutocomplete.cxx", {},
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
               "scintilla/src/EditorAutocomplete.cxx", {},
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
