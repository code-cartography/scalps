#include <json/config.h>
#include <json/forwards.h>
#include <json/reader.h>
#include <json/value.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <initializer_list>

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
           std::string(description) + " has the expected members");
}

struct ExpectedDefinition {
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

const std::map<std::string, ExpectedDefinition> &expected_definitions() {
    static const std::map<std::string, ExpectedDefinition> expected{
        {"fixture::Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction",
         {"Sch\xC3\xA9ma\"Quoted\\Backslash\nControl\tFunction", "function",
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
         {"SchemaMethod", "method", "schema/type.cxx", 6, 3, 101, 6, 38,
          136}},
        {"fixture::SchemaType::SchemaType",
         {"SchemaType", "constructor", "schema/type.cxx", 8, 1, 138, 10,
          2, 190}},
        {"fixture::SchemaType::~SchemaType",
         {"~SchemaType", "destructor", "schema/type.cxx", 12, 1, 192, 12,
          35, 226}},
        {"fixture::SchemaType::operator bool",
         {"operator bool", "conversion_function", "schema/type.cxx", 14, 1,
          228, 16, 2, 275}},
    };
    return expected;
}

void expect_position(const Json::Value &position, Json::UInt64 line,
                     Json::UInt64 column, Json::UInt64 offset, bool verbose) {
    if (verbose) {
        expect_members(position, {"line", "column", "byte_offset"},
                       "verbose source position");
    } else {
        expect_members(position, {"line", "column"},
                       "compact source position");
    }
    expect(position["line"].isUInt64() &&
               position["line"].asUInt64() == line &&
               position["column"].isUInt64() &&
               position["column"].asUInt64() == column,
           "source position has the expected one-based values");
    if (verbose) {
        expect(position["byte_offset"].isUInt64() &&
                   position["byte_offset"].asUInt64() == offset,
               "verbose source position has the expected byte offset");
    }
}

void expect_envelope(const Json::Value &document, bool verbose) {
    if (verbose) {
        expect_members(document, {"schema_version", "query", "index", "results"},
                       "verbose document");
    } else {
        expect_members(document, {"schema_version", "query", "results"},
                       "compact document");
    }
    expect(document["schema_version"].isInt() &&
               document["schema_version"].asInt() == 1 &&
               document["query"].isString() &&
               document["query"].asString() == "get schema",
           "document retains its schema version and exact query");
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

const ExpectedDefinition &expect_result_base(const Json::Value &result,
                                             Json::ArrayIndex position,
                                             bool verbose,
                                             std::set<std::string> &seen) {
    if (verbose) {
        expect_members(result,
                       {"rank", "qualified_name", "unqualified_name", "kind",
                        "id", "range", "score"},
                       "verbose result");
    } else {
        expect_members(result, {"rank", "qualified_name", "kind", "range"},
                       "compact result");
    }
    expect(result["rank"].isUInt64() &&
               result["rank"].asUInt64() == position + 1 &&
               result["qualified_name"].isString() &&
               result["kind"].isString(),
           "result base fields retain their types and values");
    const auto found =
        expected_definitions().find(result["qualified_name"].asString());
    expect(found != expected_definitions().end(),
           "result has an expected qualified name");
    expect(seen.insert(found->first).second,
           "each expected definition appears once");
    expect(result["kind"].asString() == found->second.kind,
           "definition kind has its stable spelling");

    const auto &range = result["range"];
    expect_members(range, {"file", "begin", "end"}, "source range");
    expect(range["file"].isString() &&
               range["file"].asString() == found->second.file,
           "range retains its project-relative file");
    expect_position(range["begin"], found->second.begin_line,
                    found->second.begin_column, found->second.begin_offset,
                    verbose);
    expect_position(range["end"], found->second.end_line,
                    found->second.end_column, found->second.end_offset,
                    verbose);
    return found->second;
}

void check_compact_cli(const Json::Value &document) {
    expect_envelope(document, false);
    const auto &results = document["results"];
    expect(results.isArray() && results.size() == expected_definitions().size(),
           "compact results contain every stable definition kind");
    std::set<std::string> seen;
    for (Json::ArrayIndex position = 0; position < results.size(); ++position) {
        (void)expect_result_base(results[position], position, false, seen);
    }
    expect(seen.size() == expected_definitions().size(),
           "compact output contains every expected definition");
}

void check_verbose_cli(const Json::Value &document,
                       std::string_view expected_revision) {
    expect_envelope(document, true);
    const auto &index = document["index"];
    expect_members(index,
                   {"storage_schema_version", "extractor_version",
                    "compilation_database_hash",
                    "ranking_configuration_version", "source_revision"},
                   "index identity");
    expect(index["storage_schema_version"].isInt() &&
               index["storage_schema_version"].asInt() == 6 &&
               index["extractor_version"].isInt() &&
               index["extractor_version"].asInt() == 5 &&
               index["ranking_configuration_version"].isInt() &&
               index["ranking_configuration_version"].asInt() == 3 &&
               index["compilation_database_hash"].isString() &&
               index["compilation_database_hash"].asString() ==
                   "sha256:version1-cli-fixture",
           "verbose index identity retains its types and values");
    if (expected_revision == "null") {
        expect(index["source_revision"].isNull(),
               "an absent source revision is null");
    } else {
        expect(index["source_revision"].isString() &&
                   index["source_revision"].asString() == expected_revision,
               "a present source revision retains its value");
    }

    const auto &results = document["results"];
    expect(results.isArray() && results.size() == expected_definitions().size(),
           "verbose results contain every stable definition kind");
    std::set<std::string> seen;
    std::set<std::string> ids;
    bool saw_zero = false;
    bool saw_negative = false;
    double previous_score = std::numeric_limits<double>::infinity();
    for (Json::ArrayIndex position = 0; position < results.size(); ++position) {
        const auto &result = results[position];
        const auto &definition =
            expect_result_base(result, position, true, seen);
        expect(result["unqualified_name"].isString() &&
                   result["unqualified_name"].asString() ==
                       definition.unqualified_name,
               "verbose output retains the unqualified name");
        const auto id = result["id"].asString();
        expect(result["id"].isString() && id.size() == 82 &&
                   id.rfind("definition:sha256:", 0) == 0 &&
                   std::all_of(id.begin() + 18, id.end(), [](char character) {
                       return (character >= '0' && character <= '9') ||
                              (character >= 'a' && character <= 'f');
                   }),
               "verbose output contains an opaque definition ID");
        expect(ids.insert(id).second, "verbose result IDs are distinct");
        const double score = expect_scores(result["score"], saw_zero,
                                           saw_negative);
        expect(score <= previous_score,
               "results are ordered by descending total score");
        previous_score = score;
    }
    expect(seen.size() == expected_definitions().size(),
           "verbose output contains every expected definition");
    expect(saw_zero, "verbose scores retain zero contributions");
    expect(saw_negative, "verbose scores retain negative contributions");
}

void check_consumer_fixture(const Json::Value &document) {
    expect_members(document, {"schema_version", "query", "results"},
                   "consumer fixture document");
    expect(document["schema_version"].isInt() &&
               document["schema_version"].asInt() == 1 &&
               document["query"].isString() &&
               document["query"].asString() == "set line wrap mode",
           "consumer fixture has its illustrative envelope values");
    const auto &results = document["results"];
    expect(results.isArray() && results.size() == 1,
           "consumer fixture has one representative result");
    const auto &result = results[0];
    expect_members(result, {"rank", "qualified_name", "kind", "range"},
                   "consumer fixture result");
    expect(result["rank"].isUInt64() && result["rank"].asUInt64() == 1 &&
               result["qualified_name"].isString() &&
               result["kind"].isString() &&
               result["kind"].asString() == "method",
           "consumer fixture result uses compact version 1 types");
    const auto &range = result["range"];
    expect_members(range, {"file", "begin", "end"},
                   "consumer fixture source range");
    expect(range["file"].isString(),
           "consumer fixture range file is a string");
    expect_position(range["begin"], 48, 1, 0, false);
    expect_position(range["end"], 56, 2, 0, false);
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: cli_json_check DOCUMENT MODE\n";
        return 2;
    }
    const auto document = parse_document(argv[1]);
    const std::string_view mode = argv[2];
    if (mode == "compact") {
        check_compact_cli(document);
    } else if (mode.rfind("verbose:", 0) == 0) {
        check_verbose_cli(document, mode.substr(8));
    } else if (mode == "fixture") {
        check_consumer_fixture(document);
    } else {
        std::cerr << "unknown CLI JSON check mode: " << mode << '\n';
        return 2;
    }
}
