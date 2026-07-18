#include "scalps/definition.hxx"

#include <cstdlib>
#include <iostream>
#include <string_view>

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
    };
}

void test_record_keeps_evidence_separate() {
    const auto record = make_record();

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
}

void test_identity_order_is_stable() {
    const scalps::DefinitionIdentity first{"usr-a", "b.cxx", 20};
    const scalps::DefinitionIdentity second{"usr-b", "a.cxx", 10};

    expect(first < second, "identity ordering starts with USR");
}

void test_relationship_order_is_stable() {
    auto record = make_record();
    record.direct_calls = {"fixture::z", "fixture::a", "fixture::z"};
    record.referenced_fields = {"fixture::Editor::z_",
                                "fixture::Editor::a_",
                                "fixture::Editor::a_"};
    record.referenced_types = {"long", "int", "int"};

    record.normalize_relationships();

    expect(record.direct_calls ==
               std::vector<std::string>({"fixture::a", "fixture::z"}),
           "direct calls are sorted and deduplicated");
    expect(record.referenced_fields ==
               std::vector<std::string>({"fixture::Editor::a_",
                                         "fixture::Editor::z_"}),
           "referenced fields are sorted and deduplicated");
    expect(record.referenced_types ==
               std::vector<std::string>({"int", "long"}),
           "referenced types are sorted and deduplicated");
}

} // namespace

int main() {
    test_source_range_conventions();
    test_record_keeps_evidence_separate();
    test_identity_uses_usr_and_written_start();
    test_identity_order_is_stable();
    test_relationship_order_is_stable();
}
