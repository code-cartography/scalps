#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <initializer_list>

#include "scalps/search.hxx"
#include "scalps/storage.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "search test failed: " << message << '\n';
        std::exit(1);
    }
}

void remove_database(const std::filesystem::path &path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + "-journal");
    std::filesystem::remove(path.string() + "-shm");
    std::filesystem::remove(path.string() + "-wal");
}

scalps::DefinitionRecord make_record(std::string usr, std::string name,
                                     std::vector<std::string> tokens,
                                     std::size_t offset) {
    scalps::DefinitionRecord record;
    record.usr = std::move(usr);
    record.kind = scalps::DefinitionKind::method;
    record.qualified_name = "fixture::Editor::" + name;
    record.unqualified_name = std::move(name);
    record.identifier_tokens = std::move(tokens);
    record.signature = "void declaration()";
    record.source_range = {"fixture.cxx", {1, 1, offset}, {1, 2, offset + 1}};
    record.body = "{}";
    return record;
}

scalps::IndexIdentity identity() {
    scalps::IndexIdentity result;
    result.compilation_database_hash = "sha256:search";
    return result;
}

template <typename Function>
void expect_search_error(Function function, std::string_view text,
                         std::string_view message) {
    try {
        function();
    } catch (const scalps::SearchError &error) {
        expect(std::string_view(error.what()).find(text) !=
                   std::string_view::npos,
               message);
        return;
    }
    expect(false, message);
}

void expect_score_equal(const scalps::DefinitionScore &left,
                        const scalps::DefinitionScore &right,
                        std::string_view message) {
    expect(
        left.structural.exact_qualified_name ==
                right.structural.exact_qualified_name &&
            left.structural.exact_unqualified_name ==
                right.structural.exact_unqualified_name &&
            left.structural.name_prefix == right.structural.name_prefix &&
            left.structural.identifier_coverage ==
                right.structural.identifier_coverage &&
            left.structural.qualifier_coverage ==
                right.structural.qualifier_coverage &&
            left.structural.ordered_identifier_coverage ==
                right.structural.ordered_identifier_coverage &&
            left.structural.unsupported_identifier_tokens ==
                right.structural.unsupported_identifier_tokens &&
            left.structural.operation_agreement ==
                right.structural.operation_agreement &&
            left.structural.operation_disagreement ==
                right.structural.operation_disagreement &&
            left.lexical.names == right.lexical.names &&
            left.lexical.documentation == right.lexical.documentation &&
            left.lexical.signature == right.lexical.signature &&
            left.lexical.direct_calls == right.lexical.direct_calls &&
            left.lexical.referenced_fields == right.lexical.referenced_fields &&
            left.lexical.referenced_types == right.lexical.referenced_types &&
            left.lexical.body == right.lexical.body &&
            left.lexical.path == right.lexical.path,
        message);
}

void test_final_ranking_and_display_limit(const std::filesystem::path &path) {
    remove_database(path);
    auto extra_tokens =
        make_record("usr-a",
                    "WrapModeWithManyUnsupportedExtraIdentifierTokensBeyondTheQ"
                    "ueryMoreNoise",
                    {"fixture", "editor", "wrap", "mode", "with", "many",
                     "unsupported", "extra", "identifier", "tokens", "beyond",
                     "the", "query", "more", "noise"},
                    10);
    auto documentation = make_record(
        "usr-b", "WrapOpaque", {"fixture", "editor", "wrap", "opaque"}, 20);
    documentation.documentation = "wrap mode wrap mode wrap mode";

    scalps::DefinitionStorage storage(path);
    storage.replace_index(
        {identity(), {}, {}, {extra_tokens, documentation}});

    const auto candidates =
        storage.candidates(scalps::analyze_query("wrap mode"), 2);
    expect(candidates.size() == 2 && candidates[0].definition.usr == "usr-a",
           "candidate retrieval initially favors identifier coverage");

    const auto results = scalps::search_definitions(storage, "wrap mode", 1);
    expect(results.size() == 1 && results[0].definition.usr == "usr-b",
           "the display limit is applied after weighted final ranking");
    expect(results[0].score.lexical.documentation > 0.0,
           "the result preserves its score explanation");
}

void test_stable_ties_and_repeated_scores(
    const std::filesystem::path &directory) {
    const auto first_path = directory / "ties-first.sqlite";
    const auto second_path = directory / "ties-second.sqlite";
    remove_database(first_path);
    remove_database(second_path);
    const auto first = make_record("usr-a", "Wrap", {"wrap"}, 10);
    const auto second = make_record("usr-b", "Wrap", {"wrap"}, 20);

    scalps::DefinitionStorage first_storage(first_path);
    first_storage.replace_index({identity(), {}, {}, {second, first}});
    scalps::DefinitionStorage second_storage(second_path);
    second_storage.replace_index({identity(), {}, {}, {first, second}});

    const auto first_results =
        scalps::search_definitions(first_storage, "wrap", 10);
    const auto second_results =
        scalps::search_definitions(second_storage, "wrap", 10);
    const auto repeated = scalps::search_definitions(first_storage, "wrap", 10);
    expect(first_results.size() == 2 && second_results.size() == 2,
           "both tied definitions are returned");
    for (std::size_t index = 0; index < first_results.size(); ++index) {
        expect(first_results[index].definition.usr ==
                   second_results[index].definition.usr,
               "insertion order cannot change tied result order");
        expect(first_results[index].definition.usr ==
                   repeated[index].definition.usr,
               "repeated searches return the same definitions");
        expect_score_equal(
            first_results[index].score, repeated[index].score,
            "repeated searches return the same score contributions");
    }
    expect(first_results[0].definition.usr == "usr-a",
           "equal scores use stable definition identity order");
}

void test_query_and_limit_validation(const std::filesystem::path &path) {
    remove_database(path);
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {}});

    for (const auto query : {"", "   ", "::( )"}) {
        expect_search_error(
            [&] { (void)scalps::search_definitions(storage, query, 10); },
            "no searchable tokens",
            "queries without normalized tokens are rejected");
    }
    expect(scalps::search_definitions(storage, "wrap", 0).empty(),
           "a zero display limit returns no results after validation");
    expect(scalps::search_definitions(storage, "absent", 10).empty(),
           "a query without candidates returns no results");
}

void test_index_identity_validation(const std::filesystem::path &directory) {
    const auto incomplete_path = directory / "incomplete.sqlite";
    remove_database(incomplete_path);
    scalps::DefinitionStorage incomplete(incomplete_path);
    expect_search_error(
        [&] { (void)scalps::search_definitions(incomplete, "wrap", 10); },
        "identity metadata is missing",
        "an index without complete identity metadata is rejected");

    const auto extractor_path = directory / "extractor.sqlite";
    remove_database(extractor_path);
    scalps::DefinitionStorage extractor(extractor_path);
    auto extractor_identity = identity();
    --extractor_identity.extractor_version;
    extractor.replace_index({extractor_identity, {}, {}, {}});
    expect_search_error(
        [&] { (void)scalps::search_definitions(extractor, "wrap", 10); },
        "extractor version is incompatible",
        "an older extractor version is rejected");

    const auto ranking_path = directory / "ranking.sqlite";
    remove_database(ranking_path);
    scalps::DefinitionStorage ranking(ranking_path);
    auto ranking_identity = identity();
    ++ranking_identity.ranking_configuration_version;
    ranking.replace_index({ranking_identity, {}, {}, {}});
    expect_search_error(
        [&] { (void)scalps::search_definitions(ranking, "wrap", 10); },
        "ranking configuration version is incompatible",
        "an incompatible ranking configuration version is rejected");

    expect_search_error(
        [&] { (void)scalps::search_definitions(ranking, "wrap", 0); },
        "ranking configuration version is incompatible",
        "a zero limit does not bypass index validation");
}

} // namespace

int main(int argument_count, char **arguments) {
    if (argument_count != 2) {
        std::cerr << "usage: search_test TEST_DIRECTORY\n";
        return 2;
    }
    const std::filesystem::path directory = arguments[1];
    std::filesystem::create_directories(directory);
    test_final_ranking_and_display_limit(directory / "ranking.sqlite");
    test_stable_ties_and_repeated_scores(directory);
    test_query_and_limit_validation(directory / "query.sqlite");
    test_index_identity_validation(directory);
}
