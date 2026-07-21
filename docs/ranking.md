# Ranking

scalps ranks complete C++ definitions with a deterministic combination of structural symbol evidence and field-aware lexical evidence. This document describes query analysis, candidate generation, scoring, and stable ordering for ranking configuration version 4.

## Query analysis

Queries and indexed identifiers share ASCII-only, locale-independent analysis rules. Text is lowercased, ordinary punctuation separates tokens, CamelCase, acronym, snake_case, and letter-digit boundaries split identifier-shaped text, and recognized overloaded-operator spellings remain searchable tokens.

Token order and repetitions are retained for structural scoring. Lexical coverage uses distinct query tokens so repeating one query word does not increase a field's coverage fraction.

The normalization vocabulary is deliberately small and justified by observed searches:

- `wrapping` normalizes to `wrap`.
- `find` normalizes to `search`.
- Adjacent `AutoC` identifier pieces normalize to `autocomplete`.

The query operation is classified only from its first normalized token. Supported operations are `set`, `get`, `is`, `add`, `delete`, `show`, and `hide`. A symbol may express its operation anywhere in the unqualified name, which allows a name such as `AutoCShow` to agree with query operation `show`.

## Candidate generation

The candidate pool is the deterministic union of three retrieval sources:

- Case-insensitive exact qualified or unqualified name matches.
- Definitions sharing normalized identifier tokens with the query.
- SQLite FTS5 matches from names, documentation, signature, direct calls, referenced fields, referenced types, body, or path.

User text is analyzed and quoted into an FTS expression; it is never accepted as raw FTS syntax. Repeated query tokens are deduplicated for that expression.

Each retrieval source may contribute candidates before the pool is merged and deduplicated by definition identity. Search retrieves at least 100 candidates, or the requested display limit when it is larger, and applies the display limit only after final scoring. This over-fetch lets the ranker compare sibling definitions that may enter through different evidence fields.

## Structural name score

Strong name evidence is computed from the unqualified symbol name so namespace and class tokens do not create irrelevant coverage or extra-token penalties. Qualifier matches remain available as a separate lower-weight contribution.

The current structural weights are:

| Contribution | Weight or penalty |
|---|---:|
| Exact qualified name | 12 |
| Exact unqualified name | 10 |
| Proper unqualified token prefix | 4 |
| Unqualified identifier coverage | 20 × matched query-token fraction |
| Qualifier coverage | 1 × matched query-token fraction |
| Ordered unqualified coverage | 2 × ordered matched query-token fraction |
| Unsupported unqualified tokens | −2 per token |
| Operation agreement | 9 |
| Explicit operation disagreement | −12 |

Identifier coverage uses a multiset intersection, so a repeated query token can match only as many times as it appears in the symbol name. Ordered coverage uses the longest ordered common subsequence of query and unqualified-name tokens.

Exact qualified and unqualified evidence does not stack: an unscoped name that satisfies both flags receives the qualified tier. A proper name prefix is shorter than the full unqualified token sequence, so a complete name does not receive both complete and prefix treatment.

Operation evidence is added only when both the query and symbol have a recognized operation. An unclassified query or symbol receives neither agreement nor conflict evidence.

## Lexical field score

SQLite returns a BM25 strength for each stored FTS field. scalps converts the better, more-negative SQLite BM25 values into positive strengths and bounds each strength `s` as `s / (1 + s)`. It then applies the field weight and multiplies the contribution by the fraction of distinct query tokens present in that field.

The current lexical field weights are upper bounds before query coverage is applied:

| Field | Weight |
|---|---:|
| Names | 6 |
| Documentation | 4 |
| Signature | 3 |
| Direct calls | 2 |
| Referenced fields | 2 |
| Referenced types | 2 |
| Body | 0.5 |
| Path | 0.25 |

Strength bounding preserves BM25 ordering while preventing corpus-dependent BM25 magnitudes from overwhelming structural name evidence. Coverage scaling prevents a field matching only one query token from receiving its full weight. Bodies and paths remain useful supporting evidence but have deliberately lower weights because their text often mentions related operations incidentally.

## Final score and ordering

The final score is the sum of every structural and lexical contribution. Verbose search output preserves each nonzero component rather than reporting only an opaque total.

Candidates sort by descending total score. Equal totals sort by stable definition identity: Clang USR, project-relative file, and written begin byte offset. Insertion order does not affect results, and repeated searches against the same index produce identical order and score explanations.

## Changing ranking behavior

Changes to weights, score components, query interpretation used only at ranking time, or final ordering require a ranking-configuration version bump. Changes that alter stored identifier tokens or extracted definition fields require an extractor-version bump. Storage layout changes require a schema-version bump.

Focused tests should cover each changed contribution in isolation, sibling symbols with close names, explicit operation conflicts, and stable ordering. Real ranking defects should be captured as compact fixtures before adding broader vocabulary or more score components.
