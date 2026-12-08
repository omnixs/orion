/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy at https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * Modifications: This file has been modified by ORION contributors. See VCS history.
 */
#pragma once
#include <orion/bre/feel/types.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace orion::bre
{
    struct ASTNode;
    struct EvaluationContext;
}

namespace orion::bre::feel {
    bool unary_test_matches(std::string_view test, std::string_view candidate);

    /**
     * @brief Candidate value of a unary test, classified once so it can be matched against many tests.
     *
     * Holds the same interpretations unary_test_matches() derives from the candidate text on every call.
     */
    struct UnaryCandidate
    {
        std::string raw;   ///< Candidate as passed to unary_test_matches()
        std::string text;  ///< Trimmed candidate
        std::optional<double> number;
        std::optional<bool> boolean;
        std::optional<Date> date;
        std::optional<Time> time;
        std::optional<DateTime> datetime;
        std::optional<Duration> duration;

        explicit UnaryCandidate(std::string candidate);
    };

    /**
     * @brief Unary test pre-parsed at model load: a comma-separated list (e.g. `"AAA","BBB",>5`), or a
     *        single comparison/range whose bounds contain FEEL function calls (e.g. `<= duration("PT31H")`).
     *
     * Matches like unary_test_matches(), but splits the list, classifies literal items and parses
     * function-call bounds once instead of on every evaluation. Immutable after construction; safe to
     * share between threads (the bound ASTs are only read, never cached into). Copies share the ASTs.
     *
     * @note Scope of function-call bounds: the overload taking an @p input evaluates them in that scope
     *       (DMN: unary test expressions see the decision's scope, so a BKM called from a bound can read
     *       inputs). unary_test_matches() and the overloads without @p input use an empty scope, and so
     *       do the items that stay on the text path (`not(...)`, bounds that fail to parse, candidate text).
     */
    class CompiledUnaryTests
    {
    public:
        /// Returns std::nullopt when @p test is neither a comma-separated list nor a call-bound comparison/range.
        [[nodiscard]] static std::optional<CompiledUnaryTests> compile(std::string_view test);

        /**
         * @brief Match @p candidate, evaluating function-call bounds with the caller's context in an empty scope
         * @param eval_ctx Context of the running evaluation (engine-owned regex cache)
         */
        [[nodiscard]] bool matches(const UnaryCandidate& candidate, const EvaluationContext& eval_ctx) const;

        /**
         * @brief Match @p candidate, evaluating function-call bounds in the scope @p input
         * @param eval_ctx Context of the running evaluation (engine-owned regex cache)
         * @param input Data scope of the running decision
         */
        [[nodiscard]] bool matches(const UnaryCandidate& candidate, const EvaluationContext& eval_ctx,
                                   const nlohmann::json& input) const;

        /// Same as the first overload with a private context for function-call bounds (constructed only if there are any).
        [[nodiscard]] bool matches(const UnaryCandidate& candidate) const;

    private:
        struct Literal
        {
            std::string text;  ///< Trimmed and unquoted
            std::optional<double> number;
            std::optional<bool> boolean;
            std::optional<Date> date;
            std::optional<Time> time;
            std::optional<DateTime> datetime;
            std::optional<Duration> duration;
        };

        /// A comparison/range bound; `ast` is set when the bound text contains a function call.
        struct Bound
        {
            std::string text;
            std::shared_ptr<const ASTNode> ast;
        };

        enum class CompareOp : std::uint8_t { Less, LessEqual, Greater, GreaterEqual, Equal };

        struct Comparison
        {
            std::string text; ///< Trimmed test as written
            CompareOp op;
            Bound rhs;
        };

        struct Range
        {
            std::string text; ///< Trimmed test as written
            bool include_lower;
            bool include_upper;
            Bound lower;
            Bound upper;
        };

        using Item = std::variant<Literal, std::string, Comparison, Range>;

        /// Where call bounds are evaluated; `ctx` is null only when no item has a call bound
        struct EvalScope
        {
            const EvaluationContext* ctx = nullptr;
            const nlohmann::json* input = nullptr; ///< null: empty scope (created only when a call runs)
        };

        [[nodiscard]] static Item compile_item(std::string item);
        [[nodiscard]] static std::optional<Item> compile_call_bounds(const std::string& item);
        [[nodiscard]] static bool item_matches(const Item& item, const UnaryCandidate& candidate,
                                               const EvalScope& scope);
        [[nodiscard]] static bool comparison_matches(const Comparison& comparison, std::string_view lhs,
                                                     const UnaryCandidate& candidate, const EvalScope& scope);
        [[nodiscard]] static bool range_matches(const Range& range, std::string_view lhs,
                                                const UnaryCandidate& candidate, const EvalScope& scope);
        [[nodiscard]] bool matches_impl(const UnaryCandidate& candidate, const EvalScope& scope) const;
        [[nodiscard]] bool has_call_bounds() const noexcept;

        /// Literal items are pre-classified; comparisons/ranges with function-call bounds keep their parsed
        /// bounds; any other item keeps its text for unary_test_matches().
        std::vector<Item> items_;
    };
}
