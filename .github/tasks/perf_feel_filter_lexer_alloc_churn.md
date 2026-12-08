---
template: fix_bug.md + improve_perf.md
agent: performance-optimizer      # Phase 1 (correctness) may be executed by the general agent
status: in-progress
category: bug-fix + performance
priority: high
estimated-effort: "16-24 hours"
actual-effort: ""
---

# Task: Fix FEEL Filter/Lexer Bugs and Allocation Churn Exposed by the TripPlanner Heap Profile

Fix two FEEL correctness bugs that make a large boxed-context literal decision fail on every evaluation, then remove the allocation churn of the failure path and of the copy-heavy evaluation path, without adding runtime-initialized static state.

## Context

**Background and motivation**

- Source: TripPlanner heap profile `Command_TripPlanner_21_00.prof` (QOHeap, one request). TripPlanner consumes Orion v2.2.5 through its vcpkg port (`vcpkg/ports/orion/portfile.cmake`, `REF v2.2.5`).
- Orion baseline: **v2.2.5**, commit `752ad1d` (`main` HEAD). All line numbers below were verified against this commit. Profile line numbers are return addresses and may be 1 line off.
- Profile totals: 77,440 allocs / 34.14 MB per request; `orion::` frames: 35,685 allocs (46%) / 4.39 MB. Alloc count = free count, so this is churn, not a leak.

| Frame (inclusive) | Bytes | Allocs | Cause (verified) |
|---|---|---|---|
| `feel::Lexer::tokenize` ([lexer.cpp](../../src/bre/feel/lexer.cpp#L151)) | 1.33 MB | 55 | `reserve(size/3 + 3)` of 32-byte `Token`s: ~187 KB per call on a 17.6 KB expression |
| `feel::Evaluator::evaluate` ([evaluator.cpp](../../src/bre/feel/evaluator.cpp#L596)) | 476 KB | 7 | rethrow builds `"FEEL expression evaluation failed: " + <full expression> + ...` |
| `trim_copy` ([evaluator.cpp](../../src/bre/feel/evaluator.cpp#L291)) | 140 KB | 14 | 2 full copies of the expression before the cheap `back() != ']'` rejection |
| `ASTNode::evaluate` ([ast_node.cpp](../../src/bre/ast_node.cpp#L410), [L430](../../src/bre/ast_node.cpp#L430), [L1568](../../src/bre/ast_node.cpp#L1568)) | — | high | `json` copies of variables, contexts, `for`/quantifier scopes |
| `BusinessKnowledgeModel::invoke` ([business_knowledge_model.cpp](../../src/bre/business_knowledge_model.cpp#L101)) | — | 3,153 | full `input` copy per BKM call |
| `DecisionTable::find_matching_rules` ([dmn_model.cpp](../../src/bre/dmn_model.cpp#L273)) | — | — | implicit-value context copy per input column, function-call entries re-parsed |
| `BKMManager::create_bkm_map` ([bkm_manager.cpp](../../src/bre/bkm_manager.cpp#L157)) | — | 345 | new `std::map` per `evaluate` and per literal decision |

**Root cause of most bytes**

A DMN boxed `<context>` decision in the TripPlanner tax model becomes a 17,595-char `{...}.result` FEEL string (2,073 tokens) that **always fails**:

1. **Bug A (lexer).** In `]` handling ([lexer.cpp](../../src/bre/feel/lexer.cpp#L105-L121)), `]` becomes `LPAREN` (open-interval alias `]a..b]`) when the previous token is `KEYWORD` (which includes `null`/`true`/`false`) and the next non-space char starts a value. `xs[b != null] return ...` therefore loses its closing bracket and the parser throws "Expected ']' after filter expression" ([parser.cpp](../../src/bre/feel/parser.cpp#L502)). The lexer has no bracket-depth tracking.
2. **Bug B (filter scope).** `FILTER_EXPR` ([ast_node.cpp](../../src/bre/ast_node.cpp#L1691-L1764)) first evaluates the predicate against the *outer* `input` to detect a numeric index (L1707). Item fields are undefined there, so `resolveVariable` throws "Undefined variable" ([ast_node.cpp](../../src/bre/ast_node.cpp#L330)); the AST path does not catch it.

Failure chain per evaluation: cached AST throws → `LiteralDecision::evaluate` catches and falls back to `evaluate_bkm_expression` ([dmn_model.cpp](../../src/bre/dmn_model.cpp#L773-L794)) → text pre-passes (2× `trim_copy`) → re-tokenize (187 KB reserve) → re-parse → evaluate throws again → 17.7 KB message → engine catch discards it, result `null` (the engine catches in [engine.cpp](../../src/api/engine.cpp#L335) and [L382-L400](../../src/api/engine.cpp#L382-L400) do not log the message).

TripPlanner-side measurement (500 evaluations, global `operator new` counter):

| Model | µs/eval | allocs/eval | bytes/eval |
|---|---|---|---|
| Full model | 645 | 5,166 | 555 KB |
| Failing decision removed | 270 | 3,932 | 195 KB |

The failure costs ~58% of the time and ~65% of the bytes; the rest comes from structural copies (Phase 3).

**Threading model (constraint for every change)**

- README states "Single-threaded usage model (share-nothing across threads)"; `BusinessRulesEngine::evaluate()` is `const`.
- TripPlanner owns one engine per DMN model and calls `const evaluate()` from request threads without a lock (`ContractedEngine.h`, `BreCache.h`). The engine's `RegexCache` is already guarded by a `std::shared_mutex`.
- Therefore: **no change may add state that is written during `evaluate()`** unless it is owned by the engine/`EvaluationContext` instance and synchronized like `RegexCache`. Prefer data built at load time and immutable afterwards. Changing the documented thread-safety guarantee is out of scope.

**Related tasks**

- [perf_memory_allocation_optimization.md](perf_memory_allocation_optimization.md) (`status: not-started`, partially merged): reuse its baseline methodology. Its retrospective says P2-B/P2-C were not done, but HEAD already uses `std::string_view` in `Lexer::input_` and `Token::text` ([lexer.hpp](../../include/orion/bre/feel/lexer.hpp#L102-L150)). Verify each item with `git log -p` before redoing it.
- [perf_feel_parse_evaluate_optimization.md](perf_feel_parse_evaluate_optimization.md) (`status: in-progress`): touches `evaluator.cpp`, `lexer.cpp`, `parser.cpp`, `ast_node.cpp`. Confirm its state with the user before Phase 2; avoid conflicting edits.
- [perf_reduce_allocations.md](perf_reduce_allocations.md): AST arena allocation. Out of scope here.

**Confidentiality**

The TripPlanner DMN models and inputs are confidential business content. **Do not copy them, their names, or their values into the Orion repo** (code, tests, comments, commit messages). Use synthetic fixtures with generic names that reproduce the same FEEL constructs.

## Scope

**Included in this task:**
- [x] Phase 0: baseline (unit tests, TCK regression baseline, benchmarks incl. a new profile-shaped benchmark, static-init guard)
- [x] Phase 1: Bug A (lexer bracket alias) and Bug B (filter predicate scope), with regression tests
- [ ] Phase 2: cheap failure/fallback path (no full-text copies, bounded messages, right-sized token reserve, no redundant re-parse)
- [ ] Phase 3: structural allocation reductions (engine/BKM/context/`for`/filter copies, BKM map, function-call unary entries)
- [x] Phase 4: final verification, version bump to v2.2.6, TripPlanner hand-off note (tagging/release left to the user)

**Explicitly excluded:**
- Public API changes (e.g. single-decision evaluation): separate feature task.
- Arena allocator / AST allocation redesign: [perf_reduce_allocations.md](perf_reduce_allocations.md).
- Changing the documented thread-safety guarantee of `BusinessRulesEngine`.
- Creating `CHANGELOG.md` (README links to it, but it does not exist): only on explicit user request.
- Any TripPlanner change: done after the Orion release via a vcpkg port bump.

## Mandatory Constraints (apply to every phase)

1. **No runtime-initialized static state** ([CODING_STANDARDS.md](../../CODING_STANDARDS.md) "Static and Global State"):
   - Every new function-local `static`, namespace-scope variable, `static` data member and `thread_local` is `constexpr` or `constinit`.
   - Keyword lists for lexer look-ahead (`null`, `true`, `false`, `return`, `then`, `else`, `and`, `or`, `in`, `satisfies`, `instance`, `between`, ...) are `constexpr std::array<std::string_view, N>` with `std::ranges::find` (or sorted + `std::ranges::lower_bound`).
   - No lazily built tables, allocating singletons, `std::call_once`/`once_flag`, or `thread_local` caches/scratch buffers. Scratch objects are locals or members of a per-call/instance object.
   - Caches (BKM map, pre-compiled unary entries, pre-built literal JSON) are owned by the engine, model objects or `EvaluationContext`, built at `load_dmn_model`/modification time.
   - `tools/scripts/check_static_init.ps1` must pass after every commit.
2. **Thread safety**: see "Threading model" above. No `mutable` member written during `evaluate()` without synchronization; new atomics only with user approval.
3. **Performance first**: no new allocation on the success path of any hot function; prefer `std::string_view`, `const json&`, moves and `reserve` with realistic sizes. Every Phase 2/3 item must show a measured improvement or neutral result; otherwise revert it.
4. **Generic solutions only**: no fixture-specific names/values in library code ([CODING_STANDARDS.md](../../CODING_STANDARDS.md) "FORBIDDEN: Hardcoded Test Values").
5. **DMN 1.5 semantics**: cite spec sections in comments where behavior is decided (filters: §10.3.2.5, `docs/formal-24-01-01.txt` ~L7120; context entries/scoping; BKM invocation).
6. **Optional `std::chrono`**: no `std::chrono` outside `#if ORION_TZDB_ENABLED`; new tests (e.g. with `duration("PT31H")`) must pass with `ORION_ENABLE_TZDB=ON` and `OFF` (no named time zones).
7. **Simple commands only** (no pipes/redirection/chaining), per `.github/copilot-instructions.md`.

## Detailed Instructions

Follow [build.instructions.md](../instructions/build.instructions.md), [run_unit_tests.instructions.md](../instructions/run_unit_tests.instructions.md), [run_tck_tests.instructions.md](../instructions/run_tck_tests.instructions.md), [run_perf_tests.instructions.md](../instructions/run_perf_tests.instructions.md), [run_clang_tidy.instructions.md](../instructions/run_clang_tidy.instructions.md), [cpp.instructions.md](../instructions/cpp.instructions.md) and [code_review_checklist.instructions.md](../instructions/code_review_checklist.instructions.md).

- Build presets: `windows-static-release` (perf, TCK) and `windows-static-debug` (tests). With the Visual Studio generator binaries are in `build\Release\` and `build\Debug\`.
- Debug unit tests on Windows: add `--detect_memory_leaks=0 --report_level=short` (MSVC tzdb leak dump).
- New test sources must be added explicitly to the `tst_orion` source list in [CMakeLists.txt](../../CMakeLists.txt#L298) (not a glob).
- Risk class ([adaptive_ci_loop.instructions.md](../instructions/adaptive_ci_loop.instructions.md)): `evaluator.cpp`, `unary.cpp`, `parser.cpp`, `bkm_manager.cpp` are **high** risk (TCK on every item); `lexer.cpp`, `ast_node.cpp`, `engine.cpp` are medium.

### Phase 0: Baseline (MANDATORY before any code change)

1. Create the branch: `git checkout -b feature/feel-filter-lexer-alloc-churn`.
2. Build Release and Debug. Run `.\build\Release\tst_orion.exe --log_level=test_suite`; record pass/fail counts.
3. Run the TCK regression check against the committed baseline and record the exit code:
   `.\build\Release\orion_tck_runner.exe --baseline dat\tck-baselines\2.2.5\tck_results.csv --regression-check --level2-strict --log_level=error`
   Also write the current results with `--output-csv` to `build\tck_phase0.csv` for later diffs.
4. Run `.\tools\scripts\check_static_init.ps1`; it must pass.
5. **Add the profile-shaped benchmarks first** (so they have a baseline), without library changes:
   - `BM_BoxedContextFilterChain_Allocs` / `_Timing` in [orion_bench_allocs.cpp](../../src/bench/orion_bench_allocs.cpp) and `BM_BoxedContextFilterChain` in [orion_bench.cpp](../../src/bench/orion_bench.cpp). The DMN is an embedded raw-string constant (existing `k_simple_dmn` convention) with the structure described in 1C; report allocs/iter, bytes/iter and max single allocation.
   - `BM_LargeExpressionTokenize` (15-20 KB synthetic FEEL string, generated in the benchmark setup) in [orion_bench_feel.cpp](../../src/bench/orion_bench_feel.cpp).
   - `BM_DecisionTableFunctionEntries` (rules whose input entries contain function calls, e.g. `<= duration("PT31H")`) in `orion_bench_allocs.cpp`.
   - Note: `orion-bench-bundle` is not generated (its source `src/bench/orion_bench_bundle.cpp` is absent); do not reference it.
6. Run `orion-bench`, `orion-bench-allocs`, `orion-bench-feel` with `--benchmark_repetitions=20 --benchmark_out=<file>.json --benchmark_out_format=json`; save as `build\phase0_<bench>.json`. Record the synthetic-benchmark numbers in the Progress table (they replace the TripPlanner absolute numbers as the in-repo baseline).
7. Write the failing tests of Phases 1 and 2 (RED) and confirm they fail.

### Phase 1: Correctness fixes (highest priority, separate PR)

#### 1A. Lexer: `]` / `[` interval aliases misfire

- **File:** [lexer.cpp](../../src/bre/feel/lexer.cpp#L89-L121) (`[` → `RPAREN` at L89-L103, `]` → `LPAREN` at L105-L121).
- **Failing repros** (input `{"xs":[{"a":1,"b":null},{"a":2,"b":3}]}` unless noted):

  | Expression | Current | Expected |
  |---|---|---|
  | `for x in xs[b != null] return x.a` | parse error | `[2]` |
  | `for x in xs[b = true] return x.a` (data with boolean `b`) | parse error | matching `a` values |
  | `for x in xs[a > 1 and b != null] return x.a` | parse error | `[2]` |
  | `every x in xs[b != null] satisfies x.a > 1` | parse error | `true` |
  | `if count(xs[b != null]) > 0 then 1 else 0` | parse error | `1` |

- **Fix (preferred):** track bracket nesting in the lexer: a `]` that closes an open `[` (list literal or filter) is always `RBRACKET`; the `]a..b]` / `[a..b[` aliases apply only where an interval bound is syntactically possible. Minimum alternative: never alias `]` after the value keywords `null`/`true`/`false`. Keyword sets are `constexpr` arrays (Constraint 1). The extra state is a lexer member reset in `tokenize()`, no allocation.
- **Must still pass:** `]1..10]`, `[1..10[`, `]1..10[`, `x in ]a..b]`, unary tests `]1..5]`, nested lists `[[1,2],[3]]`, `xs[[1,2][1]]`, all cases in [test_lexer_names_and_ranges.cpp](../../tst/bre/feel/test_lexer_names_and_ranges.cpp), TCK range/interval tests (0071, 0072, 1156).
- **Tests:** token-stream assertions in [test_lexer.cpp](../../tst/bre/feel/test_lexer.cpp); end-to-end values in [test_evaluator_list_operations.cpp](../../tst/bre/feel/test_evaluator_list_operations.cpp).

#### 1B. `FILTER_EXPR` evaluates the predicate in the wrong scope

- **File:** [ast_node.cpp](../../src/bre/ast_node.cpp#L1691-L1764): L1707 evaluates the predicate against the outer `input`; L1720 `json local_ctx = input;` copies the whole input per filter.
- **Semantics (DMN 1.5 §10.3.2.5):** a numeric selector is a 1-based index (`L[-n]` from the end, out of range → `null`); otherwise the boolean predicate is evaluated per item, with `item` bound to the element and, for context elements, their entries in scope; an element that itself contains key `item` shadows the `item` binding.
- **Failing / to-verify repros:**

  | Expression | Current | Expected |
  |---|---|---|
  | `count(xs[a > 1])` | `null` | `1` |
  | `xs[1]` | verify (`[]` reported on text path) | `{"a":1,"b":null}` |
  | `xs[-1]` / `xs[0]` / `xs[5]` | verify | last element / `null` / `null` |
  | `xs[n]` with `n = 2` in input | verify | `{"a":2,"b":3}` |
  | `xs[item.a > 1]` | verify | `[{"a":2,"b":3}]` |
  | `xs[a > threshold]` with `threshold` in input | verify | items with `a > threshold` |
  | `[1,2,3][item > 1]` | verify | `[2,3]` |
  | `ys[x > 0][y < 5]` (chained filters) | throws | correct list |
  | `[{"item":5}][item > 1]` | verify | `[{"item":5}]` |

- **Fix requirements:**
  - Decide index vs. predicate **without throwing on the normal path** (exceptions are the cost driver). E.g. classify the selector at parse time (numeric literal / unary-minus literal → index; stored on the immutable AST node), and for other selectors use a non-throwing outer-scope probe that treats unresolved names as "not an index" before falling through to per-item evaluation. The agent may choose the mechanism but must document it with the spec reference.
  - Per-item evaluation uses an item scope (item fields + `item` + outer scope), not a full copy of `input` per filter. Until the Phase 3 scope overlay exists, keep the current restore/erase logic but do not add new copies.
- **Also:** make the text-path interceptor `try_evaluate_list_filter_or_projection` ([evaluator.cpp](../../src/bre/feel/evaluator.cpp#L278-L425)) agree with the AST path on all repros. If it becomes redundant, removing it is allowed only with TCK + benchmark evidence of no regression.

#### 1C. End-to-end regression: large boxed context with filters

- Add `tst/data/boxed_context_filter_chain.dmn` (synthetic, generic names): one literal decision that is a boxed `<context>` with 15+ entries, several `for ... in list[pred and field != null] return ...` entries, `count(...)`, `sum(...)` and `if ... then ... else` over filtered lists, and a final `result` entry.
- Test (new `tst/bre/test_boxed_context_filters.cpp`, added to `tst_orion` in CMakeLists.txt): `evaluate()` returns the expected non-null result.
- Prove the cached-AST path succeeds **without adding library instrumentation**: in the test, compile the same FEEL expression with `Evaluator::compile` and assert `ASTNode::evaluate` returns the expected value without throwing. Do not add counters, debug flags or test hooks to library code.

#### Phase 1 exit gate

Unit tests green (Release + Debug), TCK exit code ≠ 2 and no Level 2 failure, `check_static_init.ps1` passes, benchmarks show no regression > 5% on existing benchmarks. Ask the user whether to open the Phase 1 PR before continuing.

### Phase 2: Make the failure/fallback path cheap

User DMNs can still contain failing expressions, so the failure path must stay bounded after Phase 1.

| # | Location | Problem (verified) | Required change |
|---|---|---|---|
| 2.1 | [evaluator.cpp](../../src/bre/feel/evaluator.cpp#L291-L292) | Projection pre-pass makes 2× `trim_copy` of the full expression before `base_expr.back() != ']'` | Use the existing `trim_view` ([evaluator.cpp](../../src/bre/feel/evaluator.cpp#L45)) and run all cheap rejections (last non-space char, presence of top-level `[`/`.`) on views before any allocation. Same for the filter pre-pass at L350-L351. Convert to `std::string` only where an owning string is required. |
| 2.2 | [evaluator.cpp](../../src/bre/feel/evaluator.cpp#L596) | Rethrow appends the entire expression to `what()` | Bound the excerpt (e.g. ≤ 120 chars around the error position, plus the total length); keep the original cause. Build the message once, without intermediate `std::string` concatenation temporaries. |
| 2.3 | [lexer.cpp](../../src/bre/feel/lexer.cpp#L151) | `reserve(size/3 + 3)` ≈ 2.8× actual token count on large expressions | Keep the short-expression behavior (the comment explains why) but cap the reserve for long inputs (e.g. `min(size/3 + 3, size/8 + 64)` or a fixed cap). Choose the formula from `BM_LargeExpressionTokenize` and the existing `BM_Feel_Tokenize_Allocs`; neither may regress. |
| 2.4 | [dmn_model.cpp](../../src/bre/dmn_model.cpp#L773-L794) | When the cached AST throws, `LiteralDecision::evaluate` falls back to `evaluate_bkm_expression`, which re-lexes/re-parses the same text and usually fails again | First determine, with evidence (TCK run with the fallback disabled locally), which cases genuinely need the text fallback (BKM-call forms, text-only interceptors). Narrow the fallback to those cases using information known **at load time** (stored immutably on the decision) or a dedicated exception type for "unsupported by AST". No per-decision flag written during `evaluate()`; an instance-owned `std::atomic<bool>` is a last resort and needs user approval. |
| 2.5 | [engine.cpp](../../src/api/engine.cpp#L335), [L382-L400](../../src/api/engine.cpp#L382-L400) | Exceptions used as control flow; message built then discarded | Keep behavior (result `null`). If logging is added, use the `ILogger` path at debug level with the bounded message from 2.2; no spdlog in library code. |

**Tests:**
- A runtime-failing expression produces a `what()` shorter than 512 chars and still names the cause.
- Allocation behavior of the failure path is verified with `orion-bench-allocs` (failing-decision benchmark variants): on the cached-AST failure path the max single allocation is ≤ 64 KB and allocs/iter of a failing decision ≤ 2× the same decision when it succeeds. Failures of text-handled forms (trailing selector, sort/replace with a function) re-tokenize the expression into one contiguous token vector (~32 B per token), so their largest allocation grows linearly with the expression and is reported (`BM_LargeTextHandled_Failing`), not capped at 64 KB. Do not override global `operator new` in `tst_orion`.

### Phase 3: Structural allocation reductions

One item per commit. After each: unit tests, TCK regression check (exit code ≠ 2), `check_static_init.ps1`, `orion-bench-allocs` + relevant benchmark (10 repetitions) compared with [compare_benchmarks_native.ps1](../../tools/scripts/compare_benchmarks_native.ps1). Revert any item that changes outputs or does not improve the measured metric.

**Shared design first: non-owning scope overlay**

- Several items (3.1, 3.4-3.6, 3.9, 1B) need "local bindings on top of a parent scope" without copying the parent `json`.
- Implement it once as a small non-owning type (e.g. `ScopeView { const json* local; const ScopeView* parent; }`) next to [evaluation_context.hpp](../../include/orion/bre/evaluation_context.hpp) in `include/orion/bre/` (it must be visible to `ast_node.hpp`; it is not part of `orion::api`).
- Rules: lookups never allocate; no stored `string_view`/pointer outlives the evaluation call; materialize a full `json` only where a FEEL construct needs the whole context (e.g. context functions, BKM parameter passing), and document those points.
- Unit-test it in isolation (new test file in `tst_orion`): lookup order, shadowing, missing keys, `item` handling, name-normalization fallbacks of `resolveVariable` (space-less and lowercase lookups at [ast_node.cpp](../../src/bre/ast_node.cpp#L297-L325)).
- If threading the overlay through `ASTNode::evaluate` turns out to be a large signature change, stop and ask the user whether to split Phase 3 into its own task.

| # | Location | Current (verified) | Proposed |
|---|---|---|---|
| 3.1 | [engine.cpp](../../src/api/engine.cpp#L288) | `json augmented_context = data;` deep-copies the input per `evaluate` | Keep `data` const; accumulate decision results separately; resolve through the overlay (results first, then `data`) |
| 3.2 | [engine.cpp](../../src/api/engine.cpp#L316) | `results[name] = augmented_context[name];` copies each result | Move results once 3.1 holds them in their own object |
| 3.3 | [engine.cpp](../../src/api/engine.cpp#L174), [L392](../../src/api/engine.cpp#L392); [bkm_manager.cpp](../../src/bre/bkm_manager.cpp#L157) | `create_bkm_map()` builds a `std::map` by value per call | Build once in the engine `Impl` on load/modification (rebuild in `load_dmn_model`, `remove_*`, `clear`); `evaluate()` only reads it via `EvaluationContext::bkm_map` |
| 3.4 | [business_knowledge_model.cpp](../../src/bre/business_knowledge_model.cpp#L101) | Full `input` copy per BKM call, then parameter binding | Overlay parameters on the parent scope. A "parameters only" scope is allowed only if TCK proves no model relies on outer visibility |
| 3.5 | [ast_node.cpp](../../src/bre/ast_node.cpp#L396-L421) | `LITERAL_CONTEXT` with ≥ 2 entries copies `input` into `local_scope`, plus each entry value | Overlay scope; move entry values instead of copying |
| 3.6 | [ast_node.cpp](../../src/bre/ast_node.cpp#L1568), [L1633](../../src/bre/ast_node.cpp#L1633), [L1684](../../src/bre/ast_node.cpp#L1684) | `for` and `some`/`every` copy `input` into `local_ctx` | Overlay with the loop variable(s); reuse one local scratch object across iterations |
| 3.7 | [ast_node.cpp](../../src/bre/ast_node.cpp#L430) | `VARIABLE` → `resolveVariable` returns `json` by value | Read-only fast path (`const json*`) for VARIABLE/PATH when the caller only reads (comparisons, member access, function args); copy only at materialization points. Largest change: measure separately |
| 3.8 | [ast_node.cpp](../../src/bre/ast_node.cpp#L372) | `LITERAL_STRING` builds a new `json` string per evaluation | Pre-build the `json` value on the node at parse time (immutable member) and return it through the 3.7 fast path |
| 3.9 | [dmn_model.cpp](../../src/bre/dmn_model.cpp#L151) | Implicit-value (`?`) context copies the input once per input column | Overlay with only `__feel_implicit_value` |
| 3.10 | [unary.cpp](../../src/bre/feel/unary.cpp#L59-L87), [L112-L115](../../src/bre/feel/unary.cpp#L112-L115) | Entries containing `(` are lexed/parsed on every comparison, with a local `RegexCache` and `EvaluationContext` per call | Pre-compile such entries at DMN load into the existing `Rule::inputEntries_ast` ([dmn_model.hpp](../../include/orion/bre/dmn_model.hpp#L302)); pass the caller's `EvaluationContext` (engine-owned `RegexCache`) instead of constructing new ones. No memo cache filled during `evaluate()`. Ensure `text_entry_matches` ([dmn_model.cpp](../../src/bre/dmn_model.cpp#L126)) is reached only for genuinely text-only entries |
| 3.11 | [parser.cpp](../../src/bre/feel/parser.cpp#L619) (also L831, L922, L940) | Node construction copies token text into owned `std::string` | Only if measurable and cheap (tokens are views into the input, so copies are required for ownership); otherwise defer to `perf_reduce_allocations.md` |

### Phase 4: Final verification and release

1. Full Release + Debug build; `tst_orion` (both configs), TCK regression check against `dat\tck-baselines\2.2.5\tck_results.csv` (exit code ≠ 2, Level 2 100%).
2. All benchmarks with 20 repetitions; compare with Phase 0 JSON via `compare_benchmarks_native.ps1` (p < 0.05 for claimed improvements; no regression > 5%).
3. `.\tools\scripts\check_static_init.ps1` passes.
4. Build the `ORION_ENABLE_TZDB=OFF` variant (`build-notz`), run its unit tests, run `.\tools\scripts\check_no_chrono_symbols.ps1 -Library build\Debug\orion_lib.lib`, then rebuild the default variant (both write to `build\<Config>\`).
5. `clang-tidy` on every changed `.cpp` (`.\tools\scripts\run-clang-tidy.ps1 -File <file>` after `setup-clang-tidy.ps1`); no new warnings. There is no `.clang-format`; keep the existing style (4 spaces, existing brace style).
6. Self-review against [code_review_checklist.instructions.md](../instructions/code_review_checklist.instructions.md), in particular "Static and Global State", string_view lifetimes, and the threading constraint for every new member.
7. Version bump to **v2.2.6** (bug fixes + perf, no API change): `project(orion VERSION ...)` in CMakeLists.txt, `version-string` in vcpkg.json, README badge and "API Stability" version line. Generate the new TCK baseline in `dat\tck-baselines\2.2.6\` per [run_tck_tests.instructions.md](../instructions/run_tck_tests.instructions.md). Tagging and pushing need explicit user confirmation.
8. TripPlanner hand-off note (in the PR description): bump `vcpkg/ports/orion/portfile.cmake` REF and SHA512, re-run the tax and seat unit/functional tests, re-capture the heap profile, confirm the boxed-context tax decision returns a value.

### Iterative loop (MANDATORY per item)

1. Write or extend a test; confirm it fails (RED).
2. Minimal change (GREEN), following the Mandatory Constraints.
3. Build, full unit tests.
4. TCK regression check (always for high-risk files).
5. `check_static_init.ps1`.
6. `orion-bench-allocs` + relevant benchmark (10 repetitions); record the delta in the Progress table.
7. Commit one item per commit (`fix(feel): ...` / `perf(engine): ...`) with `Task: .github/tasks/perf_feel_filter_lexer_alloc_churn.md` in the message.

## Success Criteria

| Metric | Baseline | Target |
|---|---|---|
| Phase 1 repros | parse errors / wrong values | all correct |
| Synthetic boxed-context decision | `null` via exception path | correct value; cached AST evaluates without throwing |
| TCK | `dat/tck-baselines/2.2.5` | no regression (exit code ≠ 2), Level 2 100% |
| `BM_BoxedContextFilterChain` bytes/iter | Phase 0 value | ≥ 70% reduction |
| `BM_BoxedContextFilterChain` allocs/iter | Phase 0 value | ≥ 50% reduction |
| `BM_BoxedContextFilterChain` time/iter | Phase 0 value | ≥ 60% reduction |
| Max single allocation on a failing expression (cached-AST path; re-tokenizing a ~17.6 KB text needs ≥ 76 KB for the token vector itself) | ~187 KB (reserve) / 17.7 KB message | ≤ 64 KB / message ≤ 512 B |
| Existing benchmarks | Phase 0 | no significant regression (> 5%, p < 0.05) |
| TripPlanner (post-release, informational) | 645 µs, 5,166 allocs, 555 KB per eval | ≤ 250 µs, ≤ 2,500 allocs, ≤ 150 KB |

- [x] All unit tests pass (Release + Debug, TZDB ON and OFF)
- [x] No regressions in TCK tests
- [x] `tools/scripts/check_static_init.ps1` passes; no new `// static-init-ok:` exemptions
- [x] No state written during `evaluate()` without engine-owned synchronization
- [ ] Code follows CODING_STANDARDS.md and the code review checklist (clang-tidy: style-only increases, see Progress Tracking)
- [x] No confidential TripPlanner content in the repo

## Validation Steps

1. Build succeeds in Debug and Release (and `ORION_ENABLE_TZDB=OFF`).
2. Unit tests: `.\build\Release\tst_orion.exe --log_level=test_suite`
3. TCK: `.\build\Release\orion_tck_runner.exe --baseline dat\tck-baselines\2.2.5\tck_results.csv --regression-check --level2-strict --log_level=error`
4. Static state: `.\tools\scripts\check_static_init.ps1`
5. Benchmarks: `orion-bench`, `orion-bench-allocs`, `orion-bench-feel` (20 repetitions) compared to Phase 0.
6. clang-tidy clean on changed files; code review checklist passes.

## Risk Assessment

| Risk | Mitigation |
|---|---|
| Lexer change breaks `]a..b]` / `[a..b[` | Explicit interval test matrix (unary tests, `in`, ranges, nested lists); TCK 0071/0072/1156 |
| Index-vs-predicate decision deviates from §10.3.2.5 | Tests for `L[1]`, `L[-1]`, `L[0]`, `L[n]`, boolean filters, `item`-key shadowing; TCK 1151-boxed-filter, 0069-feel-list |
| Overlay scope changes name resolution (shadowing, normalized names) | Dedicated `ScopeView` tests incl. `resolveVariable` fallbacks; TCK before/after |
| BKM "parameters only" scope breaks outer visibility | Overlay variant by default; strict variant only with TCK evidence |
| Dangling `const json*` / `string_view` (2.1, 3.7) | Lifetime rules in the overlay design; Debug run of the full suite; optional local ASAN build (`/fsanitize=address`, separate build dir; no preset exists) |
| Caches introduce data races (TripPlanner calls `const evaluate()` concurrently) | Build at load time, immutable during evaluate; no new `mutable` members; optional multithreaded stress test (N threads × M evaluations on one engine) only if the user wants it in `tst_orion` |
| A static cache "for speed" slips in | Constraint 1 + `check_static_init.ps1` after every commit |
| Conflict with `perf_feel_parse_evaluate_optimization` | Confirm its state first; Phase 1 as a separate small PR |

**Recommended PR split:** (1) Phase 1 + tests, release as patch; (2) Phase 2; (3) Phase 3, possibly split per overlay call site.

## Progress Tracking

| Item | Status | Allocs/iter | Bytes/iter | Time/iter | Commit |
|---|---|---|---|---|---|
| Baseline (Phase 0) | Captured: Release 499/506 tests; TCK 3,245/3,541; static-init pass | 46.25 | 152,488 | 22,367 ns boxed-context failure; 116,458 ns large tokenize | |
| 1A | Passed: value-keyword closers stay RBRACKET; interval suite passes | — | — | — | |
| 1B | Passed: item-scope predicates, chained filters, numeric and computed indexes (`xs[count(ys)]`, `xs[cfg.idx]`), items missing a field are not selected | — | — | — | |
| 1C | Passed: synthetic boxed context and its full cached AST (via `DmnParser`) return the expected object, also with an item missing a field; Release/Debug 511/518 tests; TCK 3,246/3,541 | 716.25 | 698,440 | 51,634 ns successful evaluation | |
| 1 review fixes | Unary `]a..b]`/`[a..b[` aliases in decision tables (pre-existing on main); benchmarks validate results at setup; DMN fixture single-sourced from `tst/data` | — | — | — | |
| 1 PR #40 review | Lazy outer-scope index probe (unused branches, local bindings); one `apply_list_selector` for text and AST paths (trailing filter after `list replace`/`sort` calls); index bounds checked before narrowing; catches limited to FEEL failures; fixture DMN embedded at configure time and loaded lazily; counters kept out of the memory pass | 730.25 (was 730.50 at `7590764`) | 709,080 | interleaved A/B vs `7590764`: within ±2% | |
| 1 exit gate (head `346cac7`, same-session A/B vs `main` `752ad1d`) | Existing benchmarks show no regression: allocations/iter and bytes/iter identical on all 6 existing `_Allocs` benchmarks; `orion-bench` medians within ±7.5% (20 reps); `orion-bench-feel` medians avg +1.6% (52 benchmarks, 20 reps), alternating-order reruns of the suspect groups within ±6%; `Eval/list_filter` −16%, `EvalWarm/list_filter` −15%. One unexplained transient (`Eval/for_loop`/`Eval/quantified`/`Parse/for_loop` ~+60-80% on head in 3 of 4 rounds of one filtered run; not reproduced in 4 isolated runs or 3 repeats of the same run) | identical | identical | within noise | |
| 2.1 | Already done in Phase 1 (PR #40): pre-passes use `trim_view`/views; no full-text copy before the cheap rejections (verified in `try_evaluate_list_filter_or_projection`, `try_evaluate_sort_with_lambda_precedes`, `try_evaluate_list_replace_match_overload`) | — | — | — | |
| 2.2 | Bounded failure message via `feel::make_evaluation_failure_message` (120-char excerpt + length, 256-char cause, nested messages unchanged); used by `Evaluator::evaluate` and `BusinessKnowledgeModel::invoke`; 17.6 KB failing expression now yields < 512 B | — | — | — | |
| 2.3 | Token reserve `min(size/3 + 3, size/6 + 64)` (short expressions unchanged, > 366 chars right-sized); `/8` was tried first and regrew the vector on the 7.4 chars/token fixture | 1.25 (unchanged) | 188,167 → 96,103 (`BM_LargeExpressionTokenize_Allocs`) | neutral (63 µs) | |
| 2.4 | `LiteralDecision::text_fallback` set at load from `needs_bkm_text_path()` (= `feel::needs_text_path()` or a leading non-built-in call, matched with the same regex and built-in list as `evaluate_bkm_expression`); a failed AST evaluation is retried on the text only then (sort/replace, trailing filter/projection, function literals, BKM calls); otherwise the AST error is rethrown as the bounded `FEEL expression evaluation failed: …` message (the shape the text retry used to produce). The text path is deterministic and re-runs the same evaluator for any other expression, so results are unchanged, including `double_it(21) + missing_name` → 42 (legacy remainder handling). PR #42 re-review: the BKM-map comparison was dropped (the flag covers it), pre-pass `runtime_error`s are bounded like AST-path errors (other exception types unchanged), and names in `Undefined variable`/`Unknown function` messages are cut to 256 B where raised. PR #42 re-review 2: the load-time call scan overflowed the stack on a long argument list (Debug ≈ 3 KB, Release ≈ 15 KB of list literal: CTRE recurses once per character for a greedy `[^)]*` followed by `\s*\)`), so its repeats are possessive and it only scans up to the last `)` (an unclosed `f(f(f(…` of 10 KB took 11 s in Debug, now 28 ms); the helpers moved from the installed headers to the internal `src/bre/failure_path.hpp`, so the public headers only gain `LiteralDecision::text_fallback`. Evidence: unit tests 569 cases (Release + Debug; 570 with `ORION_ENABLE_TZDB=OFF`, `check_no_chrono_symbols.ps1` passes), TCK 3,260/3,541 with a CSV identical to the previous run's output (all differences from the checked-in 2.2.5 baseline are improvements; exit code 1, no regression), `check_static_init.ps1` passes | | | | |
| 2 limit | A single allocation ≤ 64 KB is unreachable when a ~17.6 KB expression (~2,400 tokens × 32-byte `Token`) is tokenized: the token vector alone needs ~76 KB (the reserve gives 96 KB). Failures of text-handled forms tokenize on the failure path (`BM_LargeTextHandled_Failing`: largest allocation 96.4 KB, 367 KB per evaluation); a contiguous token vector grows with the expression, only a streaming lexer/parser would remove that (not part of this task). The cached-AST failure path does not tokenize (largest allocation 1.9 KB). The ≤ 64 KB criterion applies to the cached-AST path | | | | |
| 2.5 | No change: behavior kept (result `null`), no logging added | — | — | — | |
| 2 failing-decision benchmark (`BM_LargeBoxedContext_Failing` vs `_Succeeding`, ~17.6 KB boxed context, same-session A/B vs head `de8d81d`) | Failing: allocs 93,882 → 45,145 (success: 45,147); max allocation 186,919 → 1,888 B | 93,882 → 45,145 | 6.51 MB → 3.00 MB | 6.1 ms → 2.75 ms (success 2.8 ms) | |
| ScopeView | Deferred by user decision (stop-gate: `ASTNode::evaluate(const json&, …)` is public, ~205 call sites in tests/benches; function handlers, `bind_parameters` and `BKM::invoke` also take `const json& input`). Items 3.1, 3.2, 3.4-3.7, 3.9 move to a separate task | — | — | — | |
| 3.3 | Done: `BKMManager` keeps a non-owning name → BKM map in `add_bkm`/`remove_bkm`/`clear`; engine reads `bkm_map()` (no per-`evaluate`/per-literal-decision map); `create_bkm_map()` kept as a copy for API compatibility; immutable during `evaluate()`. New `BM_BkmLiteralDecisions`, tests in `test_bkm_manager_map.cpp`. Evidence: 573/580 unit tests (Release), 576/583 after 3.10 (Release + Debug), TCK 3,260/3,541 with CSV identical to HEAD, `check_static_init.ps1` passes | | 5,120 → 4,256 | 4.2 → 3.8 µs (−10%) | 3df6004 |
| 3.10 | Done: single comparisons/ranges and list items whose bound contains a FEEL call are parsed once into `CompiledUnaryTests` (`Comparison`/`Range` items) at load and evaluated per match with the caller's `EvaluationContext` (engine `RegexCache`, no per-call `RegexCache`/lex/parse). Calls are still evaluated per match, so `now()`/`today()` are not frozen. Equivalence test against `unary_test_matches` (outcomes incl. throws); candidate text with a call keeps the legacy path. Review fixes: compiled bounds evaluate in the decision's input scope (the text path and non-compiled items still use an empty scope; documented on `CompiledUnaryTests`, so results differ from the text path only when a bound references an input), so a BKM called from a bound can read outer inputs; `CompiledUnaryTests` stays copyable (bound ASTs are shared `shared_ptr<const ASTNode>`); unsupported BKM logic is logged and skipped again instead of rejecting the model; regex-cache LRU updates no longer happen under a shared lock. Evidence: unit tests 576/583 (Release + Debug), TCK CSV identical to HEAD, `check_static_init.ps1` passes | | 1,880 → 1,192 (`BM_DecisionTableFunctionEntries`; 1,096 after review fixes) | 2.56 → 1.61 µs (−37%) | e55d715 |
| 3.8 | Reverted (no benefit without the 3.7 read-only fast path): pre-building the `json` string on the node only moves the allocation to parse time (+2 allocs per two literals; `Eval/conditional` +8% in two interleaved rounds, parity after revert) and a `const json&` operand read for `BINARY_OP` showed no measurable change (`BM_LargeBoxedContext_Succeeding` 3,019,710 → 3,019,570 B). Revisit together with 3.7 | — | — | — | |
| 3.11 | Not started (only if measurable; otherwise `perf_reduce_allocations.md`) | — | — | — | |
| 4 verification | Unit tests 586/593 (Release and Debug; 7 pre-existing skips), 587/594 with `ORION_ENABLE_TZDB=OFF` (`check_no_chrono_symbols.ps1` passes); default variant rebuilt afterwards. TCK 3,260/3,541, Level 2 125/125, exit code 1 (no regression vs `2.2.5`), CSV identical before and after the Phase 4 fixes; new baseline in `dat/tck-baselines/2.2.6/`. `check_static_init.ps1` passes | — | — | — | |
| 4 A/B vs v2.2.5 (`752ad1d`, same session, interleaved rounds, wall clock) | Found two real regressions the sequential 20-rep runs only hinted at (drift made them look like noise; interleaving exposed them). (1) `Evaluator::evaluate` pre-pass: since Phase 1 every expression paid two full delimiter scans (`find_last_top_level_char` + `last_significant_position`) before parsing, +5-7% on `Eval/{conditional,var_compare,temporal_compare}`; now skipped with `contains('.')` / `contains(']')` (a projection needs a `.`, a trailing selector a `]`; same results, TCK CSV identical): `Eval`/`EvalWarm` now 3-11% faster than v2.2.5. (2) `Tokenize/for_loop` +16%: caused by the lexer `]` change (codegen only, the branch is not taken); folding the keyword test into `prev_allows_open_range` brought it to ~0%. Final: `orion-bench-feel` suite mean -2.5% over 52 benchmarks, worst `Tokenize/quantified` +4.7%, `Tokenize/list_aggregate` +2.7% (also +6% with the v2.2.5 lexer, i.e. layout noise); `orion-bench` wall clock within noise (-11% to +10%, `OrderDiscount` -4% to -11%); `orion-bench-allocs` Load/Timing within noise. No regression > 5% | — | — | — | |
| 4 clang-tidy | VS-bundled clang-tidy 20.1.8 (no `tools\llvm-18.1.8`, no compile database with the VS generator; it crashes on `modernize-use-nullptr`, so that one check was excluded; run with `--use-color=false`, `-fms-compatibility`, MSVC/SDK system includes). Same 10 library files at v2.2.5 vs head: 723 → 758 warnings, no errors, no `clang-analyzer-*`. Increases are style (`readability-braces-around-statements` +31 in files that already carry 174+ of them, `identifier-length`, `designated-initializers`, `avoid-nested-conditional-operator`, `function-cognitive-complexity` +1 in `unary.cpp`, `pro-bounds-constant-array-index` +2) and two intentional, commented empty `catch` blocks in `ast_node.cpp` (`bugprone-empty-catch`). Only the lexer parentheses item was fixed (Phase 4 touched it); the rest left for a style pass | — | — | — | |
| 4 finding (not caused by this task) | #41 (`de8d81d`) accepts only `…/DMN/<yyyymmdd>/MODEL/` (and the 2015 forms) as the DMN namespace. Models declaring the XSD URL `https://www.omg.org/spec/DMN/20230324/DMN15.xsd` as namespace (OneDecision `calc-discount/A.1.dmn`, the three DMNs of `orion_bench.cpp`) still load but contain no decisions, so `evaluate` returns `{}` (v2.2.5: correct result). This made a first `orion-bench` A/B show a bogus -60% to -94%. Decision (user): keep #41 behavior, document it in the release notes; `orion_bench.cpp` fixtures moved to `…/20230324/MODEL/` | — | — | — | |

Benchmark note: the boxed-context Phase 0 case failed early and returned null, while Phase 1 evaluates the full decision successfully, so those latency/allocation numbers are not an equivalent-workload comparison.

Measurement note: on the development machine CPU time is quantized to the 15.6 ms Windows thread-time tick and varies by up to ±100% between runs of unchanged code; compare wall-clock time, and only against a same-session build of the baseline (`git worktree add --detach <dir> main`). Same-session A/B vs main (20 repetitions, wall clock): decision-table benchmarks within noise (−6% to +3.5%; CollectSum −26%), `Eval/list_filter` −21%, `EvalWarm/list_filter` −24%, `Eval/for_loop` −13%.

Phase 2.3 input: `BM_LargeExpressionTokenize_Allocs` (17.6 KB, 7.4 chars/token, profile-like) shows a 188,167-byte largest allocation, reproducing the profiled ~187 KB token reserve.

## Reference Documentation

- [fix_bug.md](../prompts/fix_bug.md), [improve_perf.md](../prompts/improve_perf.md) - Templates
- [CODING_STANDARDS.md](../../CODING_STANDARDS.md) - "Static and Global State", "Optional std::chrono", "Performance", "FORBIDDEN: Hardcoded Test Values"
- DMN 1.5 spec `docs/formal-24-01-01.txt`: §10.3.2.5 Lists and filters; context and BKM scoping
- [perf_memory_allocation_optimization.md](perf_memory_allocation_optimization.md) - earlier profile-driven work and methodology
- TripPlanner measurement technique: global `operator new`/`delete` counter, 20 warm-up + 500 measured `engine.evaluate(input)` calls, full model vs. `remove_literal_decision("<failing decision>")`

## Retrospective

(This section will be filled after task completion, after asking the user "What worked? What was unclear?")

### What worked well:
- 

### What was unclear or problematic:
- 

### Suggestions for improvement:
- 

### Actual effort:
- 

### Blockers encountered:
- 
