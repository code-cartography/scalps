#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <initializer_list>
#include <optional>

#include "scalps/index_manifest.hxx"
#include "scalps/indexing.hxx"
#include "scalps/compilation_database.hxx"
#include "scalps/definition.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/extraction.hxx"
#include "scalps/merge.hxx"
#include "scalps/query_driver.hxx"
#include "scalps/search.hxx"
#include "scalps/storage.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "indexing test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "test file can be opened");
    output << contents;
    expect(output.good(), "test file can be written");
}

void write_executable(const fs::path &path, std::string_view contents) {
    write_file(path, contents);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                              fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec);
}

std::string_view g_resource_directory;

scalps::TranslationUnitInput
make_provenance(const scalps::CompilationCommand &command,
                scalps::CompilerQueryService *query_service = nullptr) {
    scalps::TranslationUnitInput unit;
    unit.project_file = command.project_file;
    const auto prepared = scalps::prepare_compilation_command(
        command, query_service, g_resource_directory);
    scalps::apply_command_provenance(unit, command, prepared);
    return unit;
}

std::string shell_quote(const fs::path &path) {
    return "'" + path.string() + "'";
}

std::string make_query_driver_script(const fs::path &log_file,
                                     const std::string &target,
                                     const std::vector<fs::path> &includes,
                                     const fs::path &builtin_include) {
    std::string script = "#!/bin/sh\n";
    script += "printf '%s\\n' \"$0 $*\" >> " + shell_quote(log_file) + "\n";
    script += "for arg in \"$@\"; do\n";
    script += "  if [ \"$arg\" = '-print-file-name=include' ]; then\n";
    script += "    printf '%s\\n' " + shell_quote(builtin_include) + "\n";
    script += "    exit 0\n";
    script += "  fi\n";
    script += "done\n";
    script += "cat <<'EOF'\n";
    script += "Target: " + target + "\n";
    script += "#include <...> search starts here:\n";
    for (const auto &include : includes) {
        script += " " + include.string() + "\n";
    }
    script += " " + builtin_include.string() + "\n";
    script += "End of search list.\n";
    script += "EOF\n";
    script += "exit 0\n";
    return script;
}

void test_completeness() {
    scalps::LoadedCompilationDatabase database;
    scalps::ExtractionResult extraction;
    scalps::MergeResult merge;

    expect(scalps::indexing_is_complete(database, extraction, merge),
           "an error-free result is complete");

    database.external_source_count = 1;
    expect(scalps::indexing_is_complete(database, extraction, merge),
           "an intentionally external command does not make the index "
           "incomplete");
    database.invalid_command_count = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "an invalid command makes the index incomplete");
    database.invalid_command_count = 0;
    database.missing_source_count = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a missing project source makes the index incomplete");
    database.missing_source_count = 0;

    extraction.failed_translation_units = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a parse failure makes the index incomplete");
    extraction.failed_translation_units = 0;
    extraction.excluded_macro_generated_definitions = 1;
    extraction.exclusions.push_back({});
    expect(scalps::indexing_is_complete(database, extraction, merge),
           "an intentional macro exclusion keeps the index complete");
    extraction.skipped_definitions = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a skipped definition makes the index incomplete");
    extraction.skipped_definitions = 0;

    merge.conflicting_definitions = 1;
    expect(!scalps::indexing_is_complete(database, extraction, merge),
           "a merge conflict makes the index incomplete");
}

scalps::DefinitionRecord make_definition(std::string qualified_name,
                                         std::string unqualified_name) {
    scalps::DefinitionRecord definition;
    definition.qualified_name = std::move(qualified_name);
    definition.unqualified_name = std::move(unqualified_name);
    definition.identifier_tokens = {"stale", "tokens"};
    return definition;
}

void test_identifier_tokens() {
    std::vector<scalps::DefinitionRecord> definitions;
    definitions.push_back(
        make_definition("fixture::Editor::setWrapMode", "setWrapMode"));
    definitions.push_back(
        make_definition("fixture::HTTPServer::set_TLSMode2", "set_TLSMode2"));
    definitions.push_back(
        make_definition("fixture::Editor::operator()", "operator()"));
    definitions.push_back(
        make_definition("fixture::repeatRepeat", "repeatRepeat"));
    const auto originals = definitions;

    scalps::populate_identifier_tokens(definitions);

    expect(definitions[0].identifier_tokens ==
               std::vector<std::string>(
                   {"fixture", "editor", "set", "wrap", "mode"}),
           "qualified CamelCase names retain qualifier order");
    expect(definitions[1].identifier_tokens ==
               std::vector<std::string>(
                   {"fixture", "http", "server", "set", "tls", "mode", "2"}),
           "acronym, snake-case, and digit boundaries use shared analysis");
    expect(
        definitions[2].identifier_tokens ==
            std::vector<std::string>({"fixture", "editor", "operator", "()"}),
        "operator names retain the overloaded operator token");
    expect(definitions[3].identifier_tokens ==
               std::vector<std::string>({"fixture", "repeat", "repeat"}),
           "identifier token repetitions are retained");

    for (std::size_t index = 0; index < definitions.size(); ++index) {
        auto expected = originals[index];
        expected.identifier_tokens = definitions[index].identifier_tokens;
        expect(definitions[index] == expected,
               "token population preserves record order and other fields");
    }
}

void test_input_manifest_records_command_and_file_identity() {
    scalps::IndexInputManifest manifest;
    scalps::TranslationUnitInput unit;
    unit.project_file = "src/editor.cxx";
    unit.command_hash = "sha256:command";
    unit.effective_command_hash = "sha256:effective";
    unit.dependencies = {
        {scalps::InputPathKind::project, "include/editor.hxx", "sha256:header"},
        {scalps::InputPathKind::external, "/usr/include/stddef.h",
         "sha256:system"}};
    manifest.translation_units.push_back(std::move(unit));

    const auto copy = manifest;
    expect(copy == manifest,
           "an input manifest retains commands and dependency identities");
    expect(copy.version == scalps::current_input_manifest_version,
           "a new manifest uses the current manifest version");
    expect(copy.translation_units.front().effective_command_hash ==
               "sha256:effective",
           "an input manifest retains effective command hashes");
}

void test_make_input_manifest(const fs::path &directory) {
    fs::create_directories(directory / "include");
    const auto source = directory / "editor.cxx";
    const auto header = directory / "include/editor.hxx";
    const auto response = directory / "arguments.rsp";
    write_file(source, "#include \"include/editor.hxx\"\n");
    write_file(header, "struct Editor {};\n");
    write_file(response, "-DEDITOR_MODE=1\n");

    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands.push_back(
        {directory,
         source,
         "editor.cxx",
         {"clang++", "@arguments.rsp", "-Iinclude", "-c", source.string()},
         {}});
    database.commands.push_back(database.commands.front());
    scalps::ExtractionResult extraction;
    extraction.dependencies.push_back({0, {source, header}});
    extraction.dependencies.push_back({1, {source, header}});

    const auto manifest = scalps::make_input_manifest(database, extraction);
    expect(manifest.translation_units.size() == 1,
           "an exact duplicate command produces one manifest entry");
    const auto &input = manifest.translation_units.front();
    expect(input.project_file == "editor.cxx" &&
               input.command_hash ==
                   scalps::compilation_command_hash(database.commands.front()),
           "the manifest identifies the normalized compilation command");
    expect(!input.effective_command_hash.empty() &&
               input.effective_command_hash.rfind("sha256:", 0) == 0 &&
               input.query_protocol_version == 0 &&
               input.resolved_driver.empty() &&
               input.query_configuration_hash.empty(),
           "unqueried manifests store effective hashes without query "
           "provenance");
    expect(input.dependencies.size() == 3 &&
               std::any_of(input.dependencies.begin(), input.dependencies.end(),
                           [](const auto &entry) {
                               return entry.path == "arguments.rsp";
                           }),
           "the manifest includes response files with project dependencies");
    expect(input.dependencies[0].content_hash.rfind("sha256:", 0) == 0,
           "dependency identities use content hashes");

    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:test";
    const auto fresh =
        scalps::check_index_freshness(identity, manifest, database);
    expect(fresh.freshness == scalps::IndexFreshness::fresh &&
               fresh.reasons.empty(),
           "an exact duplicate current command matches one stored identity");
    write_file(response, "-DEDITOR_MODE=2\n");
    const auto stale =
        scalps::check_index_freshness(identity, manifest, database);
    expect(stale.freshness == scalps::IndexFreshness::stale &&
               std::any_of(stale.reasons.begin(), stale.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                          scalps::InvalidationReasonKind::
                                              dependency_changed &&
                                      reason.path == "arguments.rsp";
                           }),
           "changed response-file content makes the command stale");
}

void test_make_translation_unit_artifacts(const fs::path &directory) {
    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands = {
        {directory,
         directory / "editor.cxx",
         "editor.cxx",
         {"clang++", "-DFIRST", "-c", "editor.cxx"},
         {}},
        {directory,
         directory / "editor.cxx",
         "editor.cxx",
         {"clang++", "-DSECOND", "-c", "editor.cxx"},
         {}},
    };
    scalps::ExtractionResult extraction;
    extraction.dependencies = {{0, {}}, {1, {}}};
    auto first = make_definition("fixture::first", "first");
    first.usr = "usr-first";
    first.source_range.file = "editor.cxx";
    auto second = make_definition("fixture::second", "second");
    second.usr = "usr-second";
    second.source_range.file = "editor.cxx";
    extraction.appearances = {
        {"editor.cxx", first, 0},
        {"editor.cxx", second, 1},
    };

    const auto manifest = scalps::make_input_manifest(database, extraction);
    const auto artifacts = scalps::make_translation_unit_artifacts(
        database, extraction, manifest);
    expect(artifacts.size() == 2 &&
               artifacts[0].command_hash != artifacts[1].command_hash,
           "distinct commands for one source produce separate artifacts");
    expect(artifacts[0].appearances ==
                   std::vector<scalps::DefinitionRecord>{first} &&
               artifacts[1].appearances ==
                   std::vector<scalps::DefinitionRecord>{second},
           "each raw appearance retains its compile-command owner");

    const auto reopened =
        scalps::appearances_from_translation_unit_artifacts(artifacts);
    auto expected_appearances = extraction.appearances;
    expected_appearances[0].translation_unit +=
        " [" + artifacts[0].command_hash + "]";
    expected_appearances[1].translation_unit +=
        " [" + artifacts[1].command_hash + "]";
    expect(reopened == expected_appearances,
           "stored-form appearances recover merge inputs with distinct "
           "command contributors");
}

void test_exact_duplicate_translation_unit_artifacts(
    const fs::path &directory) {
    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands.push_back(
        {directory,
         directory / "editor.cxx",
         "editor.cxx",
         {"clang++", "-c", "editor.cxx"},
         {}});
    database.commands.push_back(database.commands.front());

    auto definition = make_definition("fixture::duplicate", "duplicate");
    definition.usr = "usr-duplicate";
    definition.source_range.file = "editor.cxx";

    scalps::ExtractionResult extraction;
    extraction.dependencies = {{0, {}}, {1, {}}};
    extraction.appearances = {
        {"editor.cxx", definition, 0},
        {"editor.cxx", definition, 1},
    };
    const auto manifest = scalps::make_input_manifest(database, extraction);
    const auto artifacts = scalps::make_translation_unit_artifacts(
        database, extraction, manifest);
    expect(artifacts.size() == 1 &&
               artifacts.front().appearances ==
                   std::vector<scalps::DefinitionRecord>{definition},
           "exact duplicate commands store the first successful result once");

    auto full_merge = scalps::merge_definitions(extraction.appearances);
    auto stored_merge = scalps::merge_definitions(
        scalps::appearances_from_translation_unit_artifacts(artifacts));
    scalps::populate_identifier_tokens(full_merge.definitions);
    scalps::populate_identifier_tokens(stored_merge.definitions);
    expect(full_merge.definitions == stored_merge.definitions,
           "collapsed exact duplicate artifacts reproduce the full merge");

    extraction.dependencies = {{1, {}}};
    extraction.appearances = {{"editor.cxx", definition, 1}};
    const auto later_manifest =
        scalps::make_input_manifest(database, extraction);
    const auto later_artifacts = scalps::make_translation_unit_artifacts(
        database, extraction, later_manifest);
    expect(later_artifacts.size() == 1 &&
               later_artifacts.front().appearances ==
                   std::vector<scalps::DefinitionRecord>{definition},
           "a successful later duplicate retains its raw appearances");
}

void test_freshness_check(const fs::path &directory) {
    fs::create_directories(directory / "include");
    const auto source = directory / "editor.cxx";
    const auto header = directory / "include/editor.hxx";
    write_file(source, "#include \"include/editor.hxx\"\n");
    write_file(header, "struct Editor {};\n");

    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands.push_back(
        {directory,
         source,
         "editor.cxx",
         {"clang++", "-Iinclude", "-c", source.string()},
         {}});
    scalps::ExtractionResult extraction;
    extraction.dependencies.push_back({0, {source, header}});
    const auto manifest = scalps::make_input_manifest(database, extraction);
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:test";

    const auto fresh =
        scalps::check_index_freshness(identity, manifest, database);
    expect(fresh.freshness == scalps::IndexFreshness::fresh &&
               fresh.reasons.empty(),
           "unchanged commands and dependencies are fresh");

    write_file(header, "struct Editor { int mode; };\n");
    const auto stale =
        scalps::check_index_freshness(identity, manifest, database);
    const std::vector<scalps::AffectedTranslationUnit> expected_affected{
        {"editor.cxx", manifest.translation_units.front().command_hash}};
    expect(stale.freshness == scalps::IndexFreshness::stale &&
               stale.affected_translation_units == expected_affected &&
               stale.reasons.size() == 1 &&
               stale.reasons.front().kind ==
                   scalps::InvalidationReasonKind::dependency_changed,
           "a changed header makes its translation unit stale");

    auto changed_database = database;
    changed_database.commands.front().arguments.push_back("-DCHANGED");
    const auto changed_command =
        scalps::check_index_freshness(identity, manifest, changed_database);
    expect(changed_command.freshness == scalps::IndexFreshness::stale &&
               changed_command.reasons.front().kind ==
                   scalps::InvalidationReasonKind::command_changed,
           "a changed compilation command makes its translation unit stale");

    write_file(header, "struct Editor {};\n");
    auto incompatible = manifest;
    ++incompatible.version;
    const auto unknown =
        scalps::check_index_freshness(identity, incompatible, database);
    expect(unknown.freshness == scalps::IndexFreshness::unknown,
           "an incompatible manifest has unknown freshness");

    auto unavailable = manifest;
    unavailable.version = 0;
    const auto unavailable_result =
        scalps::check_index_freshness(identity, unavailable, database);
    expect(unavailable_result.freshness == scalps::IndexFreshness::unknown &&
               unavailable_result.reasons.front().kind ==
                   scalps::InvalidationReasonKind::manifest_unavailable,
           "a missing manifest version has unknown freshness");

    auto ranking_identity = identity;
    ++ranking_identity.ranking_configuration_version;
    const auto ranking_changed =
        scalps::check_index_freshness(ranking_identity, manifest, database);
    expect(
        ranking_changed.freshness == scalps::IndexFreshness::stale &&
            ranking_changed.affected_translation_units.empty() &&
            ranking_changed.reasons.front().kind ==
                scalps::InvalidationReasonKind::ranking_configuration_changed,
        "a ranking configuration change requires reindexing");

    auto added_database = database;
    auto added_command = database.commands.front();
    added_command.file = directory / "second.cxx";
    added_command.project_file = "second.cxx";
    added_command.arguments.back() = added_command.file.string();
    write_file(added_command.file, "void second() {}\n");
    added_database.commands.push_back(std::move(added_command));
    const auto added =
        scalps::check_index_freshness(identity, manifest, added_database);
    expect(added.freshness == scalps::IndexFreshness::stale &&
               added.reasons.back().kind ==
                   scalps::InvalidationReasonKind::command_added,
           "an added compilation command makes the index stale");

    auto removed_database = database;
    removed_database.commands.clear();
    const auto removed =
        scalps::check_index_freshness(identity, manifest, removed_database);
    expect(removed.freshness == scalps::IndexFreshness::stale &&
               removed.reasons.front().kind ==
                   scalps::InvalidationReasonKind::command_removed,
           "a removed compilation command makes the index stale");

    fs::remove(header);
    const auto missing =
        scalps::check_index_freshness(identity, manifest, database);
    expect(missing.freshness == scalps::IndexFreshness::stale &&
               missing.reasons.front().kind ==
                   scalps::InvalidationReasonKind::dependency_missing,
           "a removed dependency makes its translation unit stale");

    write_file(header, "struct Editor {};\n");
    auto module_database = database;
    module_database.commands.front().arguments.push_back("-fmodules");
    const auto module_manifest =
        scalps::make_input_manifest(module_database, extraction);
    const auto unsupported = scalps::check_index_freshness(
        identity, module_manifest, module_database);
    expect(
        unsupported.freshness == scalps::IndexFreshness::unknown &&
            unsupported.reasons.front().kind ==
                scalps::InvalidationReasonKind::unsupported_dependency_inputs,
        "module inputs prevent an unreliable fresh result");
}

void test_duplicate_translation_unit_commands(const fs::path &directory) {
    fs::create_directories(directory / "include");
    const auto source = directory / "duplicate.cxx";
    const auto header = directory / "include/duplicate.hxx";
    write_file(source, "#include \"include/duplicate.hxx\"\n");
    write_file(header, "struct Duplicate {};\n");

    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands.push_back({directory,
                                 source,
                                 "duplicate.cxx",
                                 {"clang++", "-DFIRST", "-c", source.string()},
                                 {}});
    database.commands.push_back({directory,
                                 source,
                                 "duplicate.cxx",
                                 {"clang++", "-DSECOND", "-c", source.string()},
                                 {}});
    scalps::ExtractionResult extraction;
    extraction.dependencies.push_back({0, {source, header}});
    extraction.dependencies.push_back({1, {source, header}});
    const auto manifest = scalps::make_input_manifest(database, extraction);
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:test";

    write_file(header, "struct Duplicate { int value; };\n");
    const auto stale =
        scalps::check_index_freshness(identity, manifest, database);
    expect(stale.freshness == scalps::IndexFreshness::stale &&
               stale.affected_translation_units.size() == 2 &&
               stale.affected_translation_units[0].project_file ==
                   "duplicate.cxx" &&
               stale.affected_translation_units[1].project_file ==
                   "duplicate.cxx" &&
               stale.affected_translation_units[0].command_hash !=
                   stale.affected_translation_units[1].command_hash,
           "duplicate source commands remain distinct affected units");
}

scalps::CompilationCommand test_command(const fs::path &directory,
                                        std::string project_file,
                                        std::string option) {
    return {directory,
            directory / project_file,
            std::move(project_file),
            {"clang++", std::move(option), "-c"},
            {}};
}

scalps::TranslationUnitIdentity command_identity(
    const scalps::CompilationCommand &command) {
    return {command.project_file, scalps::compilation_command_hash(command)};
}

void test_incremental_update_classification(const fs::path &directory) {
    const auto reusable = test_command(directory, "reusable.cxx", "-DONE");
    const auto affected = test_command(directory, "affected.cxx", "-DONE");
    const auto old_changed = test_command(directory, "changed.cxx", "-DOLD");
    const auto new_changed = test_command(directory, "changed.cxx", "-DNEW");
    const auto removed = test_command(directory, "removed.cxx", "-DONE");
    const auto added = test_command(directory, "added.cxx", "-DONE");

    scalps::IndexInputManifest manifest;
    for (const auto *command :
         {&reusable, &affected, &old_changed, &removed}) {
        const auto identity = command_identity(*command);
        scalps::TranslationUnitInput unit;
        unit.project_file = identity.project_file;
        unit.command_hash = identity.command_hash;
        unit.effective_command_hash = identity.command_hash;
        manifest.translation_units.push_back(std::move(unit));
    }
    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands = {reusable, affected, new_changed, added, reusable};

    const auto plan = scalps::classify_incremental_update(
        manifest, database, {command_identity(affected)});
    expect(plan.reusable ==
               std::vector<scalps::TranslationUnitIdentity>{
                   command_identity(reusable)},
           "unchanged commands are reusable and exact duplicates collapse");
    expect(plan.reextract ==
               std::vector<scalps::TranslationUnitIdentity>{
                   command_identity(affected)},
           "an affected unchanged command requires re-extraction");
    expect(plan.changed ==
               std::vector<scalps::ChangedTranslationUnit>{
                   {command_identity(old_changed),
                    command_identity(new_changed)}},
           "a source with a new command retains its old and current identity");
    expect(plan.removed ==
               std::vector<scalps::TranslationUnitIdentity>{
                   command_identity(removed)} &&
               plan.added ==
                   std::vector<scalps::TranslationUnitIdentity>{
                       command_identity(added)},
           "removed and added commands are classified independently");
}

void test_distinct_commands_for_one_source(const fs::path &directory) {
    const auto retained = test_command(directory, "same.cxx", "-DFIRST");
    const auto old_changed = test_command(directory, "same.cxx", "-DSECOND");
    const auto new_changed = test_command(directory, "same.cxx", "-DTHIRD");
    scalps::IndexInputManifest manifest;
    for (const auto *command : {&old_changed, &retained}) {
        manifest.translation_units.push_back(make_provenance(*command));
    }
    scalps::LoadedCompilationDatabase database;
    database.commands = {retained, new_changed};

    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:test";
    const auto freshness =
        scalps::check_index_freshness(identity, manifest, database);
    const std::vector<scalps::AffectedTranslationUnit> expected_affected{
        command_identity(new_changed)};
    expect(freshness.freshness == scalps::IndexFreshness::stale &&
               freshness.affected_translation_units == expected_affected &&
               freshness.reasons.size() == 1 &&
               freshness.reasons.front().kind ==
                   scalps::InvalidationReasonKind::command_changed,
           "freshness retains an exact same-source command before pairing "
           "the replacement");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = manifest;
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    const std::vector<scalps::TranslationUnitIdentity> expected_reusable{
        command_identity(retained)};
    const std::vector<scalps::ChangedTranslationUnit> expected_changed{
        {command_identity(old_changed), command_identity(new_changed)}};
    expect(plan.kind == scalps::IndexUpdateKind::incremental &&
               plan.incremental.reusable == expected_reusable &&
               plan.incremental.changed == expected_changed,
           "distinct commands for one source remain separate plan entries");
}

scalps::PriorIndexPlanningInput ready_prior(
    const std::vector<scalps::CompilationCommand> &commands) {
    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity.compilation_database_hash = "sha256:test";
    for (const auto &command : commands) {
        prior.manifest.translation_units.push_back(make_provenance(command));
    }
    return prior;
}

void test_update_decisions(const fs::path &directory) {
    const auto first = test_command(directory, "first.cxx", "-DFIRST");
    const auto second = test_command(directory, "second.cxx", "-DSECOND");
    scalps::LoadedCompilationDatabase database;
    database.commands = {first, second};
    const auto prior = ready_prior(database.commands);
    scalps::FreshnessResult fresh;
    fresh.freshness = scalps::IndexFreshness::fresh;

    const auto no_op =
        scalps::make_index_update_plan(prior, database, fresh);
    expect(no_op.kind == scalps::IndexUpdateKind::no_op &&
               no_op.incremental.reusable.size() == 2,
           "a fresh compatible index produces a no-op plan");

    const auto forced =
        scalps::make_index_update_plan(prior, database, fresh, true);
    expect(forced.kind == scalps::IndexUpdateKind::full_rebuild &&
               forced.full_rebuild_reasons ==
                   std::vector<scalps::FullRebuildReason>{
                       scalps::FullRebuildReason::forced} &&
               forced.incremental.reusable.empty(),
           "a forced plan ignores reusable translation-unit artifacts");

    auto shared_input_changed = fresh;
    shared_input_changed.freshness = scalps::IndexFreshness::stale;
    shared_input_changed.affected_translation_units = {
        command_identity(first), command_identity(second)};
    shared_input_changed.reasons.push_back(
        {scalps::InvalidationReasonKind::dependency_changed, "first.cxx",
         "shared.hxx", "input content changed"});
    const auto shared_update = scalps::make_index_update_plan(
        prior, database, shared_input_changed);
    expect(shared_update.kind == scalps::IndexUpdateKind::incremental &&
               shared_update.incremental.reextract.size() == 2 &&
               shared_update.incremental.reusable.empty(),
           "a shared changed dependency re-extracts every affected command");

    auto extractor_prior = prior;
    --extractor_prior.identity.extractor_version;
    auto extractor_freshness = fresh;
    extractor_freshness.freshness = scalps::IndexFreshness::stale;
    extractor_freshness.reasons.push_back(
        {scalps::InvalidationReasonKind::extractor_changed, {}, {},
         "extractor changed"});
    const auto extractor_update = scalps::make_index_update_plan(
        extractor_prior, database, extractor_freshness);
    expect(extractor_update.kind == scalps::IndexUpdateKind::incremental &&
               extractor_update.incremental.reextract.size() == 2 &&
               extractor_update.incremental.reusable.empty(),
           "an extractor change re-extracts every current command");

    auto ranking_prior = prior;
    ++ranking_prior.identity.ranking_configuration_version;
    const auto ranking_freshness = scalps::check_index_freshness(
        ranking_prior.identity, ranking_prior.manifest, database);
    const auto ranking_update = scalps::make_index_update_plan(
        ranking_prior, database, ranking_freshness);
    expect(ranking_update.kind == scalps::IndexUpdateKind::incremental &&
               ranking_update.rebuild_derived_rows &&
               ranking_update.incremental.reusable.size() == 2 &&
               ranking_update.incremental.reextract.empty(),
           "a ranking change rebuilds derived rows without extraction");

    const auto reusable = test_command(directory, "reusable.cxx", "-DONE");
    const auto old_changed =
        test_command(directory, "changed.cxx", "-DOLD");
    const auto new_changed =
        test_command(directory, "changed.cxx", "-DNEW");
    const auto removed = test_command(directory, "removed.cxx", "-DONE");
    const auto added = test_command(directory, "added.cxx", "-DONE");
    const auto mixed_prior =
        ready_prior({reusable, old_changed, removed});
    auto mixed_database = database;
    mixed_database.commands = {reusable, new_changed, added};
    const auto mixed_freshness = scalps::check_index_freshness(
        mixed_prior.identity, mixed_prior.manifest, mixed_database);
    const auto mixed_update = scalps::make_index_update_plan(
        mixed_prior, mixed_database, mixed_freshness);
    const std::vector<scalps::TranslationUnitIdentity> expected_reusable{
        command_identity(reusable)};
    const std::vector<scalps::ChangedTranslationUnit> expected_changed{
        {command_identity(old_changed), command_identity(new_changed)}};
    const std::vector<scalps::TranslationUnitIdentity> expected_removed{
        command_identity(removed)};
    const std::vector<scalps::TranslationUnitIdentity> expected_added{
        command_identity(added)};
    expect(mixed_update.kind == scalps::IndexUpdateKind::incremental &&
               mixed_update.incremental.reusable == expected_reusable &&
               mixed_update.incremental.changed == expected_changed &&
               mixed_update.incremental.removed == expected_removed &&
               mixed_update.incremental.added == expected_added,
           "the planner carries mixed command changes into an incremental "
           "update");
}

void test_full_rebuild_fallbacks(const fs::path &directory) {
    const auto command = test_command(directory, "source.cxx", "-DONE");
    scalps::LoadedCompilationDatabase database;
    database.commands = {command};
    const auto ready = ready_prior(database.commands);
    scalps::FreshnessResult fresh;
    fresh.freshness = scalps::IndexFreshness::fresh;

    const auto expect_fallback = [&](scalps::PriorIndexPlanningInput prior,
                                     scalps::LoadedCompilationDatabase current,
                                     scalps::FreshnessResult freshness,
                                     scalps::FullRebuildReason reason,
                                     std::string_view message) {
        const auto plan = scalps::make_index_update_plan(
            prior, current, freshness);
        expect(plan.kind == scalps::IndexUpdateKind::full_rebuild &&
                   std::find(plan.full_rebuild_reasons.begin(),
                             plan.full_rebuild_reasons.end(),
                             reason) != plan.full_rebuild_reasons.end(),
               message);
    };

    for (const auto entry : {
             std::pair{scalps::PriorIndexState::absent,
                       scalps::FullRebuildReason::prior_index_absent},
             std::pair{scalps::PriorIndexState::schema_incompatible,
                       scalps::FullRebuildReason::schema_incompatible},
             std::pair{scalps::PriorIndexState::artifacts_incompatible,
                       scalps::FullRebuildReason::artifacts_incompatible},
             std::pair{scalps::PriorIndexState::suspect,
                       scalps::FullRebuildReason::prior_index_suspect},
         }) {
        auto prior = ready;
        prior.state = entry.first;
        expect_fallback(prior, database, fresh, entry.second,
                        "an unusable prior index requires a full rebuild");
    }

    auto wrong_schema = ready;
    --wrong_schema.identity.schema_version;
    expect_fallback(wrong_schema, database, fresh,
                    scalps::FullRebuildReason::schema_incompatible,
                    "an incompatible identity schema requires a full rebuild");

    auto missing_manifest = ready;
    missing_manifest.manifest.version = 0;
    expect_fallback(missing_manifest, database, fresh,
                    scalps::FullRebuildReason::manifest_unavailable,
                    "an unavailable manifest requires a full rebuild");
    auto incompatible_manifest = ready;
    ++incompatible_manifest.manifest.version;
    expect_fallback(incompatible_manifest, database, fresh,
                    scalps::FullRebuildReason::manifest_incompatible,
                    "an incompatible manifest requires a full rebuild");

    auto incomplete_database = database;
    incomplete_database.invalid_command_count = 1;
    expect_fallback(ready, incomplete_database, fresh,
                    scalps::FullRebuildReason::current_inputs_incomplete,
                    "incomplete current inputs require a full rebuild");

    for (const auto entry : {
             std::pair{scalps::InvalidationReasonKind::dependency_unreadable,
                       scalps::FullRebuildReason::dependency_unreadable},
             std::pair{
                 scalps::InvalidationReasonKind::unsupported_dependency_inputs,
                 scalps::FullRebuildReason::unsupported_dependency_inputs},
             std::pair{scalps::InvalidationReasonKind::query_authorization_missing,
                       scalps::FullRebuildReason::query_authorization_missing},
             std::pair{scalps::InvalidationReasonKind::query_failed,
                       scalps::FullRebuildReason::query_failed},
         }) {
        scalps::FreshnessResult unknown;
        unknown.freshness = scalps::IndexFreshness::unknown;
        unknown.reasons.push_back({entry.first, {}, {}, "cannot check input"});
        expect_fallback(ready, database, unknown, entry.second,
                        "an unchecked input requires a full rebuild");
    }

    scalps::FreshnessResult unexplained;
    unexplained.freshness = scalps::IndexFreshness::unknown;
    expect_fallback(ready, database, unexplained,
                    scalps::FullRebuildReason::freshness_unknown,
                    "unexplained unknown freshness requires a full rebuild");
}

void test_query_configuration_freshness(const fs::path &directory) {
    fs::remove_all(directory);
    fs::create_directories(directory / "include-a");
    fs::create_directories(directory / "include-b");
    fs::create_directories(directory / "builtin");
    write_file(directory / "include-a/hidden.hxx", "struct HiddenA {};\n");
    write_file(directory / "include-b/hidden.hxx", "struct HiddenB {};\n");
    write_file(directory / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(directory / "first.cxx", "int first() { return 1; }\n");
    write_file(directory / "second.cxx", "int second() { return 2; }\n");

    const auto log = directory / "driver.log";
    const auto driver = directory / "fake-driver";
    write_executable(driver,
                     make_query_driver_script(
                         log, "x86_64-unknown-linux-gnu",
                         {directory / "include-a"}, directory / "builtin"));

    scalps::CompilationCommand first{
        directory,
        directory / "first.cxx",
        "first.cxx",
        {driver.string(), "-std=c++17", "-c", "first.cxx"},
        {}};
    scalps::CompilationCommand second{
        directory,
        directory / "second.cxx",
        "second.cxx",
        {driver.string(), "-std=c++17", "-c", "second.cxx"},
        {}};

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    scalps::IndexInputManifest manifest;
    manifest.translation_units.push_back(make_provenance(first, &service));
    manifest.translation_units.push_back(make_provenance(second, &service));
    expect(manifest.translation_units[0].query_protocol_version ==
               scalps::compiler_query_protocol_version &&
               !manifest.translation_units[0].query_configuration_hash.empty() &&
               manifest.translation_units[0].query_configuration_hash ==
                   manifest.translation_units[1].query_configuration_hash,
           "queried units share a configuration hash for one driver result");

    scalps::LoadedCompilationDatabase database;
    database.project_root = directory;
    database.commands = {first, second};
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:query-test";

    const auto fresh =
        scalps::check_index_freshness(identity, manifest, database, &service);
    expect(fresh.freshness == scalps::IndexFreshness::fresh &&
               fresh.reasons.empty(),
           "unchanged query configuration remains fresh");

    const auto without_auth =
        scalps::check_index_freshness(identity, manifest, database, nullptr);
    expect(without_auth.freshness == scalps::IndexFreshness::unknown &&
               std::any_of(without_auth.reasons.begin(),
                           without_auth.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                      scalps::InvalidationReasonKind::
                                          query_authorization_missing;
                           }),
           "a queried index without authorization has unknown freshness");
    scalps::PriorIndexPlanningInput queried_prior;
    queried_prior.state = scalps::PriorIndexState::ready;
    queried_prior.identity = identity;
    queried_prior.manifest = manifest;
    const auto missing_auth_plan =
        scalps::make_index_update_plan(queried_prior, database, without_auth);
    expect(missing_auth_plan.kind == scalps::IndexUpdateKind::full_rebuild &&
               std::find(missing_auth_plan.full_rebuild_reasons.begin(),
                         missing_auth_plan.full_rebuild_reasons.end(),
                         scalps::FullRebuildReason::
                             query_authorization_missing) !=
                   missing_auth_plan.full_rebuild_reasons.end(),
           "missing query authorization refuses a silent unqueried rebuild");

    auto changed_database = database;
    changed_database.commands[0].arguments.insert(
        changed_database.commands[0].arguments.begin() + 2, "-Wall");
    const auto changed_without_auth = scalps::check_index_freshness(
        identity, manifest, changed_database, nullptr);
    expect(changed_without_auth.freshness ==
                   scalps::IndexFreshness::unknown &&
               std::any_of(changed_without_auth.reasons.begin(),
                           changed_without_auth.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                      scalps::InvalidationReasonKind::
                                          query_authorization_missing;
                           }),
           "a changed queried command still requires query authorization");
    const auto changed_without_auth_plan = scalps::make_index_update_plan(
        queried_prior, changed_database, changed_without_auth);
    expect(changed_without_auth_plan.kind ==
                   scalps::IndexUpdateKind::full_rebuild &&
               std::find(
                   changed_without_auth_plan.full_rebuild_reasons.begin(),
                   changed_without_auth_plan.full_rebuild_reasons.end(),
                   scalps::FullRebuildReason::query_authorization_missing) !=
                   changed_without_auth_plan.full_rebuild_reasons.end(),
           "a changed queried command cannot become an unqueried update");

    write_executable(driver,
                     make_query_driver_script(
                         log, "x86_64-unknown-linux-gnu",
                         {directory / "include-b"}, directory / "builtin"));
    scalps::CompilerQueryService changed_service(patterns);
    const auto stale = scalps::check_index_freshness(
        identity, manifest, database, &changed_service);
    expect(stale.freshness == scalps::IndexFreshness::stale &&
               stale.affected_translation_units.size() == 2 &&
               std::all_of(stale.reasons.begin(), stale.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                      scalps::InvalidationReasonKind::
                                          effective_command_changed;
                           }),
           "a changed query result invalidates every unit that shared it");
    const auto plan =
        scalps::make_index_update_plan(queried_prior, database, stale);
    expect(plan.kind == scalps::IndexUpdateKind::incremental &&
               plan.incremental.reextract.size() == 2 &&
               plan.incremental.reusable.empty(),
           "changed query configuration re-extracts only the affected units");

    write_executable(driver, "#!/bin/sh\nexit 1\n");
    scalps::CompilerQueryService failing_service(patterns);
    const auto failed = scalps::check_index_freshness(
        identity, manifest, database, &failing_service);
    expect(failed.freshness == scalps::IndexFreshness::unknown &&
               std::any_of(failed.reasons.begin(), failed.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                      scalps::InvalidationReasonKind::
                                          query_failed;
                           }),
           "a failed authorized query makes freshness unknown");
}

void test_identity(const fs::path &directory) {
    fs::remove_all(directory);
    fs::create_directories(directory / ".git/refs/heads");
    const auto database = directory / "compile_commands.json";
    write_file(database, "abc");
    write_file(directory / ".git/HEAD", "ref: refs/heads/main\n");
    constexpr std::string_view revision =
        "0123456789abcdef0123456789abcdef01234567";
    write_file(directory / ".git/refs/heads/main", revision);

    const auto identity = scalps::make_index_identity(database, directory);
    expect(identity.extractor_version == scalps::current_extractor_version,
           "identity records the current definition extractor version");
    expect(identity.schema_version == scalps::storage_schema_version &&
               identity.ranking_configuration_version ==
                   scalps::current_ranking_configuration_version,
           "identity records the current schema and ranking versions");
    expect(identity.compilation_database_hash ==
               "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9c"
               "b410ff61f20015ad",
           "identity stores the SHA-256 of the exact database bytes");
    expect(identity.source_revision == revision,
           "identity discovers a loose Git HEAD revision");

    fs::remove(directory / ".git/refs/heads/main");
    write_file(directory / ".git/packed-refs",
               std::string(revision) + " refs/heads/main\r\n");
    const auto packed_identity =
        scalps::make_index_identity(database, directory);
    expect(packed_identity.source_revision == revision,
           "identity discovers a CRLF packed Git revision");

    fs::remove_all(directory / ".git");
    fs::create_directory(directory / ".git");
    const auto without_git = scalps::make_index_identity(database, directory);
    expect(!without_git.source_revision,
           "an unavailable source revision is represented explicitly");
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 3, "expected a test directory and resource directory");
    g_resource_directory = argv[2];
    test_completeness();
    test_identifier_tokens();
    test_input_manifest_records_command_and_file_identity();
    test_make_input_manifest(fs::absolute(argv[1]));
    test_make_translation_unit_artifacts(fs::absolute(argv[1]));
    test_exact_duplicate_translation_unit_artifacts(fs::absolute(argv[1]));
    test_freshness_check(fs::absolute(argv[1]));
    test_query_configuration_freshness(fs::absolute(argv[1]) /
                                       "query-freshness");
    test_duplicate_translation_unit_commands(fs::absolute(argv[1]));
    test_incremental_update_classification(fs::absolute(argv[1]));
    test_distinct_commands_for_one_source(fs::absolute(argv[1]));
    test_update_decisions(fs::absolute(argv[1]));
    test_full_rebuild_fallbacks(fs::absolute(argv[1]));
    test_identity(fs::absolute(argv[1]));
}
