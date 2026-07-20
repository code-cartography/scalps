#include <json/config.h>
#include <json/value.h>
#include <json/writer.h>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <cstddef>
#include <optional>
#include <vector>

#include "scalps/output_format.hxx"
#include "sha256.hxx"
#include "scalps/definition.hxx"
#include "scalps/search.hxx"
#include "scalps/storage.hxx"

namespace scalps {
namespace {

Json::Value json_string(std::string_view value) {
    return Json::Value(value.data(), value.data() + value.size());
}

Json::Value json_size(std::size_t value) {
    static_assert(sizeof(std::size_t) <= sizeof(Json::UInt64));
    return Json::Value(static_cast<Json::UInt64>(value));
}

Json::Value json_position(const SourcePosition &position, bool verbose) {
    Json::Value output{Json::objectValue};
    output["line"] = json_size(position.line);
    output["column"] = json_size(position.column);
    if (verbose) {
        output["byte_offset"] = json_size(position.byte_offset);
    }
    return output;
}

std::string result_id(const DefinitionIdentity &identity) {
    internal::Sha256 hash;
    hash.add_part(identity.usr);
    hash.add_part(identity.file);
    hash.add_part(std::to_string(identity.begin_byte_offset));
    return "definition:" + hash.finish();
}

Json::Value json_score(double value, std::string_view name) {
    if (!std::isfinite(value)) {
        throw OutputFormatError("cannot serialize non-finite score field " +
                                std::string(name));
    }
    return Json::Value(value);
}

Json::Value json_structural_score(const StructuralNameScore &score) {
    Json::Value output{Json::objectValue};
    output["exact_qualified_name"] =
        json_score(score.exact_qualified_name, "exact_qualified_name");
    output["exact_unqualified_name"] =
        json_score(score.exact_unqualified_name, "exact_unqualified_name");
    output["name_prefix"] = json_score(score.name_prefix, "name_prefix");
    output["identifier_coverage"] =
        json_score(score.identifier_coverage, "identifier_coverage");
    output["qualifier_coverage"] =
        json_score(score.qualifier_coverage, "qualifier_coverage");
    output["ordered_identifier_coverage"] = json_score(
        score.ordered_identifier_coverage, "ordered_identifier_coverage");
    output["unsupported_identifier_tokens"] = json_score(
        score.unsupported_identifier_tokens, "unsupported_identifier_tokens");
    output["operation_agreement"] =
        json_score(score.operation_agreement, "operation_agreement");
    output["operation_disagreement"] =
        json_score(score.operation_disagreement, "operation_disagreement");
    return output;
}

Json::Value json_lexical_score(const LexicalFieldScore &score) {
    Json::Value output{Json::objectValue};
    output["names"] = json_score(score.names, "names");
    output["documentation"] = json_score(score.documentation, "documentation");
    output["signature"] = json_score(score.signature, "signature");
    output["direct_calls"] = json_score(score.direct_calls, "direct_calls");
    output["referenced_fields"] =
        json_score(score.referenced_fields, "referenced_fields");
    output["referenced_types"] =
        json_score(score.referenced_types, "referenced_types");
    output["body"] = json_score(score.body, "body");
    output["path"] = json_score(score.path, "path");
    return output;
}

Json::Value json_result(std::size_t rank, const SearchResult &result,
                        bool verbose) {
    const auto &definition = result.definition;

    Json::Value range{Json::objectValue};
    range["file"] = definition.source_range.file;
    range["begin"] = json_position(definition.source_range.begin, verbose);
    range["end"] = json_position(definition.source_range.end, verbose);

    Json::Value output{Json::objectValue};
    output["rank"] = json_size(rank);
    output["qualified_name"] = definition.qualified_name;
    output["kind"] = std::string(definition_kind_name(definition.kind));
    output["range"] = std::move(range);
    if (verbose) {
        Json::Value score{Json::objectValue};
        score["structural"] = json_structural_score(result.score.structural);
        score["lexical"] = json_lexical_score(result.score.lexical);
        score["total"] = json_score(result.score.total(), "total");
        output["id"] = result_id(definition.identity());
        output["unqualified_name"] = definition.unqualified_name;
        output["score"] = std::move(score);
    }
    return output;
}

Json::Value json_index_identity(const IndexIdentity &identity) {
    Json::Value output{Json::objectValue};
    output["storage_schema_version"] = identity.schema_version;
    output["extractor_version"] = identity.extractor_version;
    output["compilation_database_hash"] = identity.compilation_database_hash;
    output["ranking_configuration_version"] =
        identity.ranking_configuration_version;
    if (identity.source_revision) {
        output["source_revision"] = *identity.source_revision;
    } else {
        output["source_revision"] = Json::Value{};
    }
    return output;
}

} // namespace

std::string serialize_search_response_json(
    std::string_view query, const IndexIdentity &index,
    const std::vector<SearchResult> &results, bool verbose) {
    Json::Value result_array{Json::arrayValue};
    for (std::size_t position = 0; position < results.size(); ++position) {
        result_array.append(
            json_result(position + 1, results[position], verbose));
    }

    Json::Value document{Json::objectValue};
    document["schema_version"] = current_search_output_schema_version;
    document["query"] = json_string(query);
    if (verbose) {
        document["index"] = json_index_identity(index);
    }
    document["results"] = std::move(result_array);

    Json::StreamWriterBuilder writer;
    writer["commentStyle"] = "None";
    writer["indentation"] = "";
    writer["precision"] = std::numeric_limits<double>::max_digits10;
    writer["precisionType"] = "significant";
    writer["useSpecialFloats"] = false;
    return Json::writeString(writer, document) + '\n';
}

} // namespace scalps
