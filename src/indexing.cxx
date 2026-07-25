#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <cstddef>
#include <exception>
#include <utility>
#include <filesystem>
#include <vector>

#include "scalps/indexing.hxx"
#include "scalps/text_analysis.hxx"
#include "sha256.hxx"
#include "scalps/compilation_database.hxx"
#include "scalps/definition.hxx"
#include "scalps/effective_command.hxx"
#include "scalps/extraction.hxx"
#include "scalps/merge.hxx"
#include "scalps/query_driver.hxx"
#include "scalps/search.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/storage.hxx"

namespace scalps {
namespace {

namespace fs = std::filesystem;

std::optional<std::string> read_text_file(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    std::string text{std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>()};
    if (input.bad()) {
        return std::nullopt;
    }
    while (!text.empty() &&
           std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    return text;
}

bool is_object_id(std::string_view value) {
    if (value.size() != 40 && value.size() != 64) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return std::isxdigit(byte) != 0;
    });
}

std::optional<fs::path> git_directory(const fs::path &project_root) {
    std::error_code error;
    auto directory = project_root;
    while (!directory.empty()) {
        const auto marker = directory / ".git";
        if (fs::is_directory(marker, error)) {
            return marker;
        }
        error.clear();
        if (fs::is_regular_file(marker, error)) {
            const auto contents = read_text_file(marker);
            constexpr std::string_view prefix = "gitdir:";
            if (!contents || contents->rfind(prefix, 0) != 0) {
                return std::nullopt;
            }
            auto value = contents->substr(prefix.size());
            const auto first = value.find_first_not_of(" \t");
            if (first == std::string::npos) {
                return std::nullopt;
            }
            fs::path result = value.substr(first);
            if (result.is_relative()) {
                result = directory / result;
            }
            return result.lexically_normal();
        }
        error.clear();
        const auto parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    return std::nullopt;
}

fs::path common_git_directory(const fs::path &git_dir) {
    const auto common = read_text_file(git_dir / "commondir");
    if (!common || common->empty()) {
        return git_dir;
    }
    fs::path result{*common};
    if (result.is_relative()) {
        result = git_dir / result;
    }
    return result.lexically_normal();
}

std::optional<std::string> packed_reference(const fs::path &common_dir,
                                            std::string_view reference) {
    const auto contents = read_text_file(common_dir / "packed-refs");
    if (!contents) {
        return std::nullopt;
    }
    std::string_view remaining{*contents};
    while (!remaining.empty()) {
        const auto newline = remaining.find('\n');
        auto line = remaining.substr(0, newline);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const auto separator = line.find(' ');
        if (!line.empty() && line.front() != '#' && line.front() != '^' &&
            separator != std::string_view::npos &&
            line.substr(separator + 1) == reference &&
            is_object_id(line.substr(0, separator))) {
            return std::string(line.substr(0, separator));
        }
        if (newline == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(newline + 1);
    }
    return std::nullopt;
}

std::optional<std::string> source_revision(const fs::path &project_root) {
    const auto git_dir = git_directory(project_root);
    if (!git_dir) {
        return std::nullopt;
    }
    const auto head = read_text_file(*git_dir / "HEAD");
    if (!head) {
        return std::nullopt;
    }
    if (is_object_id(*head)) {
        return *head;
    }

    constexpr std::string_view prefix = "ref:";
    if (head->rfind(prefix, 0) != 0) {
        return std::nullopt;
    }
    auto reference = head->substr(prefix.size());
    const auto first = reference.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return std::nullopt;
    }
    reference.erase(0, first);
    const fs::path reference_path{reference};
    if (reference_path.is_absolute() ||
        std::find(reference_path.begin(), reference_path.end(), "..") !=
            reference_path.end()) {
        return std::nullopt;
    }

    if (const auto loose = read_text_file(*git_dir / reference_path);
        loose && is_object_id(*loose)) {
        return loose;
    }
    const auto common_dir = common_git_directory(*git_dir);
    if (const auto loose = read_text_file(common_dir / reference_path);
        loose && is_object_id(*loose)) {
        return loose;
    }
    return packed_reference(common_dir, reference);
}

std::string hash_file(const fs::path &path, std::string_view description) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot read " + std::string(description) +
                                 " '" + path.string() + "'");
    }

    internal::Sha256 hash;
    std::array<char, 64 * 1024> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) {
            hash.update(std::string_view(buffer.data(),
                                         static_cast<std::size_t>(count)));
        }
    }
    if (input.bad()) {
        throw std::runtime_error("cannot read " + std::string(description) +
                                 " '" + path.string() + "'");
    }

    return hash.finish();
}

} // namespace

bool indexing_is_complete(const LoadedCompilationDatabase &database,
                          const ExtractionResult &extraction,
                          const MergeResult &merge) noexcept {
    return database.invalid_command_count == 0 &&
           database.missing_source_count == 0 &&
           extraction.failed_translation_units == 0 &&
           extraction.skipped_definitions == 0 &&
           merge.conflicting_definitions == 0;
}

void populate_identifier_tokens(std::vector<DefinitionRecord> &definitions) {
    for (auto &definition : definitions) {
        definition.identifier_tokens =
            analyze_identifier(definition.qualified_name);
    }
}

std::string file_content_hash(const fs::path &path) {
    return hash_file(path, "index input");
}

std::string compilation_command_hash(const CompilationCommand &command) {
    internal::Sha256 hash;
    hash.add_part(command.directory.generic_string());
    hash.add_part(command.file.generic_string());
    hash.add_part(command.project_file);
    for (const auto &argument : command.arguments) {
        hash.add_part(argument);
    }
    hash.add_part(command.output);
    return hash.finish();
}

std::string effective_compilation_command_hash(
    const CompilationCommand &command,
    const PreparedCompilationCommand &prepared) {
    internal::Sha256 hash;
    hash.add_part(command.directory.generic_string());
    hash.add_part(command.file.generic_string());
    hash.add_part(command.project_file);
    for (const auto &argument : prepared.clang_arguments) {
        hash.add_part(argument);
    }
    hash.add_part(command.output);
    return hash.finish();
}

std::string query_configuration_hash(const CompilerQueryResult &result) {
    internal::Sha256 hash;
    hash.add_part(std::to_string(compiler_query_protocol_version));
    hash.add_part(result.target);
    hash.add_part(std::to_string(result.system_includes.size()));
    for (const auto &include : result.system_includes) {
        hash.add_part(include.generic_string());
    }
    return hash.finish();
}

void apply_command_provenance(TranslationUnitInput &input,
                              const CompilationCommand &command,
                              const PreparedCompilationCommand &prepared) {
    input.command_hash = compilation_command_hash(command);
    input.effective_command_hash =
        effective_compilation_command_hash(command, prepared);
    if (prepared.query_result && prepared.resolved_driver) {
        input.resolved_driver = prepared.resolved_driver->generic_string();
        input.query_protocol_version = compiler_query_protocol_version;
        input.query_configuration_hash =
            query_configuration_hash(*prepared.query_result);
    } else {
        input.resolved_driver.clear();
        input.query_protocol_version = 0;
        input.query_configuration_hash.clear();
    }
}

bool has_unsupported_dependency_inputs(const CompilationCommand &command) {
    constexpr std::array<std::string_view, 8> unsupported{
        "-include-pch",      "-include-pth",          "-fmodules",
        "-fmodules-ts",      "-fcxx-modules",         "-fmodule-file",
        "-fmodule-map-file", "-fprebuilt-module-path"};
    return std::any_of(command.arguments.begin(), command.arguments.end(),
                       [&](const auto &argument) {
                           return std::any_of(
                               unsupported.begin(), unsupported.end(),
                               [&](const auto prefix) {
                                   return argument == prefix ||
                                          (argument.size() > prefix.size() &&
                                           argument.rfind(prefix, 0) == 0 &&
                                           argument[prefix.size()] == '=');
                               });
                       });
}

IndexInputManifest make_input_manifest(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction,
    CompilerQueryService *query_service) {
    IndexInputManifest manifest;
    std::map<std::string, std::string> content_hashes;
    std::set<std::pair<std::string, std::string>> seen_commands;
    manifest.translation_units.reserve(extraction.dependencies.size());
    for (const auto &extracted : extraction.dependencies) {
        if (extracted.command_index >= database.commands.size()) {
            throw std::runtime_error(
                "cannot build input manifest: command index is invalid");
        }
        const auto &command = database.commands[extracted.command_index];
        TranslationUnitInput input;
        input.project_file = command.project_file;
        const auto prepared = prepare_compilation_command(
            command, query_service, SCALPS_CLANG_RESOURCE_DIRECTORY);
        apply_command_provenance(input, command, prepared);
        if (!seen_commands.emplace(input.project_file, input.command_hash)
                 .second) {
            continue;
        }

        auto files = extracted.files;
        for (const auto &argument : command.arguments) {
            if (argument.size() > 1 && argument.front() == '@') {
                fs::path response_file{argument.substr(1)};
                if (response_file.is_relative()) {
                    response_file = command.directory / response_file;
                }
                files.push_back(std::move(response_file));
            }
        }

        std::set<std::pair<InputPathKind, std::string>> seen;
        for (auto file : files) {
            if (file.is_relative()) {
                file = command.directory / file;
            }
            std::error_code error;
            const auto normalized = fs::weakly_canonical(file, error);
            if (error) {
                throw std::runtime_error("cannot normalize index input '" +
                                         file.string() +
                                         "': " + error.message());
            }
            InputFileIdentity dependency;
            if (const auto relative =
                    project_relative_path(normalized, database.project_root)) {
                dependency.path_kind = InputPathKind::project;
                dependency.path = *relative;
            } else {
                dependency.path_kind = InputPathKind::external;
                dependency.path = normalized.generic_string();
            }
            if (!seen.emplace(dependency.path_kind, dependency.path).second) {
                continue;
            }
            const auto cache_key = normalized.generic_string();
            const auto cached = content_hashes.find(cache_key);
            if (cached != content_hashes.end()) {
                dependency.content_hash = cached->second;
            } else {
                dependency.content_hash = file_content_hash(normalized);
                content_hashes.emplace(cache_key, dependency.content_hash);
            }
            input.dependencies.push_back(std::move(dependency));
        }
        std::sort(input.dependencies.begin(), input.dependencies.end(),
                  [](const auto &left, const auto &right) {
                      return std::tie(left.path_kind, left.path) <
                             std::tie(right.path_kind, right.path);
                  });
        manifest.translation_units.push_back(std::move(input));
    }
    return manifest;
}

std::vector<TranslationUnitArtifact> make_translation_unit_artifacts(
    const LoadedCompilationDatabase &database,
    const ExtractionResult &extraction,
    const IndexInputManifest &manifest) {
    std::vector<TranslationUnitArtifact> artifacts;
    artifacts.reserve(manifest.translation_units.size());
    using CommandIdentity = std::pair<std::string, std::string>;
    std::map<CommandIdentity, std::size_t> owners;
    for (const auto &input : manifest.translation_units) {
        owners.emplace(std::pair{input.project_file, input.command_hash},
                       artifacts.size());
        artifacts.push_back(
            {input.project_file, input.command_hash, {}});
    }

    std::map<CommandIdentity, std::size_t> first_command_indexes;
    for (const auto &extracted : extraction.dependencies) {
        if (extracted.command_index >= database.commands.size()) {
            throw std::runtime_error(
                "cannot build translation-unit artifacts: command index is "
                "invalid");
        }
        const auto &command = database.commands[extracted.command_index];
        first_command_indexes.emplace(
            CommandIdentity{command.project_file,
                            compilation_command_hash(command)},
            extracted.command_index);
    }
    for (const auto &appearance : extraction.appearances) {
        if (appearance.command_index >= database.commands.size()) {
            throw std::runtime_error(
                "cannot build translation-unit artifacts: command index is "
                "invalid");
        }
        const auto &command = database.commands[appearance.command_index];
        const CommandIdentity identity{command.project_file,
                                       compilation_command_hash(command)};
        const auto owner = owners.find(identity);
        if (owner == owners.end()) {
            throw std::runtime_error(
                "cannot build translation-unit artifacts: appearance owner "
                "is absent from the input manifest");
        }
        if (first_command_indexes.at(identity) != appearance.command_index) {
            continue;
        }
        artifacts[owner->second].appearances.push_back(appearance.definition);
    }
    return artifacts;
}

namespace {

struct CommandMatches {
    std::vector<TranslationUnitIdentity> current;
    std::vector<std::optional<std::size_t>> stored_to_current;
    std::vector<bool> exact;
    std::vector<bool> current_matched;
};

CommandMatches match_translation_unit_commands(
    const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database) {
    using Identity = std::pair<std::string, std::string>;
    CommandMatches matches;
    std::set<Identity> seen_current;
    for (const auto &command : database.commands) {
        TranslationUnitIdentity identity{command.project_file,
                                         compilation_command_hash(command)};
        if (seen_current.emplace(identity.project_file, identity.command_hash)
                .second) {
            matches.current.push_back(std::move(identity));
        }
    }
    matches.stored_to_current.resize(manifest.translation_units.size());
    matches.exact.resize(manifest.translation_units.size(), false);
    matches.current_matched.resize(matches.current.size(), false);

    for (std::size_t stored_index = 0;
         stored_index < manifest.translation_units.size(); ++stored_index) {
        const auto &stored = manifest.translation_units[stored_index];
        for (std::size_t current_index = 0;
             current_index < matches.current.size(); ++current_index) {
            const auto &current = matches.current[current_index];
            if (!matches.current_matched[current_index] &&
                current.project_file == stored.project_file &&
                current.command_hash == stored.command_hash) {
                matches.stored_to_current[stored_index] = current_index;
                matches.exact[stored_index] = true;
                matches.current_matched[current_index] = true;
                break;
            }
        }
    }

    for (std::size_t stored_index = 0;
         stored_index < manifest.translation_units.size(); ++stored_index) {
        if (matches.stored_to_current[stored_index]) {
            continue;
        }
        const auto &stored = manifest.translation_units[stored_index];
        for (std::size_t current_index = 0;
             current_index < matches.current.size(); ++current_index) {
            if (!matches.current_matched[current_index] &&
                matches.current[current_index].project_file ==
                    stored.project_file) {
                matches.stored_to_current[stored_index] = current_index;
                matches.current_matched[current_index] = true;
                break;
            }
        }
    }
    return matches;
}

} // namespace

IncrementalUpdatePlan classify_incremental_update(
    const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database,
    const std::vector<AffectedTranslationUnit> &affected_translation_units) {
    using Identity = std::pair<std::string, std::string>;
    const auto matches = match_translation_unit_commands(manifest, database);

    std::set<Identity> affected;
    for (const auto &identity : affected_translation_units) {
        affected.emplace(identity.project_file, identity.command_hash);
    }

    IncrementalUpdatePlan plan;
    for (std::size_t stored_index = 0;
         stored_index < manifest.translation_units.size(); ++stored_index) {
        const auto &stored = manifest.translation_units[stored_index];
        const TranslationUnitIdentity stored_identity{stored.project_file,
                                                      stored.command_hash};
        if (!matches.stored_to_current[stored_index]) {
            plan.removed.push_back(stored_identity);
            continue;
        }
        const auto &current = matches.current.at(
            *matches.stored_to_current[stored_index]);
        if (!matches.exact[stored_index]) {
            plan.changed.push_back({stored_identity, current});
        } else if (affected.count(
                       Identity{stored.project_file, stored.command_hash}) !=
                   0) {
            plan.reextract.push_back(current);
        } else {
            plan.reusable.push_back(current);
        }
    }

    for (std::size_t current_index = 0;
         current_index < matches.current.size(); ++current_index) {
        if (!matches.current_matched[current_index]) {
            plan.added.push_back(matches.current[current_index]);
        }
    }
    return plan;
}

IndexUpdatePlan make_index_update_plan(
    const PriorIndexPlanningInput &prior,
    const LoadedCompilationDatabase &database,
    const FreshnessResult &freshness, bool force_full) {
    IndexUpdatePlan plan;
    if (force_full) {
        plan.full_rebuild_reasons.push_back(FullRebuildReason::forced);
        return plan;
    }
    const auto require_full_rebuild = [&](FullRebuildReason reason) {
        if (std::find(plan.full_rebuild_reasons.begin(),
                      plan.full_rebuild_reasons.end(),
                      reason) == plan.full_rebuild_reasons.end()) {
            plan.full_rebuild_reasons.push_back(reason);
        }
    };

    switch (prior.state) {
    case PriorIndexState::ready:
        break;
    case PriorIndexState::absent:
        require_full_rebuild(FullRebuildReason::prior_index_absent);
        break;
    case PriorIndexState::schema_incompatible:
        require_full_rebuild(FullRebuildReason::schema_incompatible);
        break;
    case PriorIndexState::artifacts_incompatible:
        require_full_rebuild(FullRebuildReason::artifacts_incompatible);
        break;
    case PriorIndexState::suspect:
        require_full_rebuild(FullRebuildReason::prior_index_suspect);
        break;
    }
    if (prior.state != PriorIndexState::ready) {
        plan.kind = IndexUpdateKind::full_rebuild;
        return plan;
    }

    if (prior.identity.schema_version != storage_schema_version) {
        require_full_rebuild(FullRebuildReason::schema_incompatible);
    }
    if (prior.manifest.version == 0) {
        require_full_rebuild(FullRebuildReason::manifest_unavailable);
    } else if (prior.manifest.version != current_input_manifest_version) {
        require_full_rebuild(FullRebuildReason::manifest_incompatible);
    }
    if (database.invalid_command_count != 0 ||
        database.missing_source_count != 0) {
        require_full_rebuild(FullRebuildReason::current_inputs_incomplete);
    }
    for (const auto &reason : freshness.reasons) {
        switch (reason.kind) {
        case InvalidationReasonKind::dependency_unreadable:
            require_full_rebuild(FullRebuildReason::dependency_unreadable);
            break;
        case InvalidationReasonKind::current_inputs_incomplete:
            require_full_rebuild(
                FullRebuildReason::current_inputs_incomplete);
            break;
        case InvalidationReasonKind::unsupported_dependency_inputs:
            require_full_rebuild(
                FullRebuildReason::unsupported_dependency_inputs);
            break;
        case InvalidationReasonKind::manifest_unavailable:
            require_full_rebuild(FullRebuildReason::manifest_unavailable);
            break;
        case InvalidationReasonKind::manifest_incompatible:
            require_full_rebuild(FullRebuildReason::manifest_incompatible);
            break;
        case InvalidationReasonKind::query_authorization_missing:
            require_full_rebuild(
                FullRebuildReason::query_authorization_missing);
            break;
        case InvalidationReasonKind::query_failed:
            require_full_rebuild(FullRebuildReason::query_failed);
            break;
        default:
            break;
        }
    }
    if (freshness.freshness == IndexFreshness::unknown &&
        plan.full_rebuild_reasons.empty()) {
        require_full_rebuild(FullRebuildReason::freshness_unknown);
    }
    if (!plan.full_rebuild_reasons.empty()) {
        plan.kind = IndexUpdateKind::full_rebuild;
        return plan;
    }

    auto affected = freshness.affected_translation_units;
    if (prior.identity.extractor_version != current_extractor_version) {
        std::set<std::pair<std::string, std::string>> seen;
        affected.clear();
        for (const auto &command : database.commands) {
            TranslationUnitIdentity identity{
                command.project_file, compilation_command_hash(command)};
            if (seen.emplace(identity.project_file, identity.command_hash)
                    .second) {
                affected.push_back(std::move(identity));
            }
        }
    }

    plan.incremental =
        classify_incremental_update(prior.manifest, database, affected);
    plan.rebuild_derived_rows =
        prior.identity.ranking_configuration_version !=
        current_ranking_configuration_version;
    const auto &update = plan.incremental;
    const bool has_work = !update.added.empty() || !update.changed.empty() ||
                          !update.removed.empty() ||
                          !update.reextract.empty() ||
                          plan.rebuild_derived_rows;
    plan.kind = has_work ? IndexUpdateKind::incremental
                         : IndexUpdateKind::no_op;
    return plan;
}

FreshnessResult check_index_freshness(
    const IndexIdentity &identity, const IndexInputManifest &manifest,
    const LoadedCompilationDatabase &database,
    CompilerQueryService *query_service) {
    FreshnessResult result;
    std::set<std::pair<std::string, std::string>> affected;
    bool unknown = false;
    bool stale = false;

    const auto add_reason = [&](InvalidationReasonKind kind,
                                std::string translation_unit, std::string path,
                                std::string detail) {
        if (kind != InvalidationReasonKind::dependency_unreadable &&
            kind != InvalidationReasonKind::current_inputs_incomplete &&
            kind != InvalidationReasonKind::unsupported_dependency_inputs &&
            kind != InvalidationReasonKind::manifest_unavailable &&
            kind != InvalidationReasonKind::manifest_incompatible &&
            kind != InvalidationReasonKind::query_authorization_missing &&
            kind != InvalidationReasonKind::query_failed) {
            stale = true;
        }
        result.reasons.push_back({kind, std::move(translation_unit),
                                  std::move(path), std::move(detail)});
    };

    const auto mark_affected = [&](std::string_view project_file,
                                   std::string_view command_hash) {
        affected.emplace(project_file, command_hash);
    };

    const auto find_command =
        [&](const TranslationUnitIdentity &identity)
        -> const CompilationCommand * {
        for (const auto &command : database.commands) {
            if (command.project_file == identity.project_file &&
                compilation_command_hash(command) == identity.command_hash) {
                return &command;
            }
        }
        return nullptr;
    };

    const bool query_authorized =
        query_service != nullptr && !query_service->patterns().empty();

    if (manifest.version == 0) {
        unknown = true;
        add_reason(InvalidationReasonKind::manifest_unavailable, {}, {},
                   "stored input manifest version is missing");
    } else if (manifest.version != current_input_manifest_version) {
        unknown = true;
        add_reason(InvalidationReasonKind::manifest_incompatible, {}, {},
                   "stored input manifest version " +
                       std::to_string(manifest.version) + ", expected " +
                       std::to_string(current_input_manifest_version));
    }
    if (identity.extractor_version != current_extractor_version) {
        add_reason(InvalidationReasonKind::extractor_changed, {}, {},
                   "stored extractor version " +
                       std::to_string(identity.extractor_version) +
                       ", expected " +
                       std::to_string(current_extractor_version));
        for (const auto &input : manifest.translation_units) {
            mark_affected(input.project_file, input.command_hash);
        }
    }
    if (identity.ranking_configuration_version !=
        current_ranking_configuration_version) {
        add_reason(InvalidationReasonKind::ranking_configuration_changed, {},
                   {},
                   "stored ranking configuration version " +
                       std::to_string(identity.ranking_configuration_version) +
                       ", expected " +
                       std::to_string(current_ranking_configuration_version));
    }
    if (database.invalid_command_count != 0 ||
        database.missing_source_count != 0) {
        unknown = true;
        add_reason(InvalidationReasonKind::current_inputs_incomplete, {}, {},
                   "current compilation database has invalid or missing "
                   "project inputs");
    }

    struct DependencyState {
        enum class Kind { hash, missing, unreadable } kind;
        std::string value;
    };
    const auto matches = match_translation_unit_commands(manifest, database);
    std::set<std::pair<std::string, std::string>> seen_current_commands;
    std::map<std::string, DependencyState> dependency_states;
    for (const auto &command : database.commands) {
        const auto hash = compilation_command_hash(command);
        if (!seen_current_commands.emplace(command.project_file, hash).second) {
            continue;
        }
        if (has_unsupported_dependency_inputs(command)) {
            unknown = true;
            add_reason(InvalidationReasonKind::unsupported_dependency_inputs,
                       command.project_file, command.project_file,
                       "precompiled-header or module inputs cannot be checked");
            mark_affected(command.project_file, hash);
        }
    }

    for (std::size_t stored_index = 0;
         stored_index < manifest.translation_units.size(); ++stored_index) {
        const auto &stored = manifest.translation_units[stored_index];
        if (!matches.stored_to_current[stored_index]) {
            add_reason(InvalidationReasonKind::command_removed,
                       stored.project_file, stored.project_file,
                       "compilation command was removed");
            mark_affected(stored.project_file, stored.command_hash);
            continue;
        }
        const auto &current = matches.current.at(
            *matches.stored_to_current[stored_index]);
        const bool stored_queried = stored.query_protocol_version != 0;
        if (stored_queried && !query_authorized) {
            unknown = true;
            add_reason(InvalidationReasonKind::query_authorization_missing,
                       stored.project_file, stored.resolved_driver,
                       "stored index used compiler querying but current "
                       "authorization is missing");
            continue;
        }

        const auto *command = find_command(current);
        if (command == nullptr) {
            unknown = true;
            add_reason(InvalidationReasonKind::current_inputs_incomplete,
                       stored.project_file, stored.project_file,
                       "current compilation command could not be located");
            continue;
        }

        std::optional<TranslationUnitInput> current_provenance;
        if (matches.exact[stored_index] || stored_queried) {
            try {
                current_provenance.emplace();
                current_provenance->project_file = command->project_file;
                const auto prepared = prepare_compilation_command(
                    *command, query_service, SCALPS_CLANG_RESOURCE_DIRECTORY);
                apply_command_provenance(*current_provenance, *command,
                                         prepared);
            } catch (const QueryDriverError &error) {
                unknown = true;
                add_reason(InvalidationReasonKind::query_failed,
                           stored.project_file, stored.project_file,
                           error.what());
                continue;
            } catch (const std::exception &) {
                // Response-file expansion and other non-query preparation
                // failures are reported when the unit is re-extracted. Leave
                // provenance empty so dependency checks can still mark the
                // unit stale instead of aborting freshness planning.
                current_provenance.reset();
            }
        }

        if (stored_queried &&
            (!current_provenance ||
             current_provenance->query_protocol_version == 0)) {
            unknown = true;
            add_reason(InvalidationReasonKind::query_authorization_missing,
                       stored.project_file, stored.resolved_driver,
                       "stored index used compiler querying but the current "
                       "driver is not authorized");
            continue;
        }

        if (!matches.exact[stored_index]) {
            add_reason(InvalidationReasonKind::command_changed,
                       stored.project_file, stored.project_file,
                       "compilation command changed");
            mark_affected(current.project_file, current.command_hash);
            continue;
        }

        if (current_provenance &&
            (current_provenance->effective_command_hash !=
                 stored.effective_command_hash ||
             current_provenance->query_configuration_hash !=
                 stored.query_configuration_hash ||
             current_provenance->resolved_driver != stored.resolved_driver ||
             current_provenance->query_protocol_version !=
                 stored.query_protocol_version)) {
            add_reason(InvalidationReasonKind::effective_command_changed,
                       stored.project_file, stored.project_file,
                       "effective compilation command or query configuration "
                       "changed");
            mark_affected(current.project_file, current.command_hash);
        }

        for (const auto &dependency : stored.dependencies) {
            const fs::path path = dependency.path_kind == InputPathKind::project
                                      ? database.project_root / dependency.path
                                      : fs::path(dependency.path);
            const auto cache_key = path.lexically_normal().generic_string();
            auto state = dependency_states.find(cache_key);
            if (state == dependency_states.end()) {
                DependencyState loaded;
                std::error_code error;
                const bool exists = fs::exists(path, error);
                if (error) {
                    loaded = {DependencyState::Kind::unreadable,
                              "cannot inspect input: " + error.message()};
                } else if (!exists) {
                    loaded = {DependencyState::Kind::missing,
                              "input no longer exists"};
                } else {
                    try {
                        loaded = {DependencyState::Kind::hash,
                                  file_content_hash(path)};
                    } catch (const std::exception &error) {
                        loaded = {DependencyState::Kind::unreadable,
                                  error.what()};
                    }
                }
                state = dependency_states.emplace(cache_key, std::move(loaded))
                            .first;
            }
            if (state->second.kind == DependencyState::Kind::unreadable) {
                unknown = true;
                add_reason(InvalidationReasonKind::dependency_unreadable,
                           stored.project_file, dependency.path,
                           state->second.value);
                mark_affected(stored.project_file, stored.command_hash);
                continue;
            }
            if (state->second.kind == DependencyState::Kind::missing) {
                add_reason(InvalidationReasonKind::dependency_missing,
                           stored.project_file, dependency.path,
                           state->second.value);
                mark_affected(stored.project_file, stored.command_hash);
                continue;
            }
            if (state->second.value != dependency.content_hash) {
                add_reason(InvalidationReasonKind::dependency_changed,
                           stored.project_file, dependency.path,
                           "input content changed");
                mark_affected(stored.project_file, stored.command_hash);
            }
        }
    }

    for (std::size_t current_index = 0;
         current_index < matches.current.size(); ++current_index) {
        const auto &current = matches.current[current_index];
        if (!matches.current_matched[current_index]) {
            add_reason(InvalidationReasonKind::command_added,
                       current.project_file, current.project_file,
                       "compilation command was added");
            mark_affected(current.project_file, current.command_hash);
        }
    }

    for (const auto &[project_file, command_hash] : affected) {
        result.affected_translation_units.push_back(
            {project_file, command_hash});
    }
    if (stale) {
        result.freshness = IndexFreshness::stale;
    } else if (unknown) {
        result.freshness = IndexFreshness::unknown;
    } else {
        result.freshness = IndexFreshness::fresh;
    }
    return result;
}

IndexIdentity make_index_identity(const fs::path &database_file,
                                  const fs::path &project_root) {
    IndexIdentity identity;
    identity.compilation_database_hash =
        hash_file(database_file, "compilation database");
    identity.source_revision = source_revision(project_root);
    return identity;
}

} // namespace scalps
