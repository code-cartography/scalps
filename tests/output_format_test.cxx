#include "scalps/output_format.hxx"
#include "scalps/storage.hxx"

#include <json/json.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "output format test failed: " << message << '\n';
        std::exit(1);
    }
}

Json::Value parse_document(const std::string &document) {
    expect(!document.empty() && document.back() == '\n',
           "the document ends in one newline");
    expect(document.size() == 1 || document[document.size() - 2] != '\n',
           "the document does not end in two newlines");

    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value parsed;
    std::string errors;
    expect(reader->parse(document.data(), document.data() + document.size(),
                         &parsed, &errors),
           "JsonCpp parses the complete document");
    return parsed;
}

scalps::IndexIdentity make_index_identity() {
    scalps::IndexIdentity identity;
    identity.schema_version = 12;
    identity.extractor_version = 34;
    identity.compilation_database_hash = "sha256:complete-index";
    identity.ranking_configuration_version = 56;
    identity.source_revision = "revision-789";
    return identity;
}

scalps::SearchResult make_result() {
    scalps::SearchResult result;
    result.definition.usr = "c:@F@convert#";
    result.definition.kind = scalps::DefinitionKind::conversion_function;
    result.definition.qualified_name = "fixture::Value::operator bool";
    result.definition.unqualified_name = "operator bool";
    result.definition.source_range = {
        "src/value.cxx",
        {7, 3, std::numeric_limits<std::size_t>::max() - 1},
        {9, 2, std::numeric_limits<std::size_t>::max()}};
    result.score.structural.exact_qualified_name = 1.25;
    result.score.structural.exact_unqualified_name = 2.5;
    result.score.structural.name_prefix = 3.75;
    result.score.structural.identifier_coverage = 4.125;
    result.score.structural.qualifier_coverage = 5.25;
    result.score.structural.ordered_identifier_coverage = 6.5;
    result.score.structural.unsupported_identifier_tokens = -7.75;
    result.score.structural.operation_agreement = 8.125;
    result.score.structural.operation_disagreement = -9.25;
    result.score.lexical.names = 10.5;
    result.score.lexical.documentation = 11.75;
    result.score.lexical.signature = 12.125;
    result.score.lexical.direct_calls = 13.25;
    result.score.lexical.referenced_fields = 14.5;
    result.score.lexical.referenced_types = 15.75;
    result.score.lexical.body = 16.125;
    result.score.lexical.path = std::nextafter(1.0, 2.0);
    return result;
}

Json::Value json_uint64(std::uint64_t value) {
    return Json::Value(static_cast<Json::UInt64>(value));
}

void test_complete_document_structure() {
    const auto identity = make_index_identity();
    const auto result = make_result();
    const auto document = scalps::serialize_search_response_json(
        "convert value", identity, {result});
    expect(document.find('\n') == document.size() - 1,
           "the JSON document is compact");
    const auto parsed = parse_document(document);

    Json::Value expected_structural{Json::objectValue};
    expected_structural["exact_qualified_name"] = 1.25;
    expected_structural["exact_unqualified_name"] = 2.5;
    expected_structural["name_prefix"] = 3.75;
    expected_structural["identifier_coverage"] = 4.125;
    expected_structural["qualifier_coverage"] = 5.25;
    expected_structural["ordered_identifier_coverage"] = 6.5;
    expected_structural["unsupported_identifier_tokens"] = -7.75;
    expected_structural["operation_agreement"] = 8.125;
    expected_structural["operation_disagreement"] = -9.25;

    Json::Value expected_lexical{Json::objectValue};
    expected_lexical["names"] = 10.5;
    expected_lexical["documentation"] = 11.75;
    expected_lexical["signature"] = 12.125;
    expected_lexical["direct_calls"] = 13.25;
    expected_lexical["referenced_fields"] = 14.5;
    expected_lexical["referenced_types"] = 15.75;
    expected_lexical["body"] = 16.125;
    expected_lexical["path"] = std::nextafter(1.0, 2.0);

    Json::Value expected_score{Json::objectValue};
    expected_score["total"] = result.score.total();
    expected_score["structural"] = std::move(expected_structural);
    expected_score["lexical"] = std::move(expected_lexical);

    Json::Value expected_identity{Json::objectValue};
    expected_identity["usr"] = "c:@F@convert#";
    expected_identity["file"] = "src/value.cxx";
    expected_identity["begin_byte_offset"] =
        json_uint64(std::numeric_limits<std::size_t>::max() - 1);

    Json::Value expected_begin{Json::objectValue};
    expected_begin["line"] = 7;
    expected_begin["column"] = 3;
    expected_begin["byte_offset"] =
        json_uint64(std::numeric_limits<std::size_t>::max() - 1);
    Json::Value expected_end{Json::objectValue};
    expected_end["line"] = 9;
    expected_end["column"] = 2;
    expected_end["byte_offset"] =
        json_uint64(std::numeric_limits<std::size_t>::max());
    Json::Value expected_range{Json::objectValue};
    expected_range["file"] = "src/value.cxx";
    expected_range["begin"] = std::move(expected_begin);
    expected_range["end"] = std::move(expected_end);

    Json::Value expected_result{Json::objectValue};
    expected_result["rank"] = 1;
    expected_result["qualified_name"] = "fixture::Value::operator bool";
    expected_result["unqualified_name"] = "operator bool";
    expected_result["kind"] = "conversion_function";
    expected_result["identity"] = std::move(expected_identity);
    expected_result["range"] = std::move(expected_range);
    expected_result["score"] = std::move(expected_score);

    Json::Value expected_index{Json::objectValue};
    expected_index["storage_schema_version"] = 12;
    expected_index["extractor_version"] = 34;
    expected_index["compilation_database_hash"] = "sha256:complete-index";
    expected_index["ranking_configuration_version"] = 56;
    expected_index["source_revision"] = "revision-789";

    Json::Value expected_results{Json::arrayValue};
    expected_results.append(std::move(expected_result));
    Json::Value expected_document{Json::objectValue};
    expected_document["schema_version"] = 1;
    expected_document["query"] = "convert value";
    expected_document["index"] = std::move(expected_index);
    expected_document["results"] = std::move(expected_results);

    if (parsed != expected_document) {
        std::cerr << "parsed document:\n"
                  << parsed << "expected document:\n"
                  << expected_document;
        expect(false, "the parsed structure and typed values match the version "
                      "1 document");
    }
    expect(parsed["results"][0]["rank"].isUInt64() &&
               parsed["results"][0]["range"]["begin"]["line"].isUInt64() &&
               parsed["results"][0]["range"]["end"]["byte_offset"].isUInt64(),
           "sizes and offsets use unsigned 64-bit JSON values");
    expect(parsed["results"][0]["range"]["end"]["byte_offset"].asUInt64() ==
               std::numeric_limits<std::size_t>::max(),
           "64-bit offsets are not narrowed");
    expect(parsed["results"][0]["score"]["total"].isDouble(),
           "scores use JSON double values");
}

void test_empty_results_and_absent_revision() {
    auto identity = make_index_identity();
    identity.source_revision.reset();
    const auto parsed = parse_document(
        scalps::serialize_search_response_json("absent", identity, {}));
    expect(parsed["results"].isArray() && parsed["results"].empty(),
           "an empty search has an empty results array");
    expect(parsed["index"]["source_revision"].isNull(),
           "an absent source revision is JSON null");
}

void test_stable_definition_kind_names() {
    const std::vector<scalps::DefinitionKind> kinds{
        scalps::DefinitionKind::function,
        scalps::DefinitionKind::method,
        scalps::DefinitionKind::constructor,
        scalps::DefinitionKind::destructor,
        scalps::DefinitionKind::conversion_function,
    };
    const std::vector<std::string> names{"function", "method", "constructor",
                                         "destructor", "conversion_function"};
    std::vector<scalps::SearchResult> results;
    for (const auto kind : kinds) {
        auto result = make_result();
        result.definition.kind = kind;
        results.push_back(std::move(result));
    }
    const auto parsed = parse_document(scalps::serialize_search_response_json(
        "kinds", make_index_identity(), results));
    for (Json::ArrayIndex index = 0; index < names.size(); ++index) {
        expect(parsed["results"][index]["kind"].asString() == names[index],
               "definition kinds use stable underscore-separated names");
    }
}

void expect_non_finite_rejected(const scalps::SearchResult &result,
                                std::string_view field) {
    try {
        (void)scalps::serialize_search_response_json(
            "invalid", make_index_identity(), {result});
    } catch (const scalps::OutputFormatError &error) {
        expect(std::string_view(error.what()).find(field) !=
                   std::string_view::npos,
               "the error identifies the non-finite score field");
        return;
    }
    expect(false, "a non-finite score is rejected");
}

void test_non_finite_scores_are_rejected() {
    auto nan = make_result();
    nan.score.structural.identifier_coverage =
        std::numeric_limits<double>::quiet_NaN();
    expect_non_finite_rejected(nan, "identifier_coverage");

    auto infinity = make_result();
    infinity.score.lexical.path = std::numeric_limits<double>::infinity();
    expect_non_finite_rejected(infinity, "path");

    auto finite_contributions_with_infinite_total = make_result();
    finite_contributions_with_infinite_total.score.structural.name_prefix =
        std::numeric_limits<double>::max();
    finite_contributions_with_infinite_total.score.lexical.names =
        std::numeric_limits<double>::max();
    expect_non_finite_rejected(finite_contributions_with_infinite_total,
                               "total");
}

} // namespace

int main() {
    test_complete_document_structure();
    test_empty_results_and_absent_revision();
    test_stable_definition_kind_names();
    test_non_finite_scores_are_rejected();
}
