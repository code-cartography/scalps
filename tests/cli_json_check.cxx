#include <json/json.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "CLI JSON check failed: " << message << '\n';
        std::exit(1);
    }
}

Json::Value parse_document(const char *path) {
    std::ifstream input(path, std::ios::binary);
    expect(input.good(), "the JSON document can be opened");
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = true;
    Json::Value document;
    std::string errors;
    expect(Json::parseFromStream(builder, input, &document, &errors),
           "the complete document parses with JsonCpp");
    return document;
}

void expect_members(const Json::Value &value,
                    const std::set<std::string> &expected,
                    std::string_view description) {
    expect(value.isObject(), std::string(description) + " is an object");
    const auto actual_names = value.getMemberNames();
    const std::set<std::string> actual(actual_names.begin(),
                                       actual_names.end());
    expect(actual == expected,
           std::string(description) + " has every required member");
}

struct ExpectedDefinition {
    std::string usr;
    std::string unqualified_name;
    std::string kind;
    std::string file;
    Json::UInt64 begin_line;
    Json::UInt64 begin_column;
    Json::UInt64 begin_offset;
    Json::UInt64 end_line;
    Json::UInt64 end_column;
    Json::UInt64 end_offset;
};

void expect_position(const Json::Value &position, Json::UInt64 line,
                     Json::UInt64 column, Json::UInt64 offset) {
    expect_members(position, {"line", "column", "byte_offset"},
                   "source position");
    expect(position["line"].isUInt64() &&
               position["line"].asUInt64() == line &&
               position["column"].isUInt64() &&
               position["column"].asUInt64() == column &&
               position["byte_offset"].isUInt64() &&
               position["byte_offset"].asUInt64() == offset,
           "source position has the expected unsigned values");
}

double expect_scores(const Json::Value &score, bool &saw_zero,
                     bool &saw_negative) {
    expect_members(score, {"total", "structural", "lexical"}, "score");
    const std::vector<std::string> structural{
        "exact_qualified_name", "exact_unqualified_name", "name_prefix",
        "identifier_coverage", "qualifier_coverage",
        "ordered_identifier_coverage", "unsupported_identifier_tokens",
        "operation_agreement", "operation_disagreement"};
    const std::vector<std::string> lexical{
        "names", "documentation", "signature", "direct_calls",
        "referenced_fields", "referenced_types", "body", "path"};
    expect_members(score["structural"],
                   std::set<std::string>(structural.begin(), structural.end()),
                   "structural score");
    expect_members(score["lexical"],
                   std::set<std::string>(lexical.begin(), lexical.end()),
                   "lexical score");

    double sum = 0.0;
    for (const auto *group : {&score["structural"], &score["lexical"]}) {
        for (const auto &name : group->getMemberNames()) {
            const auto &value = (*group)[name];
            expect(value.isDouble() && std::isfinite(value.asDouble()),
                   "every score contribution is a finite JSON number");
            saw_zero = saw_zero || value.asDouble() == 0.0;
            saw_negative = saw_negative || value.asDouble() < 0.0;
            sum += value.asDouble();
        }
    }
    expect(score["total"].isDouble() &&
               std::isfinite(score["total"].asDouble()),
           "the total score is a finite JSON number");
    expect(std::abs(score["total"].asDouble() - sum) < 1e-12,
           "the total equals all structural and lexical contributions");
    return score["total"].asDouble();
}

void check_version1_cli(const Json::Value &document,
                        std::string_view expected_revision) {
    expect_members(document, {"schema_version", "query", "index", "results"},
                   "document");
    expect(document["schema_version"].isInt() &&
               document["schema_version"].asInt() == 1,
           "schema_version is integer 1");
    expect(document["query"].isString() &&
               document["query"].asString() == "get schema",
           "query retains its exact value");

    const auto &index = document["index"];
    expect_members(index,
                   {"storage_schema_version", "extractor_version",
                    "compilation_database_hash",
                    "ranking_configuration_version", "source_revision"},
                   "index identity");
    expect(index["storage_schema_version"].isInt() &&
               index["storage_schema_version"].asInt() == 5 &&
               index["extractor_version"].isInt() &&
               index["extractor_version"].asInt() == 4 &&
               index["ranking_configuration_version"].isInt() &&
               index["ranking_configuration_version"].asInt() == 3 &&
               index["compilation_database_hash"].isString() &&
               index["compilation_database_hash"].asString() ==
                   "sha256:version1-cli-fixture",
           "index identity values retain their types and values");
    if (expected_revision == "null") {
        expect(index["source_revision"].isNull(),
               "an absent source revision is null");
    } else {
        expect(index["source_revision"].isString() &&
                   index["source_revision"].asString() == expected_revision,
               "a present source revision retains its value");
    }

    const std::map<std::string, ExpectedDefinition> expected{
        {"fixture::Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction",
         {"c:@F@Sch\xC3\xA9ma\\\"Function\\path#\n\t",
          "Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction", "function",
          "schema/na\xC3\xAFve \"quoted\"\t/function.cxx",
          static_cast<Json::UInt64>(
              std::numeric_limits<std::uint32_t>::max()) +
              2,
          static_cast<Json::UInt64>(
              std::numeric_limits<std::uint32_t>::max()) +
              3,
          static_cast<Json::UInt64>(
              std::numeric_limits<Json::Int64>::max()) -
              83,
          static_cast<Json::UInt64>(
              std::numeric_limits<std::uint32_t>::max()) +
              5,
          static_cast<Json::UInt64>(
              std::numeric_limits<std::uint32_t>::max()) +
              4,
          static_cast<Json::UInt64>(
              std::numeric_limits<Json::Int64>::max())}},
        {"fixture::SchemaType::SchemaMethod",
         {"c:@S@SchemaType@F@SchemaMethod#", "SchemaMethod", "method",
          "schema/type.cxx", 6, 3, 101, 6, 38, 136}},
        {"fixture::SchemaType::SchemaType",
         {"c:@S@SchemaType@F@SchemaType#", "SchemaType", "constructor",
          "schema/type.cxx", 8, 1, 138, 10, 2, 190}},
        {"fixture::SchemaType::~SchemaType",
         {"c:@S@SchemaType@F@~SchemaType#", "~SchemaType", "destructor",
          "schema/type.cxx", 12, 1, 192, 12, 35, 226}},
        {"fixture::SchemaType::operator bool",
         {"c:@S@SchemaType@F@operator bool#1", "operator bool",
          "conversion_function", "schema/type.cxx", 14, 1, 228, 16, 2,
          275}},
    };

    const auto &results = document["results"];
    expect(results.isArray() && results.size() == expected.size(),
           "results contain every stable definition kind");
    std::set<std::string> seen;
    bool saw_zero = false;
    bool saw_negative = false;
    double previous_score = std::numeric_limits<double>::infinity();
    for (Json::ArrayIndex position = 0; position < results.size(); ++position) {
        const auto &result = results[position];
        expect_members(result,
                       {"rank", "qualified_name", "unqualified_name", "kind",
                        "identity", "range", "score"},
                       "result");
        expect(result["rank"].isUInt64() &&
                   result["rank"].asUInt64() == position + 1,
               "result ranks are one-based and consecutive");
        expect(result["qualified_name"].isString() &&
                   result["unqualified_name"].isString() &&
                   result["kind"].isString(),
               "result names and kind are strings");
        const auto found = expected.find(result["qualified_name"].asString());
        expect(found != expected.end(), "result has an expected qualified name");
        const auto &definition = found->second;
        expect(seen.insert(found->first).second,
               "each expected definition appears once");
        expect(result["kind"].asString() == definition.kind,
               "definition kind has its stable spelling");
        expect(result["unqualified_name"].asString() ==
                   definition.unqualified_name,
               "unqualified name retains its exact value");

        const auto &identity_value = result["identity"];
        expect_members(identity_value, {"usr", "file", "begin_byte_offset"},
                       "definition identity");
        expect(identity_value["usr"].isString() &&
                   identity_value["usr"].asString() == definition.usr &&
                   identity_value["file"].isString() &&
                   identity_value["file"].asString() == definition.file &&
                   identity_value["begin_byte_offset"].isUInt64() &&
                   identity_value["begin_byte_offset"].asUInt64() ==
                       definition.begin_offset,
               "stable identity components retain their values");

        const auto &range = result["range"];
        expect_members(range, {"file", "begin", "end"}, "source range");
        expect(range["file"].isString() &&
                   range["file"].asString() == definition.file,
               "range retains its project-relative file");
        expect_position(range["begin"], definition.begin_line,
                        definition.begin_column, definition.begin_offset);
        expect_position(range["end"], definition.end_line,
                        definition.end_column, definition.end_offset);
        expect(definition.begin_offset < definition.end_offset,
               "byte range is nonempty and half-open");

        const double score = expect_scores(result["score"], saw_zero,
                                           saw_negative);
        expect(score <= previous_score,
               "results are ordered by descending total score");
        previous_score = score;
    }
    expect(seen.size() == expected.size(), "all definition kinds were seen");
    expect(saw_zero, "score records retain zero contributions");
    expect(saw_negative, "score records retain negative contributions");
}

void check_consumer_fixture(const Json::Value &document) {
    expect_members(document, {"schema_version", "query", "index", "results"},
                   "consumer fixture document");
    expect(document["schema_version"].isInt() &&
               document["schema_version"].asInt() == 1 &&
               document["query"].isString() &&
               document["query"].asString() == "set line wrap mode",
           "consumer fixture has its illustrative envelope values");

    const auto &index = document["index"];
    expect_members(index,
                   {"storage_schema_version", "extractor_version",
                    "compilation_database_hash",
                    "ranking_configuration_version", "source_revision"},
                   "consumer fixture index identity");
    expect(index["storage_schema_version"].isInt() &&
               index["extractor_version"].isInt() &&
               index["ranking_configuration_version"].isInt() &&
               index["compilation_database_hash"].isString() &&
               index["source_revision"].isString(),
           "consumer fixture index identity uses version 1 types");

    const auto &results = document["results"];
    expect(results.isArray() && results.size() == 1,
           "consumer fixture has one representative result");
    const auto &result = results[0];
    expect_members(result,
                   {"rank", "qualified_name", "unqualified_name", "kind",
                    "identity", "range", "score"},
                   "consumer fixture result");
    expect(result["rank"].isUInt64() && result["rank"].asUInt64() == 1 &&
               result["qualified_name"].isString() &&
               result["unqualified_name"].isString() &&
               result["kind"].isString() &&
               result["kind"].asString() == "method",
           "consumer fixture result uses version 1 scalar types");

    const auto &identity = result["identity"];
    expect_members(identity, {"usr", "file", "begin_byte_offset"},
                   "consumer fixture definition identity");
    expect(identity["usr"].isString() && identity["file"].isString() &&
               identity["begin_byte_offset"].isUInt64(),
           "consumer fixture identity uses version 1 types");

    const auto &range = result["range"];
    expect_members(range, {"file", "begin", "end"},
                   "consumer fixture source range");
    expect(range["file"].isString(),
           "consumer fixture range file is a string");
    expect_position(range["begin"], 48, 1, 1836);
    expect_position(range["end"], 56, 2, 2041);

    bool saw_zero = false;
    bool saw_negative = false;
    (void)expect_scores(result["score"], saw_zero, saw_negative);
    expect(saw_zero, "consumer fixture retains zero score contributions");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: cli_json_check DOCUMENT EXPECTED_REVISION\n";
        return 2;
    }
    const auto document = parse_document(argv[1]);
    if (std::string_view(argv[2]) == "fixture") {
        check_consumer_fixture(document);
    } else {
        check_version1_cli(document, argv[2]);
    }
}
