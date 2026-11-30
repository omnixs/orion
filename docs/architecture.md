# Orion Architecture Overview

## 1. Purpose

Orion is a native C++23 DMN rules engine focused on deterministic behavior, correctness, and low-latency repeated evaluation.

This document summarizes the current runtime architecture and the FEEL capability baseline after completion of master-plan Phases 1, 2, 3, 4, and 6.

---

## 2. High-Level Architecture

### 2.1 Core runtime components

1. **Model loader and parser**
- Parses DMN XML into in-memory decision models.
- Performs structural checks on decisions, inputs, outputs, and rules.

2. **FEEL parser + AST evaluator**
- Parses FEEL into AST nodes.
- Evaluates literals, operators, function calls, property access, and temporal operations.

3. **Business Knowledge Model manager**
- Resolves and executes BKM calls.
- Routes built-in FEEL function names to the FEEL evaluator path when applicable.

4. **Decision evaluator**
- Applies hit-policy logic and decision execution flow.
- Produces deterministic JSON outputs from JSON inputs.

5. **TCK and unit-test harnesses**
- `tst_orion` for unit and integrated harness tests.
- `orion_tck_runner` for direct TCK directory execution and targeted verification.

---

## 3. FEEL Capability Snapshot

### 3.1 Phase 1 functions (implemented)
- `odd(number)`
- `even(number)`
- `number(from, grouping separator, decimal separator)`
- `string(from)`
- `is(value1, value2)`

### 3.2 Phase 2 list functions (implemented)

Aggregation:
- `count`, `sum`, `min`, `max`, `mean`, `product`, `median`, `stddev`, `mode`

Manipulation:
- `list contains`, `append`, `concatenate`, `insert before`, `remove`, `reverse`, `index of`, `sublist`, `union`, `distinct values`, `flatten`, `sort`, `list replace`

Key runtime behaviors added for these phases:
- Variadic argument binding for list aggregations (`min/max/sum/mean/product/median/stddev/mode`).
- Comparator-function handling for `sort(list, function(x,y) ...)` expressions.
- Evaluator support for list filter and projection forms used by TCK list scenarios.
- `list replace` support for function-style match overload routing.

### 3.3 Phase 3 context functions (implemented)
- `get value`
- `get entries`
- `context`
- `context put`
- `context merge`

### 3.4 Phase 4 temporal support (implemented)
- Temporal parsing and constructors for date, time, date-and-time, and duration values.
- Temporal properties and accessor functions.
- Temporal arithmetic in the binary-expression path.
- `now` and `today`.

### 3.5 Phase 6 range functions (implemented)
- `before`, `after`, `meets`, `met by`
- `overlaps`, `overlaps before`, `overlaps after`
- `finishes`, `finished by`, `includes`, `during`
- `starts`, `started by`, `coincides`

Master-plan Phases 5, 7, and 8 are not included in the completed capability baseline.

---

## 4. Evaluation Pipeline

```text
DMN XML
    -> DMN parser/model build
    -> FEEL parse/evaluate during decision execution
    -> Hit-policy evaluation
    -> Decision result JSON
```

For performance-sensitive usage, load once and evaluate many inputs with the same engine instance.

---

## 5. Repository Structure

```text
include/orion/       Public API headers
src/                 Engine implementation
tst/                 Unit and harness tests
dat/dmn-tck/         DMN TCK corpus
docs/                Project documentation
tools/scripts/       Helper scripts
```

Primary implementation areas:
- `src/bre/engine.*`
- `src/bre/dmn_parser.*`
- `src/bre/ast_node.*`
- `src/bre/feel/*`
- `src/bre/bkm_manager.*`

---

## 6. Validation Architecture

Two test entry points serve different goals:

1. `tst_orion`
- Unit and harness tests.
- Can run selective TCK comprehensive mode unless `ORION_TCK_RUN_ALL=1` is set.

2. `orion_tck_runner`
- Direct execution of specific TCK directories.
- Preferred for validating specific feature claims (for example completed Phase 1-4 and 6 target-suite status).

---

## 7. Forward-looking Extensions

- Broader FEEL language constructs (iteration, quantifiers, `instance of`, `between`, and `in`).
- User-defined functions, at-literals, and advanced coercion behavior.
- Edge-case fixes for regex, numeric precision, substring, string context output, and logical operators.
- Increased Level 3 TCK pass rate with regression-safe iteration.

---

This overview is intended as a concise orientation for contributors and reviewers.
