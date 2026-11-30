# Testing & TCK Guide

## 1. Overview

Orion validates behavior with three complementary layers:
- **Unit tests** (`tst_orion`) for parser/evaluator/engine behavior.
- **TCK runner** (`orion_tck_runner`) for authoritative DMN test-directory execution.
- **Baseline/regression checks** for CI safety gates.

After Phases 1, 2, 3, 4, and 6, targeted TCK suites should be validated using the dedicated runner, not only the selective unit-test wrapper mode.

---

## 2. Build

### Windows
```powershell
cmake --build build --config Debug
```

### Linux
```bash
cmake --build build-debug -j$(nproc)
```

---

## 3. Unit Tests

### Windows
```powershell
.\build\Debug\tst_orion.exe --log_level=test_suite
```

### Linux
```bash
./build-debug/tst_orion --log_level=test_suite
```

Expected success tail:
```
*** No errors detected
```

### 3.1 Testing with and without `std::chrono` (`ORION_ENABLE_TZDB`)

The library has two variants (see README "Named time zones"): with the `std::chrono` time zone
database (`-DORION_ENABLE_TZDB=ON`, default) and without it (`OFF`). Changes that touch temporal
values, date/time functions or `types.cpp` must be tested in **both** variants. The CI fast workflow
builds and tests both on Windows and Linux.

```powershell
# Variant without std::chrono, in a separate build directory
cmake -S . -B build-notz -DORION_ENABLE_TZDB=OFF `
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-notz --config Debug

# Run unit tests (mode-specific cases are in tst/bre/feel/test_time_zone_build_modes.cpp)
.\build\Debug\tst_orion.exe --log_level=test_suite

# Verify the library contains no std::chrono symbols
.\tools\scripts\check_no_chrono_symbols.ps1 -Library build\Debug\orion_lib.lib
```

Note: binaries are written to `build/` regardless of the build directory, so the last variant you
built is the one under `build/`. MSBuild does not notice when the other variant overwrote them, so
delete `build\<Config>\orion_lib.lib` and `tst_orion.exe` before rebuilding the default variant.
Expect 7 fewer passing TCK cases (`0100-arithmetic`, named-zone arithmetic) in the `OFF` variant;
Level 2 must stay at 100%.

---

## 4. TCK Modes (Important)

### 4.1 Selective mode (`tst_orion` comprehensive test)
By default, `dmn_tck_comprehensive` in `tst_orion` can skip known-failing Level 3 directories from baseline metadata. You may see lines such as:
```
[SKIP] 0013-sort (known to fail in baseline)
```

This is expected in selective mode and does **not** mean the suite was executed and passed.

### 4.2 Full mode for `tst_orion`
To force all Level 3 directories:

**Windows**
```powershell
$env:ORION_TCK_RUN_ALL="1"
.\build\Debug\tst_orion.exe --run_test=dmn_tck_levels/dmn_tck_comprehensive --log_level=test_suite
```

**Linux**
```bash
export ORION_TCK_RUN_ALL=1
./build-debug/tst_orion --run_test=dmn_tck_levels/dmn_tck_comprehensive --log_level=test_suite
```

### 4.3 Authoritative targeted validation (`orion_tck_runner`)
For feature-claim validation, run targeted suites directly:

```powershell
$tests = @(
  "0009-append-flatten","0010-concatenate","0011-insert-remove",
  "0012-list-functions","0013-sort","0061-feel-median-function",
  "0062-feel-mode-function","0063-feel-stddev-function",
  "0069-feel-list","0094-feel-product-function",
  "1155-list-replace-function"
)
foreach ($t in $tests) {
  .\build\Debug\orion_tck_runner.exe --test $t --log_level=error
  if ($LASTEXITCODE -ne 0) { throw "FAILED: $t" }
}
Write-Host "ALL_PHASE2_TARGET_SUITES_PASS"
```

---

## 5. FEEL Master-Plan Coverage Status

### Phase 1 (Trivial functions)
- Implemented: `odd`, `even`, `number`, `string`, `is`
- Validation: unit tests + TCK target groups (`0054`, `0055`, `0058`, `0103`) in standard workflow.

### Phase 2 (List functions)
- Aggregation: `count`, `sum`, `min`, `max`, `mean`, `product`, `median`, `stddev`, `mode`
- Manipulation: `list contains`, `append`, `concatenate`, `insert before`, `remove`, `reverse`, `index of`, `sublist`, `union`, `distinct values`, `flatten`, `sort`, `list replace`
- Target suite verification command above currently reports all listed Phase 2 target suites passing.

### Phase 3 (Context functions)
- Implemented: `get value`, `get entries`, `context`, `context put`, `context merge`.
- Target groups: `0057`, `0080`, `0081`, `1145`, `1146`, `1147`.
- Validation should include targeted TCK reruns and the dedicated context unit suite.

### Phase 4 (Date/time and durations)
- Implemented temporal constructors, properties/accessors, calendar functions, and arithmetic support.
- Target groups include `0007`, `0074`, `0095`-`0098`, `0100`, `1115`-`1117`, `1120`-`1121`, `1148`, and `1149`.
- Temporal changes must be tested in both `ORION_ENABLE_TZDB=ON` and `OFF` builds.

### Phase 6 (Range functions)
- Implemented all 14 range/interval functions: `before`, `after`, `meets`, `met by`, `overlaps`, `overlaps before`, `overlaps after`, `finishes`, `finished by`, `includes`, `during`, `starts`, `started by`, and `coincides`.
- Target groups: `1130-feel-interval-functions` and `1156-range-function`.

### Not in the completed phase set
- Phase 5: FEEL language constructs.
- Phase 7: advanced features.
- Phase 8: existing implementation edge-case fixes.

---

## 6. Baseline Files and Updates

Baseline CSV files under `dat/tck-baselines/<version>/tck_results.csv` are historical artifacts. They are updated only when a run explicitly writes CSV output (for example via `orion_tck_runner --output-csv ...`) and the resulting file is saved/committed.

Running `tst_orion` with output redirection (for example `> temp.txt`) does not update baseline CSV files.

---

## 7. Debugging Failures

- Before PR submission: run **unit tests** + **quick TCK**.
- For major changes: run **full TCK**.
- For changes to temporal code: run unit tests with `ORION_ENABLE_TZDB=ON` **and** `OFF` (section 3.1).
- Ensure no new warnings appear under Clang‑Tidy.
- Include new tests when adding FEEL functions or rule types.

---

## 8. Contributor Checklist

Before submitting changes:
1. Build Debug.
2. Run unit tests (`*** No errors detected`).
3. Run targeted TCK suites for touched functionality using `orion_tck_runner`.
4. For broader confidence, run full comprehensive mode with `ORION_TCK_RUN_ALL=1`.
