/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

/**
 * @file orion_bench_allocs.cpp
 * @brief Allocation-counting benchmarks using benchmark::MemoryManager.
 *
 * How it works
 * ------------
 * Google Benchmark's MemoryManager API lets any benchmark report per-operation
 * allocation metrics (allocs/op, bytes/op) in the standard benchmark output
 * table without any external profiler.
 *
 * We implement MemoryManager by overriding global operator new/delete in this
 * translation unit with thread-local counters.  benchmark::RegisterMemoryManager
 * tells the framework to call Start() / Stop() around a dedicated "memory pass"
 * that it runs after the timing pass for each benchmark function.
 *
 * Building
 * --------
 *   cmake --build build --target orion-bench-allocs --config Release
 *
 * Running
 * -------
 *   .\build\Release\orion-bench-allocs.exe
 *   .\build\Release\orion-bench-allocs.exe --benchmark_filter=Alloc
 *   .\build\Release\orion-bench-allocs.exe --benchmark_format=json
 *
 * Output columns (added automatically when MemoryManager is registered)
 * ----------------------------------------------------------------------
 *   allocs/op             -- operator new calls per iteration
 *   max_bytes_used/op     -- peak live bytes (not populated here)
 *   total_allocated/op    -- total bytes passed to operator new per iteration
 *
 * Before / after baseline (Debug build, MSVC, Windows x64)
 * ---------------------------------------------------------
 *   Scenario            main (before)   feature (after)   reduction
 *   Simple 1-eval          69 allocs        26 allocs       −62 %
 *   Medium 1-eval         349 allocs        90 allocs       −74 %
 *   Simple 100-eval avg    94 allocs/it     32 allocs/it    −66 %
 *   Medium 100-eval avg   352 allocs/it     93 allocs/it    −74 %
 */

#include <benchmark/benchmark.h>
#include <orion/api/engine.hpp>
#include <orion/api/logger.hpp>
#include <orion/bre/ast_node.hpp>
#include <orion/bre/evaluation_context.hpp>
#include <orion/bre/feel/evaluator.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include "orion_profile_bench_fixture.hpp"
#include <nlohmann/json.hpp>
#include <new>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <optional>

#ifdef _WIN32
#  include <malloc.h>
#endif

// =============================================================================
// Thread-local allocation counters
// =============================================================================

namespace
{

thread_local std::int64_t t_alloc_count  = 0;
thread_local std::int64_t t_alloc_bytes  = 0;
thread_local std::int64_t t_free_bytes   = 0;   // for net_heap_growth
thread_local bool         t_tracking     = false;
thread_local bool         t_in_hook      = false;
thread_local std::int64_t t_largest_alloc = 0;
thread_local constinit std::int64_t t_probe_bytes = 0;
thread_local bool         t_probing      = false;

inline void record_alloc(std::size_t size) noexcept
{
    if (t_in_hook) return;
    if (t_probing)
    {
        t_probe_bytes += static_cast<std::int64_t>(size);
        if (static_cast<std::int64_t>(size) > t_largest_alloc)
        {
            t_largest_alloc = static_cast<std::int64_t>(size);
        }
    }
    if (!t_tracking) return;
    t_in_hook = true;
    ++t_alloc_count;
    t_alloc_bytes += static_cast<std::int64_t>(size);
    t_in_hook = false;
}

// Google Benchmark's MemoryManager has no slot for the largest single allocation, so it is probed once up front.
template <typename Fn>
std::int64_t largest_allocation_of(Fn&& fn)
{
    t_largest_alloc = 0;
    t_probe_bytes = 0;
    t_probing = true;
    fn();
    t_probing = false;
    return t_largest_alloc;
}

inline void record_free(std::size_t size) noexcept
{
    if (!t_tracking || t_in_hook) return;
    t_in_hook = true;
    t_free_bytes += static_cast<std::int64_t>(size);
    t_in_hook = false;
}

// ---------------------------------------------------------------------------
// Helpers for aligned_malloc / aligned_free (Windows vs POSIX)
// ---------------------------------------------------------------------------

inline void* malloc_or_throw(std::size_t size)
{
    void* p = std::malloc(size == 0 ? 1 : size);
    if (!p) throw std::bad_alloc{};
    return p;
}

inline void* aligned_malloc_or_throw(std::size_t size, std::size_t align)
{
#ifdef _WIN32
    void* p = ::_aligned_malloc(size == 0 ? 1 : size, align);
#else
    void* p = std::aligned_alloc(align, size == 0 ? align : size);
#endif
    if (!p) throw std::bad_alloc{};
    return p;
}

inline void aligned_free_impl(void* p) noexcept
{
#ifdef _WIN32
    ::_aligned_free(p);
#else
    std::free(p);
#endif
}

} // anonymous namespace

// =============================================================================
// Global operator new / delete overrides
// These intercept every heap allocation in this binary.
// =============================================================================

void* operator new(std::size_t s)                                  { void* p = malloc_or_throw(s); record_alloc(s); return p; }
void* operator new(std::size_t s, const std::nothrow_t&) noexcept  { void* p = std::malloc(s == 0 ? 1 : s); if (p) record_alloc(s); return p; }
void* operator new[](std::size_t s)                                { void* p = malloc_or_throw(s); record_alloc(s); return p; }
void* operator new[](std::size_t s, const std::nothrow_t&) noexcept{ void* p = std::malloc(s == 0 ? 1 : s); if (p) record_alloc(s); return p; }
void* operator new(std::size_t s, std::align_val_t a)              { void* p = aligned_malloc_or_throw(s, static_cast<std::size_t>(a)); record_alloc(s); return p; }
void* operator new[](std::size_t s, std::align_val_t a)            { void* p = aligned_malloc_or_throw(s, static_cast<std::size_t>(a)); record_alloc(s); return p; }
void* operator new(std::size_t s, std::align_val_t a, const std::nothrow_t&) noexcept  { void* p = nullptr; try { p = aligned_malloc_or_throw(s, static_cast<std::size_t>(a)); } catch (...) {} if (p) record_alloc(s); return p; }
void* operator new[](std::size_t s, std::align_val_t a, const std::nothrow_t&) noexcept{ void* p = nullptr; try { p = aligned_malloc_or_throw(s, static_cast<std::size_t>(a)); } catch (...) {} if (p) record_alloc(s); return p; }

void operator delete  (void* p) noexcept                           { std::free(p); }
void operator delete[](void* p) noexcept                           { std::free(p); }
void operator delete  (void* p, std::size_t s) noexcept            { record_free(s); std::free(p); }
void operator delete[](void* p, std::size_t s) noexcept            { record_free(s); std::free(p); }
void operator delete  (void* p, const std::nothrow_t&) noexcept    { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept    { std::free(p); }
void operator delete  (void* p, std::align_val_t) noexcept         { aligned_free_impl(p); }
void operator delete[](void* p, std::align_val_t) noexcept         { aligned_free_impl(p); }
void operator delete  (void* p, std::size_t s, std::align_val_t) noexcept  { record_free(s); aligned_free_impl(p); }
void operator delete[](void* p, std::size_t s, std::align_val_t) noexcept  { record_free(s); aligned_free_impl(p); }

// =============================================================================
// benchmark::MemoryManager implementation
// =============================================================================

class OrionMemoryManager : public benchmark::MemoryManager
{
public:
    void Start() override
    {
        t_alloc_count = 0;
        t_alloc_bytes = 0;
        t_free_bytes  = 0;
        t_tracking    = true;
    }

    void Stop(Result& result) override
    {
        t_tracking = false;

        result.num_allocs            = t_alloc_count;
        result.total_allocated_bytes = t_alloc_bytes;
        result.net_heap_growth       = t_alloc_bytes - t_free_bytes;
        result.max_bytes_used        = MemoryManager::TombstoneValue; // not measured
        result.memory_iterations     = 1;
    }
};

// =============================================================================
// DMN fixtures
// =============================================================================

namespace
{

/// 3-rule UNIQUE table — minimal case, exercises the full evaluation path once.
constexpr const char* k_simple_dmn = R"(
<definitions xmlns="https://www.omg.org/spec/DMN/20191111/MODEL/" namespace="test">
    <decision name="DecisionA" id="d_a">
        <decisionTable hitPolicy="UNIQUE">
            <input id="i_1">
                <inputExpression typeRef="string">
                    <text>Field1</text>
                </inputExpression>
            </input>
            <output id="o_1" name="Result" typeRef="number"/>
            <rule id="r1">
                <inputEntry id="r1_i1"><text>"A1"</text></inputEntry>
                <outputEntry id="r1_o1"><text>20</text></outputEntry>
            </rule>
            <rule id="r2">
                <inputEntry id="r2_i1"><text>"A2"</text></inputEntry>
                <outputEntry id="r2_o1"><text>10</text></outputEntry>
            </rule>
            <rule id="r3">
                <inputEntry id="r3_i1"><text>"A3"</text></inputEntry>
                <outputEntry id="r3_o1"><text>5</text></outputEntry>
            </rule>
        </decisionTable>
    </decision>
</definitions>
)";

/// 6-rule COLLECT table with 3 inputs and a SUM aggregation — exercises
/// multi-input matching and aggregate hit-policy in the evaluation hot path.
constexpr const char* k_medium_dmn = R"(
<definitions xmlns="https://www.omg.org/spec/DMN/20191111/MODEL/" namespace="test">
    <decision name="DecisionB" id="d_b">
        <decisionTable hitPolicy="COLLECT" aggregation="SUM">
            <input id="i_1">
                <inputExpression typeRef="string"><text>Field1</text></inputExpression>
            </input>
            <input id="i_2">
                <inputExpression typeRef="string"><text>Field2</text></inputExpression>
            </input>
            <input id="i_3">
                <inputExpression typeRef="string"><text>Field3</text></inputExpression>
            </input>
            <output id="o_1" name="Result" typeRef="number"/>
            <rule id="r1">
                <inputEntry id="r1_i1"><text>"CAT_A"</text></inputEntry>
                <inputEntry id="r1_i2"><text>"CAT_B"</text></inputEntry>
                <inputEntry id="r1_i3"><text>"VAL_A"</text></inputEntry>
                <outputEntry id="r1_o1"><text>-50</text></outputEntry>
            </rule>
            <rule id="r2">
                <inputEntry id="r2_i1"><text>"CAT_A"</text></inputEntry>
                <inputEntry id="r2_i2"><text>"CAT_B"</text></inputEntry>
                <inputEntry id="r2_i3"><text>"VAL_B"</text></inputEntry>
                <outputEntry id="r2_o1"><text>-30</text></outputEntry>
            </rule>
            <rule id="r3">
                <inputEntry id="r3_i1"><text>"CAT_A"</text></inputEntry>
                <inputEntry id="r3_i2"><text>"CAT_C"</text></inputEntry>
                <inputEntry id="r3_i3"><text>"VAL_A"</text></inputEntry>
                <outputEntry id="r3_o1"><text>0</text></outputEntry>
            </rule>
            <rule id="r4">
                <inputEntry id="r4_i1"><text>"CAT_A"</text></inputEntry>
                <inputEntry id="r4_i2"><text>"CAT_C"</text></inputEntry>
                <inputEntry id="r4_i3"><text>"VAL_B"</text></inputEntry>
                <outputEntry id="r4_o1"><text>10</text></outputEntry>
            </rule>
            <rule id="r5">
                <inputEntry id="r5_i1"><text>"CAT_D"</text></inputEntry>
                <inputEntry id="r5_i2"><text>"CAT_B"</text></inputEntry>
                <inputEntry id="r5_i3"><text>"VAL_C"</text></inputEntry>
                <outputEntry id="r5_o1"><text>-100</text></outputEntry>
            </rule>
            <rule id="r6">
                <inputEntry id="r6_i1"><text>"CAT_D"</text></inputEntry>
                <inputEntry id="r6_i2"><text>"CAT_C"</text></inputEntry>
                <inputEntry id="r6_i3"><text>"VAL_C"</text></inputEntry>
                <outputEntry id="r6_o1"><text>50</text></outputEntry>
            </rule>
        </decisionTable>
    </decision>
</definitions>
)";

// ---------------------------------------------------------------------------
// Fixture helpers — create engine + input once so load cost is not measured
// ---------------------------------------------------------------------------

struct SimpleFixture
{
    orion::api::BusinessRulesEngine engine;
    nlohmann::json input;

    SimpleFixture()
    {
        auto r = engine.load_dmn_model(k_simple_dmn);
        if (!r) throw std::runtime_error("Failed to load simple DMN");
        input["Field1"] = "A1";
    }
};

struct MediumFixture
{
    orion::api::BusinessRulesEngine engine;
    nlohmann::json input;

    MediumFixture()
    {
        auto r = engine.load_dmn_model(k_medium_dmn);
        if (!r) throw std::runtime_error("Failed to load medium DMN");
        input["Field1"] = "CAT_A";
        input["Field2"] = "CAT_B";
        input["Field3"] = "VAL_A";
    }
};

struct ProfileFixtures
{
    orion::api::BusinessRulesEngine boxed_context_engine;
    nlohmann::json boxed_context_input = orion::bench::make_boxed_context_filter_input();
    orion::api::BusinessRulesEngine function_entries_engine;
    nlohmann::json function_entries_input{{"elapsed", "PT20H"}};
    orion::api::BusinessRulesEngine bkm_engine;
    nlohmann::json bkm_input{{"baseValue", 10}};
    std::int64_t bkm_bytes_per_iter = 0;
    std::string large_expression = orion::bench::make_large_context_expression();
    orion::api::BusinessRulesEngine large_context_failing_engine;
    orion::api::BusinessRulesEngine large_context_succeeding_engine;
    orion::api::BusinessRulesEngine text_handled_failing_engine;
    nlohmann::json large_context_input = orion::bench::make_large_boxed_context_input();
    std::int64_t text_handled_failing_largest_alloc = 0;
    std::int64_t text_handled_failing_bytes_per_iter = 0;
    std::int64_t large_context_failing_largest_alloc = 0;
    std::int64_t large_context_failing_bytes_per_iter = 0;
    std::int64_t large_context_succeeding_bytes_per_iter = 0;
    std::int64_t boxed_context_largest_alloc = 0;
    std::int64_t boxed_context_bytes_per_iter = 0;
    std::int64_t function_entries_bytes_per_iter = 0;
    std::int64_t large_tokenize_largest_alloc = 0;
    std::int64_t large_tokenize_bytes_per_iter = 0;
    double large_expression_chars_per_token = 0.0;

    ProfileFixtures()
    {
        load_models();
        probe_allocations();
    }

private:
    void load_models()
    {
        const auto context_result = boxed_context_engine.load_dmn_model(orion::bench::k_boxed_context_filter_dmn);
        if (!context_result) throw std::runtime_error("Failed to load boxed-context filter benchmark model");
        orion::bench::check_boxed_context_filter_result(boxed_context_engine.evaluate(boxed_context_input));

        const auto function_result = function_entries_engine.load_dmn_model(orion::bench::k_decision_table_function_entries_dmn);
        if (!function_result) throw std::runtime_error("Failed to load function-entry benchmark model");
        const auto function_output = function_entries_engine.evaluate(function_entries_input);
        if (function_output.value("elapsedResult", "") != "short")
        {
            throw std::runtime_error("Function-entry benchmark model returned " + function_output.dump());
        }

        if (!bkm_engine.load_dmn_model(orion::bench::k_bkm_literal_decisions_dmn))
        {
            throw std::runtime_error("Failed to load BKM benchmark model");
        }
        const auto bkm_output = bkm_engine.evaluate(bkm_input);
        if (bkm_output.value("firstResult", 0) != 11 || bkm_output.value("secondResult", 0) != 12 ||
            bkm_output.value("thirdResult", 0) != 20)
        {
            throw std::runtime_error("BKM benchmark model returned " + bkm_output.dump());
        }

        if (!large_context_failing_engine.load_dmn_model(orion::bench::make_large_boxed_context_dmn(true)) ||
            !large_context_succeeding_engine.load_dmn_model(orion::bench::make_large_boxed_context_dmn(false)))
        {
            throw std::runtime_error("Failed to load large boxed-context benchmark models");
        }
        if (!large_context_failing_engine.evaluate(large_context_input).at("largeContext").is_null() ||
            large_context_succeeding_engine.evaluate(large_context_input).value("largeContext", 0) != 1)
        {
            throw std::runtime_error("Large boxed-context benchmark models returned unexpected results");
        }
        const auto text_load = text_handled_failing_engine.load_dmn_model(orion::bench::make_large_text_handled_failing_dmn());
        if (!text_load) throw std::runtime_error("Failed to load large text-handled benchmark model");
        const auto text_output = text_handled_failing_engine.evaluate(nlohmann::json::object());
        if (!text_output.contains("textHandled") || !text_output.at("textHandled").is_null())
        {
            throw std::runtime_error("Large text-handled benchmark model returned " + text_output.dump().substr(0, 200));
        }
    }

    void probe_allocations()
    {
        boxed_context_largest_alloc = largest_allocation_of([this] {
            benchmark::DoNotOptimize(boxed_context_engine.evaluate(boxed_context_input));
        });
        boxed_context_bytes_per_iter = t_probe_bytes;
        largest_allocation_of([this] {
            benchmark::DoNotOptimize(function_entries_engine.evaluate(function_entries_input));
        });
        function_entries_bytes_per_iter = t_probe_bytes;
        largest_allocation_of([this] {
            benchmark::DoNotOptimize(bkm_engine.evaluate(bkm_input));
        });
        bkm_bytes_per_iter = t_probe_bytes;
        large_context_failing_largest_alloc = largest_allocation_of([this] {
            benchmark::DoNotOptimize(large_context_failing_engine.evaluate(large_context_input));
        });
        large_context_failing_bytes_per_iter = t_probe_bytes;
        largest_allocation_of([this] {
            benchmark::DoNotOptimize(large_context_succeeding_engine.evaluate(large_context_input));
        });
        large_context_succeeding_bytes_per_iter = t_probe_bytes;
        text_handled_failing_largest_alloc = largest_allocation_of([this] {
            benchmark::DoNotOptimize(text_handled_failing_engine.evaluate(nlohmann::json::object()));
        });
        text_handled_failing_bytes_per_iter = t_probe_bytes;
        orion::bre::feel::Lexer lexer;
        std::size_t token_count = 0;
        large_tokenize_largest_alloc = largest_allocation_of([&] {
            token_count = lexer.tokenize(large_expression).size();
        });
        large_tokenize_bytes_per_iter = t_probe_bytes;
        large_expression_chars_per_token = static_cast<double>(large_expression.size()) / static_cast<double>(token_count);
    }
};

// Built on first use so unselected or listed-only runs skip it; setup never counts as workload allocations.
class LazyProfileFixtures
{
public:
    ProfileFixtures& get()
    {
        if (!fixtures_)
        {
            const bool tracking = t_tracking;
            t_tracking = false;
            fixtures_.emplace();
            t_tracking = tracking;
        }
        return *fixtures_;
    }

private:
    std::optional<ProfileFixtures> fixtures_;
};

// Global fixtures — constructed once, shared across all iterations.
// Using global state is safe here because benchmarks are single-threaded
// by default and engine::evaluate() is const.
SimpleFixture* g_simple = nullptr;
MediumFixture* g_medium = nullptr;

} // anonymous namespace

// =============================================================================
// Benchmark functions
// =============================================================================

// ---------------------------------------------------------------------------
// Timing benchmarks (no MemoryManager call — standard latency measurement)
// ---------------------------------------------------------------------------

static void BM_Simple_Timing(benchmark::State& state)
{
    for (auto _ : state)
    {
        auto result = g_simple->engine.evaluate(g_simple->input);
        benchmark::DoNotOptimize(result);
    }
}

static void BM_Medium_Timing(benchmark::State& state)
{
    for (auto _ : state)
    {
        auto result = g_medium->engine.evaluate(g_medium->input);
        benchmark::DoNotOptimize(result);
    }
}

// ---------------------------------------------------------------------------
// Allocation benchmarks — same body, but MemoryManager wraps the memory pass.
// These produce the "allocs/op" and "total_allocated/op" columns.
// ---------------------------------------------------------------------------

static void BM_Simple_Allocs(benchmark::State& state)
{
    for (auto _ : state)
    {
        auto result = g_simple->engine.evaluate(g_simple->input);
        benchmark::DoNotOptimize(result);
    }
}

static void BM_Medium_Allocs(benchmark::State& state)
{
    for (auto _ : state)
    {
        auto result = g_medium->engine.evaluate(g_medium->input);
        benchmark::DoNotOptimize(result);
    }
}

// ---------------------------------------------------------------------------
// Model load cost — one-time cost; measure here for completeness.
// ---------------------------------------------------------------------------

static void BM_Simple_Load(benchmark::State& state)
{
    for (auto _ : state)
    {
        orion::api::BusinessRulesEngine eng;
        auto r = eng.load_dmn_model(k_simple_dmn);
        benchmark::DoNotOptimize(r);
    }
}

static void BM_Medium_Load(benchmark::State& state)
{
    for (auto _ : state)
    {
        orion::api::BusinessRulesEngine eng;
        auto r = eng.load_dmn_model(k_medium_dmn);
        benchmark::DoNotOptimize(r);
    }
}

// ---------------------------------------------------------------------------
// Direct FEEL path — isolates lexer / parser / evaluate allocation counts.
// ---------------------------------------------------------------------------

namespace
{

orion::bre::EvaluationContext& feel_ctx()
{
    static orion::bre::feel::RegexCache cache;
    static orion::bre::EvaluationContext ctx(cache);
    return ctx;
}

const std::string k_feel_arith   = "1 + 7 * 2 - 3";
const std::string k_feel_compare = "age >= 21 and priority > 5";
const nlohmann::json k_feel_person = nlohmann::json{{"age", 30}, {"priority", 7}};

} // namespace

static void BM_Feel_Tokenize_Allocs(benchmark::State& state)
{
    orion::bre::feel::Lexer lexer;
    for (auto _ : state)
    {
        auto tokens = lexer.tokenize(k_feel_arith);
        benchmark::DoNotOptimize(tokens);
    }
}

static void BM_Feel_Parse_Allocs(benchmark::State& state)
{
    orion::bre::feel::Lexer lexer;
    for (auto _ : state)
    {
        auto tokens = lexer.tokenize(k_feel_arith);
        orion::bre::feel::Parser parser;
        auto ast = parser.parse(tokens);
        benchmark::DoNotOptimize(ast);
    }
}

static void BM_Feel_Eval_Arith_Allocs(benchmark::State& state)
{
    const nlohmann::json empty = nlohmann::json::object();
    for (auto _ : state)
    {
        auto result = orion::bre::feel::Evaluator::evaluate(k_feel_arith, empty, feel_ctx());
        benchmark::DoNotOptimize(result);
    }
}

static void BM_Feel_Eval_Compare_Allocs(benchmark::State& state)
{
    for (auto _ : state)
    {
        auto result = orion::bre::feel::Evaluator::evaluate(k_feel_compare, k_feel_person, feel_ctx());
        benchmark::DoNotOptimize(result);
    }
}

// Same large boxed context with a failing and a succeeding result entry: the failure path must cost
// about the same as the success path.
static void register_large_boxed_context_benchmarks(LazyProfileFixtures& fixtures)
{
    benchmark::RegisterBenchmark("BM_LargeBoxedContext_Failing", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        for (auto _ : state)
        {
            auto result = profile.large_context_failing_engine.evaluate(profile.large_context_input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["largest_alloc_bytes"] = static_cast<double>(profile.large_context_failing_largest_alloc);
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.large_context_failing_bytes_per_iter);
        }
    });
    benchmark::RegisterBenchmark("BM_LargeBoxedContext_Succeeding", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        for (auto _ : state)
        {
            auto result = profile.large_context_succeeding_engine.evaluate(profile.large_context_input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.large_context_succeeding_bytes_per_iter);
        }
    });
}

// Same large expression as a text-handled form (trailing selector): the failure comes after the whole text is parsed.
static void register_large_text_handled_benchmark(LazyProfileFixtures& fixtures)
{
    benchmark::RegisterBenchmark("BM_LargeTextHandled_Failing", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        const nlohmann::json input = nlohmann::json::object();
        for (auto _ : state)
        {
            auto result = profile.text_handled_failing_engine.evaluate(input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["largest_alloc_bytes"] = static_cast<double>(profile.text_handled_failing_largest_alloc);
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.text_handled_failing_bytes_per_iter);
        }
    });
}

static void register_large_expression_tokenize_benchmark(LazyProfileFixtures& fixtures)
{
    benchmark::RegisterBenchmark("BM_LargeExpressionTokenize_Allocs", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        orion::bre::feel::Lexer lexer;
        for (auto _ : state)
        {
            auto tokens = lexer.tokenize(profile.large_expression);
            benchmark::DoNotOptimize(tokens);
        }
        if (!t_tracking)
        {
            state.counters["largest_alloc_bytes"] = static_cast<double>(profile.large_tokenize_largest_alloc);
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.large_tokenize_bytes_per_iter);
            state.counters["chars_per_token"] = profile.large_expression_chars_per_token;
        }
    });
}

static void register_function_entries_benchmark(LazyProfileFixtures& fixtures)
{
    benchmark::RegisterBenchmark("BM_DecisionTableFunctionEntries", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        for (auto _ : state)
        {
            auto result = profile.function_entries_engine.evaluate(profile.function_entries_input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.function_entries_bytes_per_iter);
        }
    });
}

static void register_bkm_benchmark(LazyProfileFixtures& fixtures)
{
    benchmark::RegisterBenchmark("BM_BkmLiteralDecisions", [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        for (auto _ : state)
        {
            auto result = profile.bkm_engine.evaluate(profile.bkm_input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.bkm_bytes_per_iter);
        }
    });
}

static void register_profile_benchmarks(LazyProfileFixtures& fixtures)
{
    // Counter maps allocate, so they are filled only in passes the MemoryManager does not track.
    const auto evaluate_boxed_context = [&fixtures](benchmark::State& state) {
        auto& profile = fixtures.get();
        for (auto _ : state)
        {
            auto result = profile.boxed_context_engine.evaluate(profile.boxed_context_input);
            benchmark::DoNotOptimize(result);
        }
        if (!t_tracking)
        {
            state.counters["largest_alloc_bytes"] = static_cast<double>(profile.boxed_context_largest_alloc);
            state.counters["allocated_bytes_per_iter"] = static_cast<double>(profile.boxed_context_bytes_per_iter);
        }
    };
    benchmark::RegisterBenchmark("BM_BoxedContextFilterChain_Timing", evaluate_boxed_context);
    benchmark::RegisterBenchmark("BM_BoxedContextFilterChain_Allocs", evaluate_boxed_context);
    register_function_entries_benchmark(fixtures);
    register_bkm_benchmark(fixtures);
    register_large_expression_tokenize_benchmark(fixtures);
    register_large_boxed_context_benchmarks(fixtures);
    register_large_text_handled_benchmark(fixtures);
}

// =============================================================================
// Registration
// =============================================================================

// Timing
BENCHMARK(BM_Simple_Timing);
BENCHMARK(BM_Medium_Timing);

// Allocation-focused (will show allocs/op column)
BENCHMARK(BM_Simple_Allocs);
BENCHMARK(BM_Medium_Allocs);

// Load cost
BENCHMARK(BM_Simple_Load);
BENCHMARK(BM_Medium_Load);

// Direct FEEL path
BENCHMARK(BM_Feel_Tokenize_Allocs);
BENCHMARK(BM_Feel_Parse_Allocs);
BENCHMARK(BM_Feel_Eval_Arith_Allocs);
BENCHMARK(BM_Feel_Eval_Compare_Allocs);

// =============================================================================
// main
// =============================================================================

int main(int argc, char** argv)
{
    // Suppress orion logging noise during the benchmark run.
    orion::api::Logger::instance().set_logger(nullptr);

    // Build fixtures before any MemoryManager is active so setup allocations
    // are not counted in the benchmark measurements.
    SimpleFixture simple_fixture;
    MediumFixture medium_fixture;
    LazyProfileFixtures profile_fixtures;
    g_simple = &simple_fixture;
    g_medium = &medium_fixture;
    register_profile_benchmarks(profile_fixtures);

    // Register our MemoryManager — from this point onwards benchmark will
    // call Start()/Stop() around each memory-pass iteration and add the
    // allocs/op, total_allocated/op, and net_heap_growth/op columns to the
    // output table.
    OrionMemoryManager mem_mgr;
    benchmark::RegisterMemoryManager(&mem_mgr);

    ::benchmark::Initialize(&argc, argv);
    if (::benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
    ::benchmark::RunSpecifiedBenchmarks();
    ::benchmark::Shutdown();

    benchmark::RegisterMemoryManager(nullptr);  // deregister before destructors run
    return 0;
}
