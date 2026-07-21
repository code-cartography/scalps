#include "scalps/definition.hxx"

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "definition test failed: " << message << '\n';
        std::exit(1);
    }
}

void test_source_range_conventions() {
    const std::string source = "void f() {}\n";
    const scalps::SourceRange range{
        "src/example.cxx",
        {1, 1, 0},
        {1, 12, 11},
    };

    expect(source.substr(range.begin.byte_offset,
                         range.end.byte_offset - range.begin.byte_offset) ==
               "void f() {}",
           "source ranges are half-open byte ranges");
    expect(range.begin.line == 1 && range.begin.column == 1,
           "display coordinates are one-based");
    expect(range.end.line == 1 && range.end.column == 12 &&
               range.end.byte_offset == 11,
           "the end display position matches the half-open byte range");

    const std::string utf8_source = u8"void café() {}";
    const scalps::SourceRange utf8_range{
        "src/utf8.cxx",
        {1, 1, 0},
        {1, 16, 15},
    };
    expect(utf8_source.size() == utf8_range.end.byte_offset &&
               utf8_range.end.column == utf8_range.end.byte_offset + 1,
           "columns and offsets count UTF-8 bytes");
}

scalps::DefinitionRecord make_record() {
    return {
        "c:@N@fixture@S@Editor@F@setWrapMode#I#",
        scalps::DefinitionKind::method,
        "fixture::Editor::setWrapMode",
        "setWrapMode",
        {"set", "wrap", "mode"},
        "void fixture::Editor::setWrapMode(int mode)",
        "Set the line wrapping mode.",
        {"tests/fixtures/definitions.cxx", {5, 1, 42}, {7, 2, 101}},
        "{\n    wrap_mode_ = mode;\n}",
        {},
        {"fixture::Editor::wrap_mode_"},
        {"int"},
        {},
    };
}

void test_record_keeps_evidence_separate() {
    auto record = make_record();

    expect(record.qualified_name == "fixture::Editor::setWrapMode",
           "qualified name is retained");
    expect(record.unqualified_name == "setWrapMode",
           "unqualified name is retained");
    expect(record.identifier_tokens ==
               std::vector<std::string>({"set", "wrap", "mode"}),
           "identifier tokens are retained separately");
    expect(record.documentation == "Set the line wrapping mode.",
           "documentation is not combined with the signature");
    expect(record.referenced_fields ==
               std::vector<std::string>({"fixture::Editor::wrap_mode_"}),
           "resolved relationship names are retained");
    expect(record.context_range() == record.source_range,
           "a missing context start falls back to the definition start");
    record.context_begin = {4, 1, 10};
    expect(record.context_range().begin == record.context_begin &&
               record.context_range().end == record.source_range.end,
           "an attached comment expands only the context start");
}

void test_identity_uses_usr_and_written_start() {
    const auto record = make_record();
    const scalps::DefinitionIdentity expected{
        record.usr,
        "tests/fixtures/definitions.cxx",
        42,
    };

    expect(record.identity() == expected,
           "identity uses the USR, spelled file, and start byte");

    auto other_site = record;
    other_site.source_range.begin.byte_offset = 43;
    expect(!(record.identity() == other_site.identity()),
           "different written sites have different identities");

    auto repeated_appearance = record;
    repeated_appearance.body = "body captured by another translation unit";
    expect(record.identity() == repeated_appearance.identity(),
           "non-identity evidence does not change identity");

    auto different_path_spelling = record;
    different_path_spelling.source_range.file =
        "tests/fixtures/./definitions.cxx";
    expect(!(record.identity() == different_path_spelling.identity()),
           "path spelling remains significant until producers normalize it");
}

void test_identity_order_is_stable() {
    const scalps::DefinitionIdentity first_usr{"usr-a", "z.cxx", 20};
    const scalps::DefinitionIdentity second_usr{"usr-b", "a.cxx", 10};
    const scalps::DefinitionIdentity first_file{"usr", "a.cxx", 20};
    const scalps::DefinitionIdentity second_file{"usr", "b.cxx", 10};
    const scalps::DefinitionIdentity first_offset{"usr", "file.cxx", 10};
    const scalps::DefinitionIdentity second_offset{"usr", "file.cxx", 20};

    expect(first_usr < second_usr, "identity ordering starts with USR");
    expect(first_file < second_file,
           "identity ordering uses file after equal USRs");
    expect(first_offset < second_offset,
           "identity ordering uses offset after equal USRs and files");
}

void test_record_equality_covers_all_evidence() {
    const auto record = make_record();
    auto changed = record;

    expect(record == changed, "equal records compare equal");
    changed.documentation = "Different documentation.";
    expect(!(record == changed), "different evidence makes records unequal");
}

void test_relationship_order_is_stable() {
    auto record = make_record();
    record.direct_calls = {"fixture::z", "fixture::a", "fixture::z"};
    record.referenced_fields = {"fixture::Editor::z_", "fixture::Editor::a_",
                                "fixture::Editor::a_"};
    record.referenced_types = {"long", "int", "int"};

    record.normalize_relationships();

    expect(record.direct_calls ==
               std::vector<std::string>({"fixture::a", "fixture::z"}),
           "direct calls are sorted and deduplicated");
    expect(record.referenced_fields ==
               std::vector<std::string>(
                   {"fixture::Editor::a_", "fixture::Editor::z_"}),
           "referenced fields are sorted and deduplicated");
    expect(record.referenced_types == std::vector<std::string>({"int", "long"}),
           "referenced types are sorted and deduplicated");
}

void test_definition_kind_names() {
    using scalps::DefinitionKind;
    expect(
        scalps::definition_kind_name(DefinitionKind::function) == "function" &&
            scalps::definition_kind_name(DefinitionKind::method) == "method" &&
            scalps::definition_kind_name(DefinitionKind::constructor) ==
                "constructor" &&
            scalps::definition_kind_name(DefinitionKind::destructor) ==
                "destructor" &&
            scalps::definition_kind_name(DefinitionKind::conversion_function) ==
                "conversion_function",
        "every definition kind has one stable name");
}

} // namespace

int main() {
    test_source_range_conventions();
    test_record_keeps_evidence_separate();
    test_identity_uses_usr_and_written_start();
    test_identity_order_is_stable();
    test_record_equality_covers_all_evidence();
    test_relationship_order_is_stable();
    test_definition_kind_names();
}
