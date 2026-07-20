#include <json/config.h>
#include <json/forwards.h>
#include <json/reader.h>
#include <json/value.h>
#include <json/writer.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstdint>
#include <optional>

#include "scalps/output_format.hxx"
#include "scalps/definition.hxx"
#include "scalps/search.hxx"
#include "scalps/storage.hxx"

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
    if (!reader->parse(document.data(), document.data() + document.size(),
                       &parsed, &errors)) {
        std::cerr << "JsonCpp parse error:\n" << errors;
        expect(false, "JsonCpp parses the complete document");
    }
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

void test_compact_document_structure() {
    const auto parsed = parse_document(scalps::serialize_search_response_json(
        "convert value", make_index_identity(), {make_result()}));

    Json::Value expected_begin{Json::objectValue};
    expected_begin["line"] = 7;
    expected_begin["column"] = 3;
    Json::Value expected_end{Json::objectValue};
    expected_end["line"] = 9;
    expected_end["column"] = 2;
    Json::Value expected_range{Json::objectValue};
    expected_range["file"] = "src/value.cxx";
    expected_range["begin"] = std::move(expected_begin);
    expected_range["end"] = std::move(expected_end);
    Json::Value expected_result{Json::objectValue};
    expected_result["rank"] = 1;
    expected_result["qualified_name"] = "fixture::Value::operator bool";
    expected_result["kind"] = "conversion_function";
    expected_result["range"] = std::move(expected_range);
    Json::Value expected_results{Json::arrayValue};
    expected_results.append(std::move(expected_result));
    Json::Value expected_document{Json::objectValue};
    expected_document["schema_version"] = 1;
    expected_document["query"] = "convert value";
    expected_document["results"] = std::move(expected_results);
    expect(parsed == expected_document,
           "compact output contains only search and navigation fields");
}

void test_verbose_document_structure() {
    const auto identity = make_index_identity();
    const auto result = make_result();
    const auto document = scalps::serialize_search_response_json(
        "convert value", identity, {result}, true);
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
    const auto id = parsed["results"][0]["id"].asString();
    expect(id.size() == 82 && id.rfind("definition:sha256:", 0) == 0,
           "verbose output uses an opaque SHA-256 definition ID");
    expected_result["id"] = id;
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
    expect(parsed["results"][0]["range"]["end"]["byte_offset"].isUInt64() &&
               parsed["results"][0]["range"]["end"]["byte_offset"].asUInt64() ==
                   std::numeric_limits<std::size_t>::max(),
           "an offset requiring 64 bits is not narrowed");
    expect(parsed["results"][0]["score"]["total"].isDouble(),
           "scores use JSON double values");
}

void test_empty_results_and_absent_revision() {
    auto identity = make_index_identity();
    identity.source_revision.reset();
    const auto parsed = parse_document(
        scalps::serialize_search_response_json("absent", identity, {}, true));
    expect(parsed["schema_version"].asInt() == 1 &&
               parsed["query"].asString() == "absent",
           "an empty search retains its schema version and exact query");
    const auto &index = parsed["index"];
    expect(index.isObject() && index["storage_schema_version"].asInt() == 12 &&
               index["extractor_version"].asInt() == 34 &&
               index["compilation_database_hash"].asString() ==
                   "sha256:complete-index" &&
               index["ranking_configuration_version"].asInt() == 56,
           "an empty search retains the complete index identity");
    expect(parsed["results"].isArray() && parsed["results"].empty(),
           "an empty search has an empty results array");
    expect(index["source_revision"].isNull(),
           "an absent source revision is JSON null");
}

void test_zero_scores_are_present() {
    auto result = make_result();
    result.score = {};
    const auto parsed = parse_document(scalps::serialize_search_response_json(
        "zero", make_index_identity(), {result}, true));
    const auto &score = parsed["results"][0]["score"];
    const std::vector<std::string> structural_fields{
        "exact_qualified_name",
        "exact_unqualified_name",
        "name_prefix",
        "identifier_coverage",
        "qualifier_coverage",
        "ordered_identifier_coverage",
        "unsupported_identifier_tokens",
        "operation_agreement",
        "operation_disagreement",
    };
    const std::vector<std::string> lexical_fields{
        "names",
        "documentation",
        "signature",
        "direct_calls",
        "referenced_fields",
        "referenced_types",
        "body",
        "path",
    };
    for (const auto &field : structural_fields) {
        expect(score["structural"][field].isDouble() &&
                   score["structural"][field].asDouble() == 0.0,
               "every zero structural contribution is present as a number");
    }
    for (const auto &field : lexical_fields) {
        expect(score["lexical"][field].isDouble() &&
                   score["lexical"][field].asDouble() == 0.0,
               "every zero lexical contribution is present as a number");
    }
    expect(score["total"].isDouble() && score["total"].asDouble() == 0.0,
           "a zero total is present as a number");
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
        "kinds", make_index_identity(), results, true));
    for (Json::ArrayIndex index = 0; index < names.size(); ++index) {
        expect(parsed["results"][index]["kind"].asString() == names[index],
               "definition kinds use stable underscore-separated names");
        expect(parsed["results"][index]["rank"].asUInt64() == index + 1,
               "multi-result ranks are one-based and consecutive");
    }
}

void expect_non_finite_rejected(const scalps::SearchResult &result,
                                std::string_view field) {
    try {
        (void)scalps::serialize_search_response_json(
            "invalid", make_index_identity(), {result}, true);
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

void test_compact_output_ignores_diagnostic_scores() {
    auto result = make_result();
    result.score.structural.identifier_coverage =
        std::numeric_limits<double>::quiet_NaN();
    const auto parsed = parse_document(scalps::serialize_search_response_json(
        "compact", make_index_identity(), {result}));
    expect(!parsed["results"][0].isMember("score"),
           "compact output does not inspect or emit diagnostic scores");
}

} // namespace

int main() {
    test_compact_document_structure();
    test_verbose_document_structure();
    test_empty_results_and_absent_revision();
    test_zero_scores_are_present();
    test_stable_definition_kind_names();
    test_non_finite_scores_are_rejected();
    test_compact_output_ignores_diagnostic_scores();
}
