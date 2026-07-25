#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "scalps/compilation_database.hxx"
#include "scalps/definition.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/indexing.hxx"
#include "scalps/query_driver.hxx"
#include "scalps/storage.hxx"

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "query incremental lifecycle test failed: " << message
                  << '\n';
        std::exit(1);
    }
}

void write_file(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    expect(output.good(), "temporary file can be opened for write");
    output << contents;
    expect(output.good(), "temporary file can be written");
}

void write_executable(const fs::path &path, std::string_view contents) {
    write_file(path, contents);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                              fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec);
}

void remove_database(const fs::path &path) {
    std::error_code error;
    fs::remove(path, error);
    fs::remove(path.string() + "-journal", error);
    fs::remove(path.string() + "-shm", error);
    fs::remove(path.string() + "-wal", error);
}

std::string shell_quote(const fs::path &path) {
    return "'" + path.string() + "'";
}

std::string make_driver_script(const fs::path &log_file,
                               const std::string &target,
                               const std::vector<fs::path> &includes,
                               const fs::path &builtin_include,
                               int exit_code = 0) {
    std::string script = "#!/bin/sh\n";
    script += "printf '%s\\n' \"$0 $*\" >> " + shell_quote(log_file) + "\n";
    script += "for arg in \"$@\"; do\n";
    script += "  if [ \"$arg\" = '-print-file-name=include' ]; then\n";
    script += "    printf '%s\\n' " + shell_quote(builtin_include) + "\n";
    script += "    exit 0\n";
    script += "  fi\n";
    script += "done\n";
    if (exit_code != 0) {
        script += "exit " + std::to_string(exit_code) + "\n";
        return script;
    }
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

std::string_view g_resource_directory;

scalps::TranslationUnitInput
make_provenance(const scalps::CompilationCommand &command,
                scalps::CompilerQueryService *query_service) {
    scalps::TranslationUnitInput unit;
    unit.project_file = command.project_file;
    const auto prepared = scalps::prepare_compilation_command(
        command, query_service, g_resource_directory);
    scalps::apply_command_provenance(unit, command, prepared);
    return unit;
}

scalps::DefinitionRecord make_record(std::string usr, std::string file,
                                     std::string name) {
    return {
        std::move(usr),
        scalps::DefinitionKind::function,
        "fixture::" + name,
        name,
        {"fixture", name},
        "int fixture::" + name + "()",
        "",
        {std::move(file), {1, 1, 0}, {1, 20, 20}},
        "{ return 0; }",
        {},
        {},
        {},
        {1, 1, 0},
    };
}

scalps::CompilationCommand make_command(const fs::path &directory,
                                        const fs::path &driver,
                                        std::string_view source_name,
                                        std::string_view extra_flag = {}) {
    scalps::CompilationCommand command;
    command.directory = directory;
    command.file = directory / std::string(source_name);
    command.project_file = std::string(source_name);
    command.arguments = {driver.string(), "-std=c++17"};
    if (!extra_flag.empty()) {
        command.arguments.emplace_back(extra_flag);
    }
    command.arguments.push_back("-c");
    command.arguments.emplace_back(source_name);
    return command;
}

void write_complete_index(const fs::path &index_path,
                          const std::vector<scalps::CompilationCommand> &commands,
                          scalps::CompilerQueryService *query_service,
                          const std::vector<scalps::DefinitionRecord> &records) {
    expect(commands.size() == records.size(),
           "fixture pairs one record with each command");
    scalps::IndexIdentity identity;
    identity.compilation_database_hash = "sha256:lifecycle";
    identity.source_revision = "0123456789abcdef";

    scalps::IndexInputManifest manifest;
    std::vector<scalps::TranslationUnitArtifact> artifacts;
    for (std::size_t index = 0; index < commands.size(); ++index) {
        auto input = make_provenance(commands[index], query_service);
        input.dependencies.push_back(
            {scalps::InputPathKind::project, commands[index].project_file,
             scalps::file_content_hash(commands[index].file)});
        artifacts.push_back(
            {input.project_file, input.command_hash, {records[index]}});
        manifest.translation_units.push_back(std::move(input));
    }

    remove_database(index_path);
    scalps::DefinitionStorage storage(index_path);
    storage.replace_index(
        {identity, manifest, artifacts, records});
}

const scalps::CompilationCommand *
find_command(const std::vector<scalps::CompilationCommand> &commands,
             const scalps::TranslationUnitIdentity &identity) {
    for (const auto &command : commands) {
        if (command.project_file == identity.project_file &&
            scalps::compilation_command_hash(command) == identity.command_hash) {
            return &command;
        }
    }
    return nullptr;
}

void test_noop_reuse(const fs::path &root) {
    const auto index_path = root / "noop.sqlite";
    const auto driver = root / "noop-driver";
    const auto log = root / "noop.log";
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include"}, root / "builtin"));
    write_file(root / "include/a.hxx", "struct A {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "first.cxx", "int first() { return 1; }\n");
    write_file(root / "second.cxx", "int second() { return 2; }\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto first = make_command(root, driver, "first.cxx");
    const auto second = make_command(root, driver, "second.cxx");
    const auto first_record = make_record("usr-first", "first.cxx", "first");
    const auto second_record =
        make_record("usr-second", "second.cxx", "second");
    write_complete_index(index_path, {first, second}, &service,
                         {first_record, second_record});

    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {first, second};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = storage.index_identity();
    expect(identity.has_value(), "noop fixture has index identity");
    const auto freshness = scalps::check_index_freshness(
        *identity, storage.input_manifest(), database, &service);
    expect(freshness.freshness == scalps::IndexFreshness::fresh,
           "unchanged queried configuration is fresh");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = *identity;
    prior.manifest = storage.input_manifest();
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::no_op &&
               plan.incremental.reusable.size() == 2,
           "unchanged queried configuration produces a no-op plan");
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{first_record,
                                                     second_record},
           "no-op planning leaves the complete index searchable");
}

void test_changed_query_selective_reextract(const fs::path &root) {
    const auto index_path = root / "changed.sqlite";
    const auto driver = root / "changed-driver";
    const auto log = root / "changed.log";
    write_file(root / "include-a/hidden.hxx", "struct HiddenA {};\n");
    write_file(root / "include-b/hidden.hxx", "struct HiddenB {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "first.cxx", "int first() { return 1; }\n");
    write_file(root / "second.cxx", "int second() { return 2; }\n");
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include-a"}, root / "builtin"));

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto first = make_command(root, driver, "first.cxx");
    const auto second = make_command(root, driver, "second.cxx");
    const auto first_record = make_record("usr-first", "first.cxx", "first");
    const auto second_record =
        make_record("usr-second", "second.cxx", "second");
    write_complete_index(index_path, {first, second}, &service,
                         {first_record, second_record});

    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include-b"}, root / "builtin"));
    scalps::CompilerQueryService changed(patterns);
    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {first, second};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = *storage.index_identity();
    const auto prior_manifest = storage.input_manifest();
    const auto freshness = scalps::check_index_freshness(
        identity, prior_manifest, database, &changed);
    expect(freshness.freshness == scalps::IndexFreshness::stale &&
               freshness.affected_translation_units.size() == 2,
           "changed query output marks every unit that shared the result");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = prior_manifest;
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::incremental &&
               plan.incremental.reextract.size() == 2 &&
               plan.incremental.reusable.empty(),
           "changed query configuration re-extracts affected units only");

    // Apply a successful staged replacement with new provenance and confirm
    // publication replaces the generation.
    std::vector<scalps::TranslationUnitReplacement> replacements;
    for (const auto &identity_entry : plan.incremental.reextract) {
        const auto *command = find_command(database.commands, identity_entry);
        expect(command != nullptr, "planned command remains in the database");
        auto input = make_provenance(*command, &changed);
        input.dependencies.push_back(
            {scalps::InputPathKind::project, command->project_file,
             scalps::file_content_hash(command->file)});
        const auto record =
            command->project_file == "first.cxx" ? first_record : second_record;
        replacements.push_back(
            {input, {input.project_file, input.command_hash, {record}}});
    }

    std::vector<scalps::TranslationUnitIdentity> current_order =
        plan.incremental.reextract;
    auto staged = scalps::StagedIndex::clone(index_path, index_path, identity);
    staged.apply_translation_unit_replacements(plan.incremental, current_order,
                                               replacements);
    const auto merge = staged.rebuild_searchable_records();
    expect(merge.conflicting_definitions == 0,
           "changed-query replacement merges cleanly");
    staged.publish(index_path, identity);

    scalps::DefinitionStorage updated(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto updated_manifest = updated.input_manifest();
    expect(updated_manifest.translation_units[0].query_configuration_hash !=
               prior_manifest.translation_units[0].query_configuration_hash,
           "published generation stores the new query configuration hash");
    const auto fresh_again = scalps::check_index_freshness(
        *updated.index_identity(), updated_manifest, database, &changed);
    expect(fresh_again.freshness == scalps::IndexFreshness::fresh,
           "index is fresh after re-extracting under the new query result");
}

void test_missing_authorization_preserves_index(const fs::path &root) {
    const auto index_path = root / "auth.sqlite";
    const auto driver = root / "auth-driver";
    const auto log = root / "auth.log";
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include"}, root / "builtin"));
    write_file(root / "include/a.hxx", "struct A {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "only.cxx", "int only() { return 1; }\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto command = make_command(root, driver, "only.cxx");
    const auto record = make_record("usr-only", "only.cxx", "only");
    write_complete_index(index_path, {command}, &service, {record});

    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {command};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = *storage.index_identity();
    const auto manifest = storage.input_manifest();
    const auto freshness =
        scalps::check_index_freshness(identity, manifest, database, nullptr);
    expect(freshness.freshness == scalps::IndexFreshness::unknown,
           "missing authorization makes a queried index unknown");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = manifest;
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::full_rebuild &&
               std::find(plan.full_rebuild_reasons.begin(),
                         plan.full_rebuild_reasons.end(),
                         scalps::FullRebuildReason::
                             query_authorization_missing) !=
                   plan.full_rebuild_reasons.end(),
           "missing authorization requires an explicit rebuild decision");

    // Simulate refusing to replace: the prior complete generation remains.
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{record},
           "missing authorization leaves the prior complete index searchable");
    expect(storage.input_manifest() == manifest,
           "missing authorization does not rewrite query provenance");
}

void test_failed_probe_preserves_index(const fs::path &root) {
    const auto index_path = root / "fail.sqlite";
    const auto driver = root / "fail-driver";
    const auto log = root / "fail.log";
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include"}, root / "builtin"));
    write_file(root / "include/a.hxx", "struct A {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "only.cxx", "int only() { return 1; }\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto command = make_command(root, driver, "only.cxx");
    const auto record = make_record("usr-only", "only.cxx", "only");
    write_complete_index(index_path, {command}, &service, {record});

    write_executable(driver, "#!/bin/sh\nexit 1\n");
    scalps::CompilerQueryService failing(patterns);
    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {command};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = *storage.index_identity();
    const auto manifest = storage.input_manifest();
    const auto freshness =
        scalps::check_index_freshness(identity, manifest, database, &failing);
    expect(freshness.freshness == scalps::IndexFreshness::unknown &&
               std::any_of(freshness.reasons.begin(), freshness.reasons.end(),
                           [](const auto &reason) {
                               return reason.kind ==
                                      scalps::InvalidationReasonKind::
                                          query_failed;
                           }),
           "a failed authorized probe makes freshness unknown");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = manifest;
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::full_rebuild &&
               std::find(plan.full_rebuild_reasons.begin(),
                         plan.full_rebuild_reasons.end(),
                         scalps::FullRebuildReason::query_failed) !=
                   plan.full_rebuild_reasons.end(),
           "a failed probe refuses staging");
    expect(storage.definitions() ==
               std::vector<scalps::DefinitionRecord>{record},
           "a failed probe leaves the prior complete index searchable");
}

void test_multiple_commands_one_source(const fs::path &root) {
    const auto index_path = root / "multi.sqlite";
    const auto driver = root / "multi-driver";
    const auto log = root / "multi.log";
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include"}, root / "builtin"));
    write_file(root / "include/a.hxx", "struct A {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "same.cxx", "int same() { return 1; }\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto first = make_command(root, driver, "same.cxx", "-DFIRST");
    const auto second = make_command(root, driver, "same.cxx", "-DSECOND");
    const auto first_record = make_record("usr-first", "same.cxx", "sameFirst");
    const auto second_record =
        make_record("usr-second", "same.cxx", "sameSecond");
    write_complete_index(index_path, {first, second}, &service,
                         {first_record, second_record});

    // Change only the recorded command for the second entry; query stays.
    const auto second_new =
        make_command(root, driver, "same.cxx", "-DSECOND_NEW");
    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {first, second_new};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = *storage.index_identity();
    const auto freshness = scalps::check_index_freshness(
        identity, storage.input_manifest(), database, &service);
    expect(freshness.freshness == scalps::IndexFreshness::stale,
           "one changed same-source command makes the index stale");
    expect(freshness.affected_translation_units.size() == 1 &&
               freshness.affected_translation_units.front().command_hash ==
                   scalps::compilation_command_hash(second_new),
           "only the changed same-source command is affected");

    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = storage.input_manifest();
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::incremental &&
               plan.incremental.reusable.size() == 1 &&
               plan.incremental.reusable.front().command_hash ==
                   scalps::compilation_command_hash(first) &&
               plan.incremental.changed.size() == 1,
           "distinct commands for one source remain separate plan entries");
}

void test_conflict_preserves_prior_index(const fs::path &root) {
    const auto index_path = root / "conflict.sqlite";
    const auto driver = root / "conflict-driver";
    const auto log = root / "conflict.log";
    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include"}, root / "builtin"));
    write_file(root / "include/a.hxx", "struct A {};\n");
    write_file(root / "builtin/stddef.h", "typedef unsigned long size_t;\n");
    write_file(root / "first.cxx", "int first() { return 1; }\n");
    write_file(root / "second.cxx", "int second() { return 2; }\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(driver.string()),
    };
    scalps::CompilerQueryService service(patterns);
    const auto first = make_command(root, driver, "first.cxx");
    const auto second = make_command(root, driver, "second.cxx");
    auto first_record = make_record("usr-shared", "first.cxx", "shared");
    auto second_record = first_record;
    second_record.source_range.file = "second.cxx";
    write_complete_index(index_path, {first, second}, &service,
                         {first_record, second_record});

    write_executable(driver,
                     make_driver_script(log, "x86_64-unknown-linux-gnu",
                                        {root / "include", root / "extra"},
                                        root / "builtin"));
    write_file(root / "extra/extra.hxx", "struct Extra {};\n");
    scalps::CompilerQueryService changed(patterns);
    scalps::LoadedCompilationDatabase database;
    database.project_root = root;
    database.commands = {first, second};

    scalps::DefinitionStorage storage(index_path,
                                      scalps::StorageOpenMode::read_only);
    const auto identity = *storage.index_identity();
    const auto prior_manifest = storage.input_manifest();
    const auto prior_definitions = storage.definitions();
    const auto freshness = scalps::check_index_freshness(
        identity, prior_manifest, database, &changed);
    scalps::PriorIndexPlanningInput prior;
    prior.state = scalps::PriorIndexState::ready;
    prior.identity = identity;
    prior.manifest = prior_manifest;
    const auto plan =
        scalps::make_index_update_plan(prior, database, freshness);
    expect(plan.kind == scalps::IndexUpdateKind::incremental,
           "query change plans an incremental update before conflict");

    // Stage replacements that introduce a merge conflict and refuse publish.
    auto conflicting = first_record;
    conflicting.body = "{ return 99; }";
    std::vector<scalps::TranslationUnitReplacement> replacements;
    for (const auto &entry : plan.incremental.reextract) {
        const auto *command = find_command(database.commands, entry);
        expect(command != nullptr, "planned command remains available");
        auto input = make_provenance(*command, &changed);
        input.dependencies.push_back(
            {scalps::InputPathKind::project, command->project_file,
             scalps::file_content_hash(command->file)});
        const auto record =
            command->project_file == "first.cxx" ? first_record : conflicting;
        replacements.push_back(
            {input, {input.project_file, input.command_hash, {record}}});
    }

    auto staged = scalps::StagedIndex::clone(index_path, index_path, identity);
    staged.apply_translation_unit_replacements(
        plan.incremental, plan.incremental.reextract, replacements);
    const auto merge = staged.rebuild_searchable_records();
    expect(merge.conflicting_definitions != 0,
           "conflicting replacements refuse searchable rebuild");

    scalps::DefinitionStorage original(index_path,
                                       scalps::StorageOpenMode::read_only);
    expect(original.definitions() == prior_definitions &&
               original.input_manifest() == prior_manifest,
           "refusing publish after a conflict preserves the prior complete "
           "index");
}

} // namespace

int main(int argc, char **argv) {
    expect(argc == 3, "expected a test directory and resource directory");
    g_resource_directory = argv[2];
    const fs::path root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root);

    test_noop_reuse(root / "noop");
    test_changed_query_selective_reextract(root / "changed");
    test_missing_authorization_preserves_index(root / "auth");
    test_failed_probe_preserves_index(root / "fail");
    test_multiple_commands_one_source(root / "multi");
    test_conflict_preserves_prior_index(root / "conflict");

    std::cout << "query incremental lifecycle tests passed\n";
    return 0;
}
