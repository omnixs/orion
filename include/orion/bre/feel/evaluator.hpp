/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at https://www.apache.org/licenses/LICENSE-2.0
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

#include <memory>
#include <string>
#include <nlohmann/json.hpp>
#include <orion/bre/ast_node.hpp>
#include <orion/bre/evaluation_context.hpp>

namespace orion::bre::feel {
    using json = nlohmann::json;

    // Forward declaration
    class RegexCache;

    /**
     * @brief FEEL Expression Evaluator
     * 
     * Evaluates FEEL expressions using AST-based parsing.
     * All FEEL features are now handled through the AST parser for optimal performance.
     */
    class Evaluator
    {
    public:
        /**
         * @brief Evaluate a FEEL expression
         * @param expression The FEEL expression to evaluate
         * @param input Input data/variable bindings as JSON object
         * @param eval_ctx Evaluation context with engine resources (contains regex cache)
         * @return The result of evaluation as JSON
         * @throws std::runtime_error if evaluation fails
         */
        [[nodiscard]] static json evaluate(std::string_view expression, const json& input, const EvaluationContext& eval_ctx);

        /**
         * @brief Parse an expression once so it can be evaluated repeatedly
         *
         * Evaluating the returned AST gives the same result as evaluate(). Returns nullptr when
         * evaluate() may handle the expression on its text (sort/replace with a function argument,
         * list filters and projections, function literals) or when it does not parse; callers then
         * keep using evaluate().
         */
        [[nodiscard]] static std::unique_ptr<ASTNode> compile(std::string_view expression);

        /**
         * @brief Whether evaluate() may produce a result for this text that its compiled AST cannot
         *
         * True for the forms evaluate() handles on the text before parsing (compile() rejects them)
         * and for function literals. Conservative: false guarantees evaluate() runs the same AST
         * path as a compiled expression, so repeating a failed AST evaluation through evaluate()
         * only fails again. Linear scan, no allocation; callers store the result at load time.
         */
        [[nodiscard]] static bool needs_text_path(std::string_view expression);
    };

    /**
     * @brief Longest prefix of @p text of at most @p limit bytes that does not split a UTF-8 character
     *
     * The result views @p text; it is @p text itself when that is not longer than @p limit.
     */
    [[nodiscard]] std::string_view truncate_utf8(std::string_view text, size_t limit) noexcept;

    /**
     * @brief Message for a failed FEEL evaluation, bounded regardless of expression size
     *
     * Names at most the first 120 characters of @p expression plus its length, and keeps the
     * first 256 characters of @p cause. A cause that is already such a message is returned
     * unchanged (cut to 480 bytes if longer), so nested failures do not grow the message.
     * The result is never longer than 480 bytes.
     */
    [[nodiscard]] std::string make_evaluation_failure_message(std::string_view expression, std::string_view cause);
}
