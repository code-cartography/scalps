#include "scalps/search.hxx"
#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string_view>

namespace {

[[noreturn]] void fail(std::string_view message) {
    std::cerr << "CLI index comparison failed: " << message << '\n';
    std::exit(1);
}

bool equal_lexical(const scalps::LexicalMatchValues &left,
                   const scalps::LexicalMatchValues &right) {
    return left.names == right.names &&
           left.documentation == right.documentation &&
           left.signature == right.signature &&
           left.direct_calls == right.direct_calls &&
           left.referenced_fields == right.referenced_fields &&
           left.referenced_types == right.referenced_types &&
           left.body == right.body && left.path == right.path;
}

bool equal_candidates(const std::vector<scalps::SearchCandidate> &left,
                      const std::vector<scalps::SearchCandidate> &right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        const auto &a = left[index];
        const auto &b = right[index];
        if (!(a.definition == b.definition) ||
            a.evidence.exact_qualified_name !=
                b.evidence.exact_qualified_name ||
            a.evidence.exact_unqualified_name !=
                b.evidence.exact_unqualified_name ||
            a.evidence.identifier_token_matches !=
                b.evidence.identifier_token_matches ||
            !equal_lexical(a.evidence.lexical, b.evidence.lexical)) {
            return false;
        }
    }
    return true;
}

bool equal_scores(const scalps::DefinitionScore &left,
                  const scalps::DefinitionScore &right) {
    const auto &a = left.structural;
    const auto &b = right.structural;
    const bool structural =
        a.exact_qualified_name == b.exact_qualified_name &&
        a.exact_unqualified_name == b.exact_unqualified_name &&
        a.name_prefix == b.name_prefix &&
        a.identifier_coverage == b.identifier_coverage &&
        a.qualifier_coverage == b.qualifier_coverage &&
        a.ordered_identifier_coverage == b.ordered_identifier_coverage &&
        a.unsupported_identifier_tokens ==
            b.unsupported_identifier_tokens &&
        a.operation_agreement == b.operation_agreement &&
        a.operation_disagreement == b.operation_disagreement;
    const auto &x = left.lexical;
    const auto &y = right.lexical;
    return structural && x.names == y.names &&
           x.documentation == y.documentation && x.signature == y.signature &&
           x.direct_calls == y.direct_calls &&
           x.referenced_fields == y.referenced_fields &&
           x.referenced_types == y.referenced_types && x.body == y.body &&
           x.path == y.path;
}

void compare_query(const scalps::DefinitionStorage &incremental,
                   const scalps::DefinitionStorage &full,
                   std::string_view query) {
    const auto analysis = scalps::analyze_query(query);
    if (!equal_candidates(
            incremental.candidates(
                analysis, scalps::default_search_candidate_limit),
            full.candidates(analysis,
                            scalps::default_search_candidate_limit))) {
        fail("FTS candidate behavior differs for query '" +
             std::string(query) + "'");
    }

    const auto incremental_results =
        scalps::search_definitions(incremental, query, 10);
    const auto full_results = scalps::search_definitions(full, query, 10);
    if (incremental_results.size() != full_results.size()) {
        fail("search result count differs for query '" + std::string(query) +
             "'");
    }
    for (std::size_t index = 0; index < incremental_results.size(); ++index) {
        if (!(incremental_results[index].definition ==
              full_results[index].definition) ||
            !equal_scores(incremental_results[index].score,
                          full_results[index].score)) {
            fail("search results differ for query '" + std::string(query) +
                 "'");
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 4) {
        fail("expected incremental index, full index, and search queries");
    }

    const scalps::DefinitionStorage incremental(
        std::filesystem::absolute(argv[1]), scalps::StorageOpenMode::read_only);
    const scalps::DefinitionStorage full(
        std::filesystem::absolute(argv[2]), scalps::StorageOpenMode::read_only);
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
