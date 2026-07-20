#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <optional>
#include <vector>

#include "scalps/search.hxx"
#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"

namespace {

[[noreturn]] void fail(std::string_view message) {
    std::cerr << "CLI index comparison failed: " << message << '\n';
    std::exit(1);
}

std::string definition_identity(const scalps::DefinitionRecord &definition) {
    std::ostringstream output;
    output << definition.qualified_name << " [" << definition.usr << ' '
           << definition.source_range.file << ':'
           << definition.source_range.begin.byte_offset << ']';
    return output.str();
}

template <typename Value>
void require_equal(Value incremental, Value full, std::string_view query,
                   std::size_t rank, std::string_view identity,
                   std::string_view field) {
    if (incremental == full) {
        return;
    }
    std::ostringstream message;
    message << std::setprecision(17);
    message << "query '" << query << "' rank " << rank << " definition "
            << identity << ": " << field << " differs (incremental "
            << incremental << ", full " << full << ')';
    fail(message.str());
}

void compare_candidates(const std::vector<scalps::SearchCandidate> &incremental,
                        const std::vector<scalps::SearchCandidate> &full,
                        std::string_view query) {
    if (incremental.size() != full.size()) {
        fail("query '" + std::string(query) +
             "': FTS candidate count differs (incremental " +
             std::to_string(incremental.size()) + ", full " +
             std::to_string(full.size()) + ")");
    }
    for (std::size_t index = 0; index < incremental.size(); ++index) {
        const auto rank = index + 1;
        const auto &a = incremental[index];
        const auto &b = full[index];
        const auto identity = definition_identity(a.definition);
        if (!(a.definition == b.definition)) {
            fail("query '" + std::string(query) + "' rank " +
                 std::to_string(rank) + ": candidate definition differs (" +
                 identity + " versus " + definition_identity(b.definition) +
                 ")");
        }
        require_equal(a.evidence.exact_qualified_name,
                      b.evidence.exact_qualified_name, query, rank, identity,
                      "exact qualified-name evidence");
        require_equal(a.evidence.exact_unqualified_name,
                      b.evidence.exact_unqualified_name, query, rank, identity,
                      "exact unqualified-name evidence");
        require_equal(a.evidence.identifier_token_matches,
                      b.evidence.identifier_token_matches, query, rank,
                      identity, "identifier-token matches");
        const auto &x = a.evidence.lexical;
        const auto &y = b.evidence.lexical;
        require_equal(x.names, y.names, query, rank, identity, "FTS names");
        require_equal(x.documentation, y.documentation, query, rank, identity,
                      "FTS documentation");
        require_equal(x.signature, y.signature, query, rank, identity,
                      "FTS signature");
        require_equal(x.direct_calls, y.direct_calls, query, rank, identity,
                      "FTS direct calls");
        require_equal(x.referenced_fields, y.referenced_fields, query, rank,
                      identity, "FTS referenced fields");
        require_equal(x.referenced_types, y.referenced_types, query, rank,
                      identity, "FTS referenced types");
        require_equal(x.body, y.body, query, rank, identity, "FTS body");
        require_equal(x.path, y.path, query, rank, identity, "FTS path");
    }
}

void compare_scores(const scalps::DefinitionScore &incremental,
                    const scalps::DefinitionScore &full, std::string_view query,
                    std::size_t rank, std::string_view identity) {
    const auto &a = incremental.structural;
    const auto &b = full.structural;
    require_equal(a.exact_qualified_name, b.exact_qualified_name, query, rank,
                  identity, "exact qualified-name score");
    require_equal(a.exact_unqualified_name, b.exact_unqualified_name, query,
                  rank, identity, "exact unqualified-name score");
    require_equal(a.name_prefix, b.name_prefix, query, rank, identity,
                  "name-prefix score");
    require_equal(a.identifier_coverage, b.identifier_coverage, query, rank,
                  identity, "identifier-coverage score");
    require_equal(a.qualifier_coverage, b.qualifier_coverage, query, rank,
                  identity, "qualifier-coverage score");
    require_equal(a.ordered_identifier_coverage, b.ordered_identifier_coverage,
                  query, rank, identity, "ordered identifier-coverage score");
    require_equal(a.unsupported_identifier_tokens,
                  b.unsupported_identifier_tokens, query, rank, identity,
                  "unsupported identifier-token score");
    require_equal(a.operation_agreement, b.operation_agreement, query, rank,
                  identity, "operation-agreement score");
    require_equal(a.operation_disagreement, b.operation_disagreement, query,
                  rank, identity, "operation-disagreement score");
    const auto &x = incremental.lexical;
    const auto &y = full.lexical;
    require_equal(x.names, y.names, query, rank, identity, "names score");
    require_equal(x.documentation, y.documentation, query, rank, identity,
                  "documentation score");
    require_equal(x.signature, y.signature, query, rank, identity,
                  "signature score");
    require_equal(x.direct_calls, y.direct_calls, query, rank, identity,
                  "direct-calls score");
    require_equal(x.referenced_fields, y.referenced_fields, query, rank,
                  identity, "referenced-fields score");
    require_equal(x.referenced_types, y.referenced_types, query, rank, identity,
                  "referenced-types score");
    require_equal(x.body, y.body, query, rank, identity, "body score");
    require_equal(x.path, y.path, query, rank, identity, "path score");
}

void compare_query(const scalps::DefinitionStorage &incremental,
                   const scalps::DefinitionStorage &full,
                   std::string_view query) {
    const auto analysis = scalps::analyze_query(query);
    compare_candidates(
        incremental.candidates(analysis,
                               scalps::default_search_candidate_limit),
        full.candidates(analysis, scalps::default_search_candidate_limit),
        query);

    const auto incremental_results =
        scalps::search_definitions(incremental, query, 10);
    const auto full_results = scalps::search_definitions(full, query, 10);
    if (incremental_results.size() != full_results.size()) {
        fail("query '" + std::string(query) +
             "': search result count differs (incremental " +
             std::to_string(incremental_results.size()) + ", full " +
             std::to_string(full_results.size()) + ")");
    }
    for (std::size_t index = 0; index < incremental_results.size(); ++index) {
        const auto rank = index + 1;
        const auto &a = incremental_results[index];
        const auto &b = full_results[index];
        if (!(a.definition == b.definition)) {
            fail("query '" + std::string(query) + "' rank " +
                 std::to_string(rank) + ": search definition differs (" +
                 definition_identity(a.definition) + " versus " +
                 definition_identity(b.definition) + ")");
        }
        compare_scores(a.score, b.score, query, rank,
                       definition_identity(a.definition));
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 4) {
        fail("expected incremental index, full index, and search queries");
    }

    const scalps::DefinitionStorage incremental(
        std::filesystem::absolute(argv[1]), scalps::StorageOpenMode::read_only);
    const scalps::DefinitionStorage full(std::filesystem::absolute(argv[2]),
                                         scalps::StorageOpenMode::read_only);
    const auto incremental_identity = incremental.index_identity();
    const auto full_identity = full.index_identity();
    if (!incremental_identity || !full_identity ||
        !(*incremental_identity == *full_identity)) {
        fail("index identity metadata differs");
    }
    if (!(incremental.input_manifest() == full.input_manifest())) {
        fail("input manifests differ");
    }
    if (incremental.translation_unit_artifacts() !=
        full.translation_unit_artifacts()) {
        fail("raw translation-unit appearances differ");
    }
    if (incremental.definitions() != full.definitions()) {
        fail("merged definitions or relationship evidence differ");
    }
    for (int argument = 3; argument < argc; ++argument) {
        compare_query(incremental, full, argv[argument]);
    }
}
