# Machine-readable search output

This document specifies version 1 of the JSON document produced by `scalps search --format json`. The command-line option will be added after the serialization boundary is complete. The output format is independent of the SQLite storage schema.

## Document shape

A successful search writes one compact JSON object followed by one newline to standard output:

```json
{
  "schema_version": 1,
  "query": "set line wrap mode",
  "index": {
    "storage_schema_version": 5,
    "extractor_version": 4,
    "compilation_database_hash": "sha256:0123456789abcdef",
    "ranking_configuration_version": 3,
    "source_revision": "0123456789abcdef"
  },
  "results": [
    {
      "rank": 1,
      "qualified_name": "Scintilla::Internal::Editor::SetWrapMode",
      "unqualified_name": "SetWrapMode",
      "kind": "method",
      "identity": {
        "usr": "c:@N@Scintilla@N@Internal@S@Editor@F@SetWrapMode#I#",
        "file": "scintilla/src/EditorWrapping.cxx",
        "begin_byte_offset": 1836
      },
      "range": {
        "file": "scintilla/src/EditorWrapping.cxx",
        "begin": {"line": 48, "column": 1, "byte_offset": 1836},
        "end": {"line": 56, "column": 2, "byte_offset": 2041}
      },
      "score": {
        "total": 31.56,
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
          "documentation": 0.0,
          "signature": 3.64,
          "direct_calls": 0.0,
          "referenced_fields": 0.0,
          "referenced_types": 2.42,
          "body": 0.0,
          "path": 0.0
        }
      }
    }
  ]
}
```

The whitespace in this example is only for readability. Object field order and insignificant whitespace are not part of the format. Consumers must ignore fields they do not recognize.

A reusable version 1 document is checked in at [`fixtures/search-response-v1.json`](fixtures/search-response-v1.json). It is intended for editor and automation development. Its query, index identity values, definition names and identity, path, source positions, rank, and score values are illustrative; they vary with the indexed project, source revision, result set, and ranking configuration. The required fields, their types, the stable definition-kind spelling, the one-based rank, and the position and range conventions are version 1 format guarantees.

## Required fields and types

Every version 1 document has these required top-level fields:

- `schema_version` is the integer `1`. It identifies this output document format, not the index storage format.
- `query` is the search query string exactly as supplied to the search operation.
- `index` is the identity of the complete index used by the search.
- `results` is an array in ranked order. A successful search with no matches uses an empty array; it does not omit the field or emit a special message.

The `index` object contains the required integer fields `storage_schema_version`, `extractor_version`, and `ranking_configuration_version`; the required string field `compilation_database_hash`; and `source_revision`, which is either a string or JSON `null` when the project revision was unavailable.

Each `results` entry has these required fields:

- `rank` is an unsigned integer starting at one.
- `qualified_name` and `unqualified_name` are strings.
- `kind` is one of `function`, `method`, `constructor`, `destructor`, or `conversion_function`. These underscore-separated spellings are stable.
- `identity` contains the required strings `usr` and `file`, plus the unsigned integer `begin_byte_offset`. Together these fields are the stable definition identity.
- `range` contains the required string `file` and the required `begin` and `end` position objects. Each position contains unsigned integer `line`, `column`, and `byte_offset` fields.
- `score` contains the required finite number `total` and the required `structural` and `lexical` objects.

The `structural` score object always contains the finite number fields `exact_qualified_name`, `exact_unqualified_name`, `name_prefix`, `identifier_coverage`, `qualifier_coverage`, `ordered_identifier_coverage`, `unsupported_identifier_tokens`, `operation_agreement`, and `operation_disagreement`. The `lexical` score object always contains the finite number fields `names`, `documentation`, `signature`, `direct_calls`, `referenced_fields`, `referenced_types`, `body`, and `path`. Zero and negative contributions are included. Scores retain the stored `double` precision and are not rounded to the human display precision.

All paths are normalized project-relative paths using forward slashes with no `.` or `..` components. Lines and columns are one-based and count bytes rather than Unicode characters. Byte offsets are zero-based and count bytes. The source range is half-open: `begin` identifies the first byte and `end` identifies the byte immediately after the definition's final token. All sizes and offsets are represented as unsigned 64-bit JSON integer values.

## Streams and errors

A successful search, including a search with no results, returns exit status 0 and writes exactly one complete document followed by one newline to standard output. Warnings are written to standard error and do not alter the document.

Argument errors, a missing or incomplete index, incompatible versions, storage failures, and search failures return exit status 2. They write diagnostics to standard error and leave standard output empty. A failure never writes a partial JSON document.
