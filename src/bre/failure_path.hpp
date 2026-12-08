/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

/**
 * @file failure_path.hpp
 * @brief Helpers of the FEEL failure path: bounded error messages and the text-retry classification
 *
 * @internal Implementation detail of the library; not installed and not part of the public API.
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace orion::bre::feel
{
    /**
     * @brief Longest prefix of @p text of at most @p limit bytes that does not split a UTF-8 character
     *
     * The result views @p text; it is @p text itself when that is not longer than @p limit.
     */
    [[nodiscard]] std::string_view truncate_utf8(std::string_view text, std::size_t limit) noexcept;

    /**
     * @brief Message for a failed FEEL evaluation, bounded regardless of expression size
     *
     * Names at most the first 120 characters of @p expression plus its length, and keeps the
     * first 256 characters of @p cause. A cause that is already such a message is returned
     * unchanged (cut to 480 bytes if longer), so nested failures do not grow the message.
     * The result is never longer than 480 bytes.
     */
    [[nodiscard]] std::string make_evaluation_failure_message(std::string_view expression, std::string_view cause);

    /**
     * @brief Whether Evaluator::evaluate() may produce a result for this text that its compiled AST cannot
     *
     * True for the forms evaluate() handles on the text before parsing (Evaluator::compile() rejects them)
     * and for function literals. Conservative: false guarantees evaluate() runs the same AST path as a
     * compiled expression, so repeating a failed AST evaluation through evaluate() only fails again.
     * Linear scan; delimiter tracking does not allocate up to 32 nesting levels. Callers store the
     * result at load time.
     */
    [[nodiscard]] bool needs_text_path(std::string_view expression);
}

namespace orion::bre
{
    /**
     * @brief Whether evaluate_bkm_expression() can give a result that the compiled AST of the expression cannot
     *
     * True for the forms feel::needs_text_path() reports and when the first function call of the
     * expression is not a built-in, which evaluate_bkm_expression() resolves through available_bkms (and
     * which ignores the rest of the expression beyond a trailing "+name"). Otherwise it re-runs the same
     * evaluation, so repeating a failed AST evaluation only fails again. Linear scan; callers store the
     * result at load time.
     */
    [[nodiscard]] bool needs_bkm_text_path(std::string_view expression);
}
