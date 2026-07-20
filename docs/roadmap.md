# Roadmap

## Prepare repository for publication on Github

...

## Potential future enhancements 

Current scalps roughly works like this:

`query words → literal/identifier/FTS candidates → structural ranker → results`

Future retrieval could add another candidate source while keeping the existing ranker’s strong preference for exact names, matching operations, and structural evidence.

### Fuzzy retrieval

Fuzzy retrieval tolerates small differences between the query and indexed terms. Techniques could include edit distance, prefix matching, token similarity, or broader synonym normalization.

Examples:

- `serialise response` could find `SerializeResponse`
- `initialze parser` could survive the typo and find `InitializeParser`
- `completion popup` might find code using `autocomplete list`
- `disconnect client` might find `CloseConnection`

This would offer better typo tolerance and help when the user remembers an approximate name. It is comparatively simple, local, and explainable. Its main risk is producing many superficially similar candidates, especially in a large codebase.

### Learned retrieval

Learned retrieval uses examples of successful searches to recognize relationships not encoded in fixed rules. The roadmap’s phrase “from observed workflows” suggests collecting data such as:

- the query someone entered;
- which result they opened or accepted;
- unsuccessful queries followed by a revised query;
- recurring query-to-definition associations.

That information could support several implementations:

- Learn project-specific aliases, such as `dialog` → `Window` or `buffer` → `Document`.
- Train or tune a candidate-scoring model.
- Use embeddings to retrieve definitions whose descriptions or implementations express a similar idea with different words.
- Learn which fields are useful for particular kinds of query.

For example, after observing that developers searching for `refresh syntax colors` consistently choose `StyleNeeded`, the system could retrieve that definition even though few query words appear literally in its name.

This would offer broader natural-language matching and adaptation to a project’s vocabulary. The costs are greater complexity, training data requirements, reduced explainability, model storage and runtime expense, and possible privacy concerns around recording searches.

### Why they should only add candidates

The roadmap explicitly says these methods should not override strong literal and structural evidence. A likely design is:

```text
literal candidates ─┐
fuzzy candidates   ─┼─ union/deduplicate → existing evidence-based ranking
learned candidates ─┘
```

Thus, an exact `SetWrapMode` query should still strongly favor `SetWrapMode`. Fuzzy or learned retrieval would mainly rescue definitions that never entered today’s candidate set; it would not promote a vague model guess above an exact structural match.

In short: fuzzy retrieval handles approximate spelling and wording, while learned retrieval handles conceptual and project-specific vocabulary gaps. Both would primarily improve recall—the chance that the correct definition is considered at all—while the current ranker protects result precision. The roadmap wisely leaves their exact form open until real search failures and performance costs can be measured.
