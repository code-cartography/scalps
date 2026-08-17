#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include <system_error>
#include <utility>

#include "scalps/compilation_database.hxx"
#include "scalps/extraction.hxx"
#include "scalps/merge.hxx"
#include "scalps/definition.hxx"
#include "scalps/query_driver.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "extraction test failed: " << message << '\n';
        std::exit(1);
    }
}

void expect_equal(const scalps::ExtractionResult &actual,
                  const scalps::ExtractionResult &expected,
                  std::string_view description) {
    expect(actual.attempted_translation_units ==
                   expected.attempted_translation_units &&
               actual.successful_translation_units ==
                   expected.successful_translation_units &&
               actual.failed_translation_units ==
                   expected.failed_translation_units &&
               actual.ignored_compiler_generated_definitions ==
                   expected.ignored_compiler_generated_definitions &&
               actual.ignored_template_instantiations ==
                   expected.ignored_template_instantiations &&
               actual.excluded_macro_generated_definitions ==
                   expected.excluded_macro_generated_definitions &&
               actual.skipped_definitions == expected.skipped_definitions &&
               actual.appearances == expected.appearances &&
               actual.dependencies == expected.dependencies &&
               actual.exclusions == expected.exclusions &&
               actual.diagnostics == expected.diagnostics,
           description);
}

std::string read_file(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    expect(input.good(), "fixture source can be opened");
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

void write_file(const fs::path &path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "temporary fixture can be opened");
    output << contents;
    expect(output.good(), "temporary fixture can be written");
}

std::vector<const scalps::DefinitionRecord *> find_records(
    const scalps::ExtractionResult &result, std::string_view name) {
    std::vector<const scalps::DefinitionRecord *> records;
    for (const auto &appearance : result.appearances) {
        const auto &record = appearance.definition;
        if (record.qualified_name == name) {
            records.push_back(&record);
        }
    }
    return records;
}

const scalps::DefinitionRecord &find_one(const scalps::ExtractionResult &result,
                                         std::string_view name) {
    const auto records = find_records(result, name);
    expect(records.size() == 1, "expected one record for requested name");
    return *records.front();
}

bool contains(const std::vector<std::string> &values, std::string_view value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::size_t count_records(const std::vector<scalps::DefinitionRecord> &records,
                          std::string_view name) {
    return std::count_if(
        records.begin(), records.end(),
        [name](const auto &record) { return record.qualified_name == name; });
}

std::string source_text(const scalps::DefinitionRecord &record,
                        const fs::path &project_root) {
    const auto source = read_file(project_root / record.source_range.file);
    const auto begin = record.source_range.begin.byte_offset;
    const auto end = record.source_range.end.byte_offset;
    expect(begin <= end && end <= source.size(),
           "record byte range is within its source file");
    return source.substr(begin, end - begin);
}

std::string context_text(const scalps::DefinitionRecord &record,
                         const fs::path &project_root) {
    const auto source = read_file(project_root / record.source_range.file);
    const auto range = record.context_range();
    expect(range.begin.byte_offset <= range.end.byte_offset &&
               range.end.byte_offset <= source.size(),
           "context byte range is within its source file");
    return source.substr(range.begin.byte_offset,
                         range.end.byte_offset - range.begin.byte_offset);
}

scalps::LoadedCompilationDatabase fixture_database(
    const fs::path &compile_commands, const fs::path &project_root) {
    auto loaded = scalps::load_compilation_database(compile_commands,
                                                    project_root, project_root);
    scalps::LoadedCompilationDatabase fixtures;
    fixtures.database_file = loaded.database_file;
    fixtures.project_root = loaded.project_root;
    for (auto &command : loaded.commands) {
        if (command.project_file == "tests/fixtures/definitions.cxx" ||
            command.project_file == "tests/fixtures/definitions_second.cxx") {
            fixtures.commands.push_back(std::move(command));
        }
    }
    fixtures.total_command_count = fixtures.commands.size();
    expect(fixtures.commands.size() == 2,
           "compilation database contains both extraction fixtures");
    return fixtures;
}

void test_written_definitions(const scalps::ExtractionResult &result,
                              const fs::path &project_root) {
    if (result.failed_translation_units != 0) {
        for (const auto &diagnostic : result.diagnostics) {
            std::cerr << diagnostic.file << ':' << diagnostic.line << ':'
                      << diagnostic.column << ": " << diagnostic.message
                      << '\n';
        }
    }
    expect(result.attempted_translation_units == 2 &&
               result.successful_translation_units == 2 &&
               result.failed_translation_units == 0,
           "both valid translation units are processed successfully");

    const auto &set_wrap = find_one(result, "fixture::Editor::setWrapMode");
    expect(set_wrap.kind == scalps::DefinitionKind::method,
           "ordinary C++ methods have method kind");
    expect(set_wrap.unqualified_name == "setWrapMode",
           "unqualified method name is extracted");
    expect(set_wrap.identifier_tokens.empty(),
           "Phase 1 leaves identifier tokens for Phase 2");
    expect(set_wrap.signature == "void Editor::setWrapMode(int mode)",
           "signature ends before the body");
    expect(set_wrap.body == "{ wrap_mode_ = mode; }",
           "body text includes its braces");
    expect(set_wrap.documentation == "Set the line wrapping mode.",
           "documentation attached to the definition is formatted");
    expect(source_text(set_wrap, project_root) ==
               set_wrap.signature + " " + set_wrap.body,
           "definition range covers the exact written definition");
    expect(context_text(set_wrap, project_root) ==
               "/// Set the line wrapping mode.\n" +
                   set_wrap.signature + " " + set_wrap.body,
           "context range includes the exact attached line comment");
    expect(set_wrap.source_range.begin.line > 0 &&
               set_wrap.source_range.begin.column > 0 &&
               set_wrap.source_range.end.line > 0 &&
               set_wrap.source_range.end.column > 0,
           "source coordinates are one-based and available");

    const auto &set_indent =
        find_one(result, "fixture::Editor::setWrapIndentMode");
    expect(context_text(set_indent, project_root).rfind(
               "/** Set the line wrapping indentation mode. */\n", 0) == 0,
           "context range includes the exact attached block comment");
    const auto &set_visual =
        find_one(result, "fixture::Editor::setWrapVisualFlags");
    expect(set_visual.context_range() == set_visual.source_range,
           "a definition without documentation is its own context");
    expect(contains(set_wrap.referenced_fields, "fixture::Editor::wrap_mode_"),
           "resolved field references are extracted");
    expect(contains(set_wrap.referenced_types, "int") &&
               contains(set_wrap.referenced_types, "void"),
           "written signature types are extracted");

    const auto constructors = find_records(result, "fixture::Editor::Editor");
    expect(constructors.size() == 3,
           "the written constructor and deleted header constructor appear");
    const auto constructor =
        std::find_if(constructors.begin(), constructors.end(),
                     [](const auto *record) { return !record->body.empty(); });
    expect(constructor != constructors.end() &&
               (*constructor)->kind == scalps::DefinitionKind::constructor,
           "constructors have constructor kind");
    expect(contains((*constructor)->referenced_fields,
                    "fixture::Editor::wrap_mode_"),
           "constructor member initializers are extracted");

    const auto &destructor = find_one(result, "fixture::Editor::~Editor");
    expect(destructor.kind == scalps::DefinitionKind::destructor &&
               destructor.body.empty(),
           "defaulted destructors are definitions without bodies");

    const auto &conversion = find_one(result, "fixture::Editor::operator int");
    expect(conversion.kind == scalps::DefinitionKind::conversion_function,
           "conversion functions have conversion-function kind");
    const auto &call_operator = find_one(result, "fixture::Editor::operator()");
    expect(call_operator.kind == scalps::DefinitionKind::method &&
               call_operator.unqualified_name == "operator()",
           "overloaded operators retain their written names");

    const auto overloaded = find_records(result, "fixture::overloaded");
    expect(overloaded.size() == 2 && overloaded[0]->usr != overloaded[1]->usr,
           "overloads have distinct USRs");
    const auto calling_overload = std::find_if(
        overloaded.begin(), overloaded.end(), [](const auto *record) {
            return contains(record->direct_calls, "fixture::overloaded");
        });
    expect(calling_overload != overloaded.end(),
           "resolved direct calls are extracted");

    const auto &reset = find_one(result, "fixture::resetEditor");
    expect(contains(reset.direct_calls, "fixture::Editor::setWrapMode") &&
               contains(reset.direct_calls, "fixture::identity"),
           "direct calls include methods and function templates");
    expect(!contains(reset.direct_calls, "fixture::Editor::search"),
           "calls inside nested lambdas are not direct enclosing calls");
    expect(std::count_if(result.appearances.begin(), result.appearances.end(),
                         [](const auto &appearance) {
                             return appearance.definition.unqualified_name ==
                                    "operator()";
                         }) == 1,
           "lambda call operators are not extracted as definitions");
    expect(std::none_of(result.appearances.begin(), result.appearances.end(),
                        [](const auto &appearance) {
                            return appearance.definition.qualified_name.find(
                                       "LocalWorker::calculate") !=
                                   std::string::npos;
                        }),
           "methods of function-local classes are not extracted");

    expect(find_records(result, "fixture::identity").size() == 2,
           "a function template appears once per including translation unit");
    expect(std::any_of(result.appearances.begin(), result.appearances.end(),
                       [](const auto &appearance) {
                           return appearance.translation_unit ==
                                  "tests/fixtures/definitions.cxx";
                       }) &&
               std::any_of(result.appearances.begin(), result.appearances.end(),
                           [](const auto &appearance) {
                               return appearance.translation_unit ==
                                      "tests/fixtures/definitions_second.cxx";
                           }),
           "each appearance retains its translation-unit origin");
    const auto identity = find_records(result, "fixture::identity").front();
    expect(identity->signature == "template <typename T> T identity(T value)" &&
               source_text(*identity, project_root).rfind("template <", 0) == 0,
           "function template ranges include the written template prefix");
    const auto &specialized = find_one(result, "fixture::specialized");
    expect(specialized.signature ==
                   "template <> int specialized<int>(int value)" &&
               source_text(specialized, project_root).rfind("template <>", 0) ==
                   0,
           "explicit specialization ranges include the template clause");
    const auto template_members =
        find_records(result, "fixture::TemplateWorker::calculate");
    expect(template_members.size() == 2,
           "a class-template member pattern is indexed once per translation "
           "unit without instantiated copies");
    expect(find_records(result, "fixture::TemplateWorker<long>::calculate")
               .empty(),
           "an instantiated member copied from a class-template pattern is "
           "excluded");
    expect(find_records(result, "fixture::TemplateWorker<short>::calculate")
               .empty(),
           "an explicitly instantiated class-template member is excluded");
    const auto &specialized_member =
        find_one(result, "fixture::TemplateWorker<int>::calculate");
    expect(specialized_member.signature.rfind("template <>", 0) == 0,
           "an explicit class-template member specialization remains indexed");
    expect(find_records(result, "fixture::Editor::wrapMode").size() == 2,
           "an inline method remains unmerged across translation units");
    expect(find_records(result, "fixture::Editor::adjust").size() == 2,
           "implicit template instantiations are excluded");
    expect(find_records(result, "fixture::declarationOnly").empty(),
           "declarations without definitions are excluded");

    expect(std::none_of(result.appearances.begin(), result.appearances.end(),
                        [](const auto &appearance) {
                            return appearance.definition.qualified_name.rfind(
                                       "std::", 0) == 0;
                        }),
           "definitions outside the project root are excluded");
    expect(find_records(result, "fixture::generatedByMacro").empty(),
           "entirely macro-generated definitions are excluded");
    expect(find_records(result, "fixture::catchStyleTest").empty(),
           "a macro-generated test function with a written body is excluded");
    expect(find_records(result, "fixture::headerGeneratedByMacro").empty(),
           "a macro-generated header function is excluded in every "
           "translation unit");
    expect(find_one(result, "fixture::normalMacroBoundaries").body ==
               "FIXTURE_BODY",
           "representable macro endpoints retain the written invocation");
    const auto &macro_expression =
        find_one(result, "fixture::normalMacroExpression");
    expect(macro_expression.body.find("ADD_ONE(value)") != std::string::npos,
           "a normal function containing a macro expression is extracted");
    expect(result.skipped_definitions == 0,
           "documented macro exclusions are not skipped definitions");
    expect(result.ignored_template_instantiations > 0,
           "template instantiations are reported separately");
    expect(result.ignored_compiler_generated_definitions > 0,
           "compiler-generated definitions without a written file are "
           "reported separately");
    expect(std::none_of(result.appearances.begin(), result.appearances.end(),
                        [](const auto &appearance) {
                            return appearance.definition.qualified_name.find(
                                       "__invoke") != std::string::npos;
                        }),
           "a compiler-generated lambda invoker is outside index scope");
    expect(result.excluded_macro_generated_definitions == 3 &&
               result.exclusions.size() == 3,
           "macro exclusions are deduplicated across translation units");
    expect(std::all_of(
               result.exclusions.begin(), result.exclusions.end(),
               [](const auto &exclusion) {
                   return exclusion.reason ==
                              scalps::ExtractionExclusionReason::
                                  macro_generated_definition &&
                          (exclusion.file == "tests/fixtures/definitions.cxx" ||
                           exclusion.file == "tests/fixtures/definitions.hxx");
               }),
           "macro exclusions identify their expansion file and reason");
}

void test_merged_definitions(const scalps::ExtractionResult &extraction) {
    const auto merged = scalps::merge_definitions(extraction.appearances);

    expect(merged.input_appearances == extraction.appearances.size() &&
               merged.repeated_appearances > 0,
           "merge reports repeated header appearances");
    expect(merged.conflicting_definitions == 0 && merged.diagnostics.empty(),
           "compatible fixture appearances merge without conflicts");
    expect(merged.definitions.size() + merged.repeated_appearances ==
               extraction.appearances.size(),
           "each compatible repeated appearance is removed once");
    expect(count_records(merged.definitions, "fixture::identity") == 1 &&
               count_records(merged.definitions, "fixture::Editor::wrapMode") ==
                   1 &&
               count_records(merged.definitions, "fixture::Editor::adjust") ==
                   1,
           "repeated inline and template definitions collapse by identity");
    expect(count_records(merged.definitions, "fixture::Editor::setWrapMode") ==
               1,
           "an out-of-line source definition remains unchanged");
}

void test_translation_unit_extraction(
    const scalps::LoadedCompilationDatabase &database,
    scalps::CompilerQueryService *query_service) {
    const auto first = scalps::extract_translation_unit(
        database, database.commands.front(), query_service);
    const auto second = scalps::extract_translation_unit(
        database, database.commands.back(), query_service);

    expect(first.successful && second.successful,
           "accepted commands can be extracted independently");
    expect(first.translation_unit == database.commands.front().project_file &&
               second.translation_unit == database.commands.back().project_file,
           "unit results identify their accepted compile commands");
    expect(!first.appearances.empty() && !second.appearances.empty(),
           "each unit result contains its own definition appearances");
    expect(!first.dependencies.empty() && !second.dependencies.empty(),
           "each unit result contains its own dependency files");
    expect(std::find(first.dependencies.begin(), first.dependencies.end(),
                     database.commands.front().file) !=
               first.dependencies.end() &&
               std::find(second.dependencies.begin(), second.dependencies.end(),
                         database.commands.back().file) !=
                   second.dependencies.end(),
           "each unit result includes its command source dependency");
}

scalps::ExtractionResult independently_extract(
    const scalps::LoadedCompilationDatabase &database,
    scalps::CompilerQueryService *query_service) {
    std::vector<scalps::TranslationUnitExtractionResult> translation_units;
    for (const auto &command : database.commands) {
        translation_units.push_back(
            scalps::extract_translation_unit(database, command, query_service));
    }
    return scalps::compose_extraction_results(std::move(translation_units));
}

scalps::ExtractionResult test_parallel_extraction_identity(
    const scalps::LoadedCompilationDatabase &database,
    scalps::CompilerQueryService *query_service) {
    const auto expected = independently_extract(database, query_service);
    const auto sequential =
        scalps::extract_definitions(database, {}, query_service, 1);
    const auto parallel =
        scalps::extract_definitions(database, {}, query_service, 2);
    const auto oversized =
        scalps::extract_definitions(database, {}, query_service, 4);
    const auto automatic =
        scalps::extract_definitions(database, {}, query_service, 0);
    const auto repeated =
        scalps::extract_definitions(database, {}, query_service, 2);

    expect_equal(sequential, expected,
                 "sequential extraction matches independent composition");
    expect_equal(parallel, expected,
                 "parallel extraction preserves every result field");
    expect_equal(oversized, expected,
                 "worker counts above the command count preserve results");
    expect_equal(automatic, expected,
                 "automatic worker selection preserves results");
    expect_equal(repeated, parallel,
                 "repeated parallel extraction preserves result order");
    return sequential;
}

void test_parse_failure(const scalps::CompilationCommand &valid_command,
                        const fs::path &compiler,
                        const fs::path &project_root,
                        scalps::CompilerQueryService *query_service) {
    const auto fixture_directory = project_root / "tests/fixtures";
    const auto malformed = fixture_directory / "malformed.cxx";

    scalps::LoadedCompilationDatabase database;
    database.project_root = project_root;
    database.total_command_count = 2;
    database.commands.push_back(
        {project_root,
         malformed,
         "tests/fixtures/malformed.cxx",
         {compiler.string(), "-std=c++17", "-I" + fixture_directory.string(),
          "-c", malformed.string()},
         {}});
    database.commands.push_back(valid_command);

    std::vector<scalps::ExtractionProgress> sequential_progress;
    const auto sequential = scalps::extract_definitions(
        database,
        [&sequential_progress](const auto &update) {
            sequential_progress.push_back(update);
        },
        query_service, 1);
    std::vector<scalps::ExtractionProgress> parallel_progress;
    const auto result = scalps::extract_definitions(
        database,
        [&parallel_progress](const auto &update) {
            parallel_progress.push_back(update);
        },
        query_service, 2);
    const auto independently_composed =
        independently_extract(database, query_service);
    const auto ordered_progress = [&](const auto &progress) {
        return progress.size() == 2 && progress[0].translation_unit == 1 &&
               progress[0].translation_unit_count == 2 &&
               progress[0].project_file == "tests/fixtures/malformed.cxx" &&
               progress[1].translation_unit == 2 &&
               progress[1].translation_unit_count == 2 &&
               progress[1].project_file == valid_command.project_file;
    };
    expect(ordered_progress(sequential_progress) &&
               ordered_progress(parallel_progress),
           "sequential and parallel progress follow command order");
    expect_equal(sequential, independently_composed,
                 "sequential failed extraction matches independent units");
    expect_equal(result, independently_composed,
                 "parallel failed extraction matches independent units");
    expect(result.attempted_translation_units == 2 &&
               result.successful_translation_units == 1 &&
               result.failed_translation_units == 1,
           "processing continues after a malformed translation unit");
    expect(result.dependencies.size() == 1 &&
               result.dependencies.front().command_index == 1,
           "only successful translation units retain dependency inputs");
    expect(!result.appearances.empty() &&
               find_records(result, "fixture::malformedDefinition").empty(),
           "partial malformed records are discarded but valid records remain");
    expect(result.skipped_definitions == 0,
           "documented exclusions in successful translation units do not add "
           "fatal skips");
    expect(std::none_of(result.diagnostics.begin(), result.diagnostics.end(),
                        [](const auto &diagnostic) {
                            return diagnostic.translation_unit ==
                                       "tests/fixtures/malformed.cxx" &&
                                   diagnostic.issue !=
                                       scalps::ExtractionIssue::parse_failure;
                        }),
           "definition diagnostics from failed translation units are dropped");
    expect(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [](const auto &diagnostic) {
                           return diagnostic.issue ==
                                      scalps::ExtractionIssue::parse_failure &&
                                  diagnostic.file ==
                                      "tests/fixtures/malformed.cxx" &&
                                  diagnostic.line > 0 &&
                                  !diagnostic.message.empty();
                       }),
           "parse errors include a location and message");
}

void test_response_file_failure(
    const scalps::LoadedCompilationDatabase &fixture_database,
    scalps::CompilerQueryService *query_service) {
    auto database = fixture_database;
    const auto response_file =
        fs::current_path() / "scalps-recursive-response-test.rsp";
    write_file(response_file, "@" + response_file.string() + "\n");
    database.commands.front().arguments.insert(
        database.commands.front().arguments.begin() + 1,
        "@" + response_file.string());

    const auto sequential =
        scalps::extract_definitions(database, {}, query_service, 1);
    const auto result =
        scalps::extract_definitions(database, {}, query_service, 2);
    expect_equal(result, sequential,
                 "parallel response-file failure preserves ordered results");
    std::error_code ignored;
    fs::remove(response_file, ignored);
    expect(result.attempted_translation_units == 2 &&
               result.successful_translation_units == 1 &&
               result.failed_translation_units == 1,
           "response-file expansion failure does not stop sibling units");
    expect(result.dependencies.size() == 1 &&
               result.dependencies.front().command_index == 1 &&
               !result.appearances.empty(),
           "only the successful sibling retains extracted records and inputs");
    expect(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [](const auto &diagnostic) {
                           return diagnostic.issue ==
                                      scalps::ExtractionIssue::parse_failure &&
                                  diagnostic.translation_unit ==
                                      "tests/fixtures/definitions.cxx" &&
                                  diagnostic.message.find(
                                      "cannot expand response files") !=
                                      std::string::npos;
                       }),
           "response-file expansion failure is a clear unit diagnostic");
}

void test_unrepresentable_project_definition(
    const fs::path &compiler, const fs::path &project_root,
    scalps::CompilerQueryService *query_service) {
    const auto source = project_root / "tests/fixtures/unrepresentable.cxx";
    scalps::LoadedCompilationDatabase database;
    database.project_root = project_root;
    database.total_command_count = 1;
    database.commands.push_back(
        {project_root,
         source,
         "tests/fixtures/unrepresentable.cxx",
         {compiler.string(), "-std=c++17", "-c", source.string()},
         {}});

    const auto result = scalps::extract_definitions(database, {}, query_service);
    expect(result.successful_translation_units == 1 &&
               result.failed_translation_units == 0,
           "the unrepresentable fixture remains a valid translation unit");
    expect(find_records(result, "fixture::unexpectedlyUnrepresentable").empty(),
           "an unexpectedly unrepresentable project definition is not "
           "partially indexed");
    expect(result.skipped_definitions == 1 && result.exclusions.empty(),
           "an unexpectedly unrepresentable project definition remains "
           "fatal");
    expect(std::any_of(
               result.diagnostics.begin(), result.diagnostics.end(),
               [](const auto &diagnostic) {
                   return diagnostic.issue ==
                              scalps::ExtractionIssue::unrepresentable_source &&
                          diagnostic.file ==
                              "tests/fixtures/unrepresentable.cxx";
               }),
           "the fatal skipped definition has a project-file diagnostic");
}

void test_external_macro_prefix(const fs::path &compiler,
                                const fs::path &project_root,
                                scalps::CompilerQueryService *query_service) {
    const auto external_directory =
        fs::temp_directory_path() / "scalps-external-macro-prefix";
    fs::create_directories(external_directory);
    write_file(external_directory / "external_macro_prefix.hxx",
               "#define EXTERNAL_RETURN_TYPE int\n");

    const auto source =
        project_root / "tests/fixtures/external_macro_prefix.cxx";
    scalps::LoadedCompilationDatabase database;
    database.project_root = project_root;
    database.total_command_count = 1;
    database.commands.push_back(
        {project_root,
         source,
         "tests/fixtures/external_macro_prefix.cxx",
         {compiler.string(), "-std=c++17", "-I" + external_directory.string(),
          "-c", source.string()},
         {}});

    const auto result = scalps::extract_definitions(database, {}, query_service);
    const auto &record = find_one(result, "fixture::externallyMacroPrefixed");
    expect(record.source_range.file ==
                   "tests/fixtures/external_macro_prefix.cxx" &&
               source_text(record, project_root)
                       .rfind("EXTERNAL_RETURN_TYPE", 0) == 0,
           "a function prefixed by an external macro is indexed from its "
           "project expansion");
    expect(result.skipped_definitions == 0,
           "the external macro prefix does not create a fatal skip");
    expect(result.dependencies.size() == 1 &&
               std::find(result.dependencies.front().files.begin(),
                         result.dependencies.front().files.end(),
                         external_directory / "external_macro_prefix.hxx") !=
                   result.dependencies.front().files.end(),
           "external included headers are captured as dependencies");
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 5,
           "expected compile_commands, project root, compiler, and "
           "query-driver arguments");
    const fs::path compile_commands = fs::absolute(argv[1]);
    const fs::path project_root = fs::absolute(argv[2]);
    const fs::path compiler = fs::absolute(argv[3]);
    const fs::path query_driver = fs::absolute(argv[4]);

    // Authorize the build's resolved compiler so wrapper-injected system
    // includes and targets are available under Nix and similar environments.
    scalps::CompilerQueryService query_service(
        {scalps::parse_query_driver_pattern(query_driver.string())});

    const auto database = fixture_database(compile_commands, project_root);
    test_translation_unit_extraction(database, &query_service);
    const auto result =
        test_parallel_extraction_identity(database, &query_service);
    test_written_definitions(result, project_root);
    test_merged_definitions(result);

    test_parse_failure(database.commands.front(), compiler, project_root,
                       &query_service);
    test_response_file_failure(database, &query_service);
    test_unrepresentable_project_definition(compiler, project_root,
                                            &query_service);
    test_external_macro_prefix(compiler, project_root, &query_service);
}
