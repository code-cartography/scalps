#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scalps/storage.hxx"
#include "scalps/text_analysis.hxx"
#include "scalps/definition.hxx"
#include "scalps/index_manifest.hxx"
#include "scalps/search.hxx"

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "candidate retrieval test failed: " << message << '\n';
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
    result.compilation_database_hash = "sha256:candidates";
    return result;
}

const scalps::SearchCandidate &find_candidate(
    const std::vector<scalps::SearchCandidate> &candidates,
    std::string_view usr) {
    for (const auto &candidate : candidates) {
        if (candidate.definition.usr == usr) {
            return candidate;
        }
    }
    std::cerr << "candidate retrieval test failed: missing candidate " << usr
              << '\n';
    std::exit(1);
}

void test_exact_names_and_deduplication(const std::filesystem::path &path) {
    remove_database(path);
    auto record = make_record("usr-wrap", "SetWrapMode",
                              {"fixture", "editor", "set", "wrap", "mode"}, 10);
    record.documentation = "SetWrapMode";
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {record}});

    const auto qualified = storage.candidates(
        scalps::analyze_query("  fixture::editor::SetWrapMode  "), 10);
    expect(qualified.size() == 1,
           "a definition found by every source is returned once");
    expect(qualified[0].evidence.exact_qualified_name,
           "qualified names match case-insensitively after outer trimming");
    expect(!qualified[0].evidence.exact_unqualified_name,
           "a qualified query is not an exact unqualified-name match");
    expect(qualified[0].evidence.identifier_token_matches == 5,
           "deduplication preserves identifier evidence");
    expect(qualified[0].evidence.lexical.total() > 0.0,
           "deduplication preserves lexical evidence");

    const auto unqualified =
        storage.candidates(scalps::analyze_query("setwrapmode"), 10);
    expect(unqualified.size() == 1 &&
               unqualified[0].evidence.exact_unqualified_name,
           "unqualified exact names are retrieved case-insensitively");
}

void test_identifier_multiset_and_identifier_only(
    const std::filesystem::path &path) {
    remove_database(path);
    auto repeated =
        make_record("usr-repeated", "OpaqueName", {"set", "set", "mode"}, 10);
    auto normalized =
        make_record("usr-normalized", "WrappingThing", {"wrap", "thing"}, 20);
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {repeated, normalized}});

    const auto repeated_results =
        storage.candidates(scalps::analyze_query("set set set"), 10);
    expect(find_candidate(repeated_results, "usr-repeated")
                   .evidence.identifier_token_matches == 2,
           "identifier matches use a multiset intersection");

    const auto normalized_results =
        storage.candidates(scalps::analyze_query("wrap"), 10);
    const auto &candidate =
        find_candidate(normalized_results, "usr-normalized");
    expect(candidate.evidence.identifier_token_matches == 1,
           "normalized identifier tokens generate candidates");
    expect(candidate.evidence.lexical.total() == 0.0,
           "identifier lookup can retrieve a definition that FTS does not");
}

void test_merged_candidates_receive_complete_evidence(
    const std::filesystem::path &path) {
    remove_database(path);
    auto first =
        make_record("usr-a", "SetWrapMode", {"set", "wrap", "mode"}, 10);
    auto second =
        make_record("usr-b", "SetWrapMode", {"set", "wrap", "mode"}, 20);
    auto later =
        make_record("usr-c", "SetWrapMode", {"set", "wrap", "mode"}, 30);
    later.documentation = "set wrap mode set wrap mode";
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {first, second, later}});

    const auto results =
        storage.candidates(scalps::analyze_query("SetWrapMode"), 2);
    const auto &candidate = find_candidate(results, "usr-c");
    expect(candidate.evidence.exact_unqualified_name,
           "an overload discovered outside the exact-name limit keeps its "
           "exact-name evidence");
    expect(candidate.evidence.identifier_token_matches == 3,
           "an overload discovered by FTS receives complete token evidence");
    expect(candidate.evidence.lexical.documentation > 0.0,
           "an overload discovered by FTS keeps its lexical evidence");
}

void test_field_match_values(const std::filesystem::path &path) {
    remove_database(path);
    auto record = make_record("usr-fields", "namebeacon", {"unrelated"}, 10);
    record.documentation = "docbeacon";
    record.signature = "sigbeacon";
    record.direct_calls = {"callbeacon"};
    record.referenced_fields = {"fieldbeacon"};
    record.referenced_types = {"typebeacon"};
    record.body = "bodybeacon";
    record.source_range.file = "pathbeacon.cxx";
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {record}});

    struct FieldCase {
        std::string_view query;
        double scalps::LexicalMatchValues::*field;
    };
    const std::vector<FieldCase> fields{
        {"namebeacon", &scalps::LexicalMatchValues::names},
        {"docbeacon", &scalps::LexicalMatchValues::documentation},
        {"sigbeacon", &scalps::LexicalMatchValues::signature},
        {"callbeacon", &scalps::LexicalMatchValues::direct_calls},
        {"fieldbeacon", &scalps::LexicalMatchValues::referenced_fields},
        {"typebeacon", &scalps::LexicalMatchValues::referenced_types},
        {"bodybeacon", &scalps::LexicalMatchValues::body},
        {"pathbeacon", &scalps::LexicalMatchValues::path},
    };
    for (const auto &field : fields) {
        const auto results =
            storage.candidates(scalps::analyze_query(field.query), 10);
        expect(results.size() == 1, "each FTS field generates a candidate");
        const auto &values = results[0].evidence.lexical;
        expect(values.*field.field > 0.0,
               "the matching FTS field has a positive strength");
        expect(values.total() == values.*field.field,
               "nonmatching FTS fields have zero strength");
    }
}

void test_query_punctuation_is_not_fts_syntax(
    const std::filesystem::path &path) {
    remove_database(path);
    auto record = make_record("usr-punctuation", "Other", {"other"}, 10);
    record.documentation = "bodybeacon operator";
    scalps::DefinitionStorage storage(path);
    storage.replace_index({identity(), {}, {}, {record}});

    const auto punctuation =
        storage.candidates(scalps::analyze_query("bodybeacon\" OR NOT ("), 10);
    expect(find_candidate(punctuation, "usr-punctuation")
                   .evidence.lexical.documentation > 0.0,
           "quotes and FTS keywords are treated as analyzed tokens");

    const auto symbol =
        storage.candidates(scalps::analyze_query("operator<<"), 10);
    expect(find_candidate(symbol, "usr-punctuation")
                   .evidence.lexical.documentation > 0.0,
           "symbolic operator punctuation does not break FTS retrieval");
}

void test_pool_boundary_and_stable_order(const std::filesystem::path &path) {
    remove_database(path);
    auto exact = make_record("usr-c", "wrap", {"wrap"}, 30);
    auto identifier =
        make_record("usr-b", "WrappingOnly", {"wrap", "only"}, 20);
    auto lexical = make_record("usr-a", "Other", {"other"}, 10);
    lexical.documentation = "wrap";
    scalps::DefinitionStorage storage(path);
    storage.replace_index(
        {identity(), {}, {}, {lexical, exact, identifier}});

    const auto none = storage.candidates(scalps::analyze_query("wrap"), 0);
    expect(none.empty(), "a zero candidate limit returns an empty pool");
    const auto one = storage.candidates(scalps::analyze_query("wrap"), 1);
    expect(one.size() == 1 && one[0].definition.usr == "usr-c",
           "the pool cap is applied after exact-name evidence contributes");
    const auto two = storage.candidates(scalps::analyze_query("wrap"), 2);
    expect(two.size() == 2 && two[1].definition.usr == "usr-b",
           "identifier evidence contributes before the merged pool is capped");
    const auto three = storage.candidates(scalps::analyze_query("wrap"), 3);
    expect(three.size() == 3 && three[2].definition.usr == "usr-a",
           "FTS-only evidence contributes before the merged pool is capped");
    const auto above = storage.candidates(scalps::analyze_query("wrap"), 10);
    expect(above.size() == 3,
           "a pool limit above the candidate count returns every candidate");

    const auto empty = storage.candidates(scalps::analyze_query(" !!! "), 10);
    expect(empty.empty(), "an empty normalized query has no candidates");

    remove_database(path.string() + ".second");
    scalps::DefinitionStorage second(path.string() + ".second");
    second.replace_index(
        {identity(), {}, {}, {identifier, exact, lexical}});
    const auto repeated = second.candidates(scalps::analyze_query("wrap"), 3);
    for (std::size_t index = 0; index < three.size(); ++index) {
        expect(three[index].definition.identity() ==
                   repeated[index].definition.identity(),
               "candidate order does not depend on insertion order");
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: candidate_retrieval_test <database>\n";
        return 2;
    }
    const std::filesystem::path path = argv[1];
    std::filesystem::create_directories(path.parent_path());
    test_exact_names_and_deduplication(path);
    test_identifier_multiset_and_identifier_only(path);
    test_merged_candidates_receive_complete_evidence(path);
    test_field_match_values(path);
    test_query_punctuation_is_not_fts_syntax(path);
    test_pool_boundary_and_stable_order(path);
}
