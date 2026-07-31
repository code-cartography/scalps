# Machine-readable search output

This document specifies version 1 of the JSON document produced by `scalps search --format json`. The output format is independent of the SQLite storage schema.

## Compact document

A successful search writes one compact JSON object followed by one newline to standard output:

```json
{
  "schema_version": 1,
  "query": "set line wrap mode",
  "results": [
    {
      "rank": 1,
      "qualified_name": "Scintilla::Internal::Editor::SetWrapMode",
      "kind": "method",
      "range": {
        "file": "scintilla/src/EditorWrapping.cxx",
        "begin": {"line": 48, "column": 1},
        "end": {"line": 55, "column": 2}
      }
    }
  ]
}
```

The compact document is intended for ordinary editor and automation use. It contains the result order, display name, definition kind, and navigation range without ranking diagnostics or index implementation details.

## Verbose document

`scalps search --format json --verbose` and `scalps search --format json -v` add diagnostic fields while retaining every compact field:

```json
{
  "schema_version": 1,
  "query": "set line wrap mode",
  "index": {
    "storage_schema_version": 7,
    "extractor_version": 5,
    "compilation_database_hash": "sha256:0123456789abcdef",
    "ranking_configuration_version": 4,
    "source_revision": "0123456789abcdef"
  },
  "results": [
    {
      "rank": 1,
      "qualified_name": "Scintilla::Internal::Editor::SetWrapMode",
      "unqualified_name": "SetWrapMode",
      "kind": "method",
      "id": "definition:sha256:0123456789abcdef",
      "range": {
        "file": "scintilla/src/EditorWrapping.cxx",
        "begin": {"line": 48, "column": 1, "byte_offset": 1490},
        "end": {"line": 55, "column": 2, "byte_offset": 1680}
      },
      "score": {
        "total": 27.23,
        "structural": {
          "exact_qualified_name": 0.0,
          "exact_unqualified_name": 0.0,
          "name_prefix": 0.0,
          "identifier_coverage": 15.0,
          "qualifier_coverage": 0.0,
          "ordered_identifier_coverage": 1.5,
          "unsupported_identifier_tokens": 0.0,
          "operation_agreement": 9.0,
          "operation_disagreement": 0.0
        },
        "lexical": {
          "names": 0.0,
          "documentation": 0.77,
          "signature": 0.58,
          "direct_calls": 0.0,
          "referenced_fields": 0.0,
          "referenced_types": 0.38,
          "body": 0.0,
          "path": 0.0
        }
      }
    }
  ]
}
```

The opaque `id` is derived from the internal definition identity. Consumers may compare it for equality but must not parse it or infer information from its spelling. It remains the same while the internal identity components remain unchanged; source edits that move a definition can change it. Raw Clang identifiers are not part of the output format.

The detailed index identity describes the generation that produced the results. `storage_schema_version` identifies its SQLite layout, `extractor_version` identifies the definition extraction rules, `compilation_database_hash` identifies the normalized compilation commands, `ranking_configuration_version` identifies the scoring configuration, and `source_revision` reports the recorded project revision when one was available. These fields are useful when comparing diagnostic reports; they are not a freshness check, and consumers do not need to open the SQLite index to interpret the search document.

The index identity and scores are diagnostic data. Score values can change when the index, query, or ranking configuration changes and should not be displayed as user-facing measurements.

The whitespace in these examples is only for readability. Object field order, insignificant whitespace, and the choice of valid JSON escape spelling are not part of the format. Consumers must compare decoded strings and must ignore fields they do not recognize.

A reusable compact version 1 document is checked in at [`fixtures/search-response-v1.json`](fixtures/search-response-v1.json). It is intended for editor and automation development. Its query, definition name, path, source positions, and rank are illustrative; they vary with the indexed project and result set. The required fields, their types, the stable definition-kind spelling, the one-based rank, and the position and range conventions are version 1 format guarantees.

## Required fields and types

Every field listed in this section is required whenever its compact or verbose form applies. Version 1 has no optional fields: `source_revision` remains present with JSON `null` when its value is unavailable.

Every version 1 document has these required top-level fields:

- `schema_version` is the integer `1`. It identifies this output document format, not the index storage format.
- `query` is the search query string exactly as supplied to the search operation.
- `results` is an array in ranked order. A successful search with no matches uses an empty array; it does not omit the field or emit a special message.

Each compact `results` entry has these required fields:

- `rank` is an unsigned integer starting at one.
- `qualified_name` is a string.
- `kind` is one of `function`, `method`, `constructor`, `destructor`, or `conversion_function`. These underscore-separated spellings are stable.
- `range` contains the required string `file` and the required `begin` and `end` position objects. Each compact position contains unsigned integer `line` and `column` fields.

Verbose output adds these fields:

- The top-level `index` object contains the integer fields `storage_schema_version`, `extractor_version`, and `ranking_configuration_version`; the string field `compilation_database_hash`; and `source_revision`, which is either a string or JSON `null` when the project revision was unavailable.
- Each result contains the opaque string `id` and the string `unqualified_name`.
- Each `range.begin` and `range.end` position adds the unsigned integer `byte_offset`.
- Each result contains `score`, with the finite number `total` and the `structural` and `lexical` objects described below.

The verbose `structural` score object always contains the finite number fields `exact_qualified_name`, `exact_unqualified_name`, `name_prefix`, `identifier_coverage`, `qualifier_coverage`, `ordered_identifier_coverage`, `unsupported_identifier_tokens`, `operation_agreement`, and `operation_disagreement`. The verbose `lexical` score object always contains the finite number fields `names`, `documentation`, `signature`, `direct_calls`, `referenced_fields`, `referenced_types`, `body`, and `path`. Zero and negative contributions are included. Scores retain the stored `double` precision and are not rounded to the human display precision.

All paths are normalized project-relative paths using forward slashes with no `.` or `..` components. Lines and columns are one-based and count bytes rather than Unicode characters. Verbose byte offsets are zero-based and count bytes. The source range is half-open: `begin` identifies the first byte and `end` identifies the byte immediately after the definition's final token. All sizes and offsets are represented as unsigned 64-bit JSON integer values.

## Version 1 compatibility policy

Producers may add fields to version 1 objects without increasing `schema_version`. Consumers must ignore unknown fields at every object level so that these additions remain compatible. Producers may not remove or rename a required field, change a field's JSON type or meaning, or require new consumer behavior while reporting version 1. Any of those changes requires a new output schema version.

The top-level `schema_version` belongs only to this JSON search format. It changes independently from `storage_schema_version`, `extractor_version`, and `ranking_configuration_version`: an index layout, extraction-rule, or ranking-configuration change does not by itself change the output schema version, and an output schema change does not assign new values to those index versions.

## Streams and errors

A successful search, including a search with no results, returns exit status 0 and writes exactly one complete document followed by one newline to standard output. Warnings are written to standard error and do not alter the document.

Argument errors, a missing or incomplete index, an active index refresh, incompatible versions, storage failures, and search failures return exit status 2. They write diagnostics to standard error and leave standard output empty. A failure never writes a partial JSON document.

Human output remains the default and retains the same exit statuses. `--format` is a `search` option only; `scalps index` and `scalps status` remain human-readable because each would require a separately designed document.
