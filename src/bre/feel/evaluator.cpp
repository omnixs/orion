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

#include <orion/bre/feel/evaluator.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include <orion/api/logger.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include "orion/bre/ast_node.hpp"
#include "util_internal.hpp"
#include <algorithm>
#include <cctype>
#include <regex>
#include <limits>
#include <new>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

// Feature flag: Enable AST-based FEEL evaluation
namespace orion::bre::feel {
    // Import logger functions
    using orion::api::debug;
    using orion::api::warn;
    using orion::api::error;

    namespace {

    std::string_view trim_view(std::string_view sv)
    {
        size_t start = 0;
        while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        {
            ++start;
        }
        size_t end = sv.size();
        while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])))
        {
            --end;
        }
        return sv.substr(start, end - start);
    }

    std::string trim_copy(std::string_view sv)
    {
        return std::string(trim_view(sv));
    }

    bool starts_with_ci(std::string_view text, std::string_view prefix)
    {
        if (text.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i)
        {
            char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
            char b = static_cast<char>(std::tolower(static_cast<unsigned char>(prefix[i])));
            if (a != b) return false;
        }
        return true;
    }

    bool is_unescaped_quote(std::string_view text, size_t position)
    {
        if (text[position] != '"') return false;
        size_t backslashes = 0;
        while (position > backslashes && text[position - backslashes - 1] == '\\')
        {
            ++backslashes;
        }
        return backslashes % 2 == 0;
    }

    std::optional<size_t> comment_end(std::string_view text, size_t position)
    {
        if (position + 1 >= text.size() || text[position] != '/') return std::nullopt;
        if (text[position + 1] == '/')
        {
            const auto end = text.find('\n', position + 2);
            return end == std::string_view::npos ? text.size() : end + 1;
        }
        if (text[position + 1] == '*')
        {
            const auto end = text.find("*/", position + 2);
            return end == std::string_view::npos ? text.size() : end + 2;
        }
        return std::nullopt;
    }

    [[nodiscard]] bool only_trailing_trivia(std::string_view text, size_t position)
    {
        while (position < text.size())
        {
            if (std::isspace(static_cast<unsigned char>(text[position])))
            {
                ++position;
                continue;
            }
            if (const auto end = comment_end(text, position))
            {
                position = *end;
                continue;
            }
            return false;
        }
        return true;
    }

    std::vector<std::string> split_top_level_arguments(std::string_view args)
    {
        std::vector<std::string> out;
        std::string current;
        int paren = 0;
        int bracket = 0;
        int brace = 0;
        bool in_string = false;

        for (size_t i = 0; i < args.size(); ++i)
        {
            char c = args[i];

            if (!in_string)
            {
                if (const auto end = comment_end(args, i))
                {
                    current.append(args.substr(i, *end - i));
                    i = *end - 1;
                    continue;
                }
            }

            if (is_unescaped_quote(args, i))
            {
                in_string = !in_string;
                current.push_back(c);
                continue;
            }

            if (!in_string)
            {
                if (c == '(') ++paren;
                else if (c == ')') --paren;
                else if (c == '[') ++bracket;
                else if (c == ']') --bracket;
                else if (c == '{') ++brace;
                else if (c == '}') --brace;

                if (c == ',' && paren == 0 && bracket == 0 && brace == 0)
                {
                    out.push_back(trim_copy(current));
                    current.clear();
                    continue;
                }
            }

            current.push_back(c);
        }

        if (!current.empty())
        {
            out.push_back(trim_copy(current));
        }

        return out;
    }

    std::optional<size_t> find_last_top_level_char(std::string_view text, char target)
    {
        int paren = 0;
        int bracket = 0;
        int brace = 0;
        bool in_string = false;
        std::optional<size_t> last_pos;

        for (size_t i = 0; i < text.size(); ++i)
        {
            char c = text[i];

            if (!in_string)
            {
                if (const auto end = comment_end(text, i))
                {
                    i = *end - 1;
                    continue;
                }
            }

            if (is_unescaped_quote(text, i))
            {
                in_string = !in_string;
                continue;
            }

            if (in_string)
            {
                continue;
            }

            if (c == target && paren == 0 && bracket == 0 && brace == 0)
            {
                last_pos = i;
            }

            if (c == '(') ++paren;
            else if (c == ')') --paren;
            else if (c == '[') ++bracket;
            else if (c == ']') --bracket;
            else if (c == '{') ++brace;
            else if (c == '}') --brace;
        }

        return last_pos;
    }

    // Position of the ')' closing the '(' at @p open, skipping string literals.
    [[nodiscard]] std::optional<size_t> find_closing_paren(std::string_view text, size_t open)
    {
        int depth = 0;
        bool in_string = false;
        for (size_t i = open; i < text.size(); ++i)
        {
            const char c = text[i];
            if (!in_string)
            {
                if (const auto end = comment_end(text, i))
                {
                    i = *end - 1;
                    continue;
                }
            }
            if (is_unescaped_quote(text, i))
            {
                in_string = !in_string;
            }
            else if (!in_string && c == '(')
            {
                ++depth;
            }
            else if (!in_string && c == ')' && --depth == 0)
            {
                return i;
            }
        }
        return std::nullopt;
    }

    // A standalone call handler applies only when its call is the whole expression (no trailing filter etc.).
    [[nodiscard]] std::optional<size_t> whole_expression_call_paren(std::string_view expr, size_t lparen)
    {
        if (lparen == std::string_view::npos) return std::nullopt;
        const auto rparen = find_closing_paren(expr, lparen);
        if (!rparen.has_value() || !only_trailing_trivia(expr, *rparen + 1)) return std::nullopt;
        return rparen;
    }

    std::optional<json> try_evaluate_sort_with_lambda_precedes(
        std::string_view expression,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        // Reject on a view first: the overwhelming majority of expressions are
        // not sort(), and copying the expression just to discard it is waste.
        const std::string_view trimmed = trim_view(expression);
        if (!starts_with_ci(trimmed, "sort"))
        {
            return std::nullopt;
        }

        const std::string expr(trimmed);
        size_t lparen = expr.find('(');
        const auto call_end = whole_expression_call_paren(expr, lparen);
        if (!call_end.has_value())
        {
            return std::nullopt;
        }
        const size_t rparen = *call_end;

        std::string args_str = expr.substr(lparen + 1, rparen - lparen - 1);
        auto args = split_top_level_arguments(args_str);
        if (args.size() != 2)
        {
            return std::nullopt;
        }

        std::string list_expr = trim_copy(args[0]);
        std::string precedes_expr = trim_copy(args[1]);

        if (!starts_with_ci(precedes_expr, "function"))
        {
            return std::nullopt;
        }

        size_t fn_lparen = precedes_expr.find('(');
        size_t fn_rparen = precedes_expr.find(')', fn_lparen == std::string::npos ? 0 : fn_lparen + 1);
        if (fn_lparen == std::string::npos || fn_rparen == std::string::npos || fn_rparen <= fn_lparen)
        {
            return json(nullptr);
        }

        std::string params_str = precedes_expr.substr(fn_lparen + 1, fn_rparen - fn_lparen - 1);
        auto params = split_top_level_arguments(params_str);
        if (params.size() != 2)
        {
            return json(nullptr);
        }

        std::string p1 = trim_copy(params[0]);
        std::string p2 = trim_copy(params[1]);
        std::string predicate_expr = trim_copy(precedes_expr.substr(fn_rparen + 1));
        if (p1.empty() || p2.empty() || predicate_expr.empty())
        {
            return json(nullptr);
        }

        json list_val = Evaluator::evaluate(list_expr, input, eval_ctx);
        if (list_val.is_null()) return json(nullptr);
        if (!list_val.is_array()) return json(nullptr);

        std::vector<json> items;
        items.reserve(list_val.size());
        for (const auto& v : list_val)
        {
            items.push_back(v);
        }

        bool invalid_comparator = false;
        std::stable_sort(items.begin(), items.end(), [&](const json& a, const json& b) {
            if (invalid_comparator)
            {
                return false;
            }

            json local_ctx = input;
            if (!local_ctx.is_object())
            {
                local_ctx = json::object();
            }
            local_ctx[p1] = a;
            local_ctx[p2] = b;

            try
            {
                json pred = Evaluator::evaluate(predicate_expr, local_ctx, eval_ctx);
                if (!pred.is_boolean())
                {
                    invalid_comparator = true;
                    return false;
                }
                return pred.get<bool>();
            }
            catch (const std::bad_alloc&)
            {
                throw;
            }
            catch (const std::exception&)
            {
                invalid_comparator = true;
                return false;
            }
        });

        if (invalid_comparator)
        {
            return json(nullptr);
        }

        json result = json::array();
        for (const auto& v : items)
        {
            result.push_back(v);
        }
        return result;
    }

    std::optional<json> try_evaluate_list_filter_or_projection(
        std::string_view expression,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        const std::string_view expr = trim_view(expression);

        // Projection: <listExpr>.<property>
        if (auto dot_pos = find_last_top_level_char(expr, '.'); dot_pos.has_value())
        {
            const size_t pos = dot_pos.value();
            if (pos > 0 && pos + 1 < expr.size())
            {
                std::string base_expr = trim_copy(expr.substr(0, pos));
                std::string prop_name = trim_copy(expr.substr(pos + 1));

                if (!base_expr.empty() && !prop_name.empty())
                {
                    // Restrict projection interception to list-shaped bases (e.g. [..].y)
                    // so numeric literals like -3.14 are not treated as property access.
                    if (base_expr.back() != ']')
                    {
                        return std::nullopt;
                    }

                    json base_val = Evaluator::evaluate(base_expr, input, eval_ctx);
                    if (base_val.is_array())
                    {
                        json out = json::array();
                        for (const auto& item : base_val)
                        {
                            if (item.is_object())
                            {
                                if (auto it = item.find(prop_name); it != item.end())
                                {
                                    out.push_back(*it);
                                }
                                else
                                {
                                    out.push_back(nullptr);
                                }
                            }
                            else
                            {
                                out.push_back(nullptr);
                            }
                        }
                        return out;
                    }
                }
            }
        }

        // Filter: <listExpr>[<predicate>]
        size_t rbracket = expr.rfind(']');
        if (rbracket == std::string::npos || rbracket != expr.size() - 1)
        {
            return std::nullopt;
        }

        auto lbracket_opt = find_last_top_level_char(expr, '[');
        if (!lbracket_opt.has_value())
        {
            return std::nullopt;
        }

        size_t lbracket = lbracket_opt.value();
        if (lbracket == 0 || lbracket + 1 >= rbracket)
        {
            return std::nullopt;
        }

        std::string base_expr = trim_copy(expr.substr(0, lbracket));
        std::string selector_expr = trim_copy(expr.substr(lbracket + 1, rbracket - lbracket - 1));
        if (base_expr.empty() || selector_expr.empty())
        {
            return std::nullopt;
        }

        json base_val = Evaluator::evaluate(base_expr, input, eval_ctx);
        if (base_val.is_null())
        {
            return json(nullptr);
        }
        // DMN: singleton coercion - non-list value treated as [value]
        if (!base_val.is_array())
        {
            base_val = json::array({base_val});
        }

        // Parse the selector once and reuse the AST for every element. Calling
        // Evaluator::evaluate per item re-ran the lexer, the parser and the
        // string pre-passes for each element of the list.
        Lexer selector_lexer;
        Parser selector_parser;
        std::unique_ptr<ASTNode> selector_ast;
        try
        {
            const auto selector_tokens = selector_lexer.tokenize(selector_expr);
            selector_ast = selector_parser.parse(selector_tokens);
        }
        catch (const std::bad_alloc&)
        {
            throw;
        }
        catch (const std::exception&)
        {
            return std::nullopt; // Not something we can handle here
        }

        return apply_list_selector(base_val, *selector_ast, input, eval_ctx);
    }

    std::optional<json> try_evaluate_list_replace_match_overload(
        std::string_view expression,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        // Reject on a view first; see try_evaluate_sort_with_lambda_precedes.
        const std::string_view trimmed = trim_view(expression);
        if (!starts_with_ci(trimmed, "list replace") && !starts_with_ci(trimmed, "replace"))
        {
            return std::nullopt;
        }

        const std::string expr(trimmed);
        size_t lparen = expr.find('(');
        const auto call_end = whole_expression_call_paren(expr, lparen);
        if (!call_end.has_value())
        {
            return std::nullopt;
        }
        const size_t rparen = *call_end;

        std::string args_str = expr.substr(lparen + 1, rparen - lparen - 1);
        auto args = split_top_level_arguments(args_str);
        if (args.size() != 3)
        {
            return std::nullopt;
        }

        std::string list_expr;
        std::string match_expr;
        std::string new_item_expr;

        bool has_named = (args[0].find(':') != std::string::npos) ||
                         (args[1].find(':') != std::string::npos) ||
                         (args[2].find(':') != std::string::npos);

        if (has_named)
        {
            for (const auto& arg : args)
            {
                size_t colon = arg.find(':');
                if (colon == std::string::npos) return json(nullptr);

                std::string key = trim_copy(arg.substr(0, colon));
                std::string value = trim_copy(arg.substr(colon + 1));

                if (key == "list") list_expr = value;
                else if (key == "match") match_expr = value;
                else if (key == "newItem") new_item_expr = value;
                else return json(nullptr);
            }
            if (list_expr.empty() || match_expr.empty() || new_item_expr.empty())
            {
                return json(nullptr);
            }
        }
        else
        {
            list_expr = trim_copy(args[0]);
            match_expr = trim_copy(args[1]);
            new_item_expr = trim_copy(args[2]);
        }

        if (!starts_with_ci(match_expr, "function"))
        {
            return std::nullopt;
        }

        size_t fn_lparen = match_expr.find('(');
        size_t fn_rparen = match_expr.find(')', fn_lparen == std::string::npos ? 0 : fn_lparen + 1);
        if (fn_lparen == std::string::npos || fn_rparen == std::string::npos || fn_rparen <= fn_lparen)
        {
            return json(nullptr);
        }

        std::string params_str = match_expr.substr(fn_lparen + 1, fn_rparen - fn_lparen - 1);
        auto params = split_top_level_arguments(params_str);
        if (params.size() != 2)
        {
            return json(nullptr);
        }
        std::string p1 = trim_copy(params[0]);
        std::string p2 = trim_copy(params[1]);
        if (p1.empty() || p2.empty())
        {
            return json(nullptr);
        }

        std::string predicate_expr = trim_copy(match_expr.substr(fn_rparen + 1));
        if (predicate_expr.empty())
        {
            return json(nullptr);
        }

        json list_val = Evaluator::evaluate(list_expr, input, eval_ctx);
        json new_item_val = Evaluator::evaluate(new_item_expr, input, eval_ctx);
        if (list_val.is_null()) return json(nullptr);
        if (!list_val.is_array())
        {
            list_val = json::array({list_val});
        }

        json result = list_val;
        for (size_t i = 0; i < list_val.size(); ++i)
        {
            json local_ctx = input;
            if (!local_ctx.is_object())
            {
                local_ctx = json::object();
            }
            local_ctx[p1] = list_val[i];
            local_ctx[p2] = new_item_val;

            json pred = Evaluator::evaluate(predicate_expr, local_ctx, eval_ctx);
            if (!pred.is_boolean())
            {
                return json(nullptr);
            }

            if (pred.get<bool>())
            {
                result[i] = new_item_val;
            }
        }

        return result;
    }

    } // namespace

    json Evaluator::evaluate(std::string_view expression, const json& input, const EvaluationContext& eval_ctx)
    {
        if (auto sort_with_lambda = try_evaluate_sort_with_lambda_precedes(expression, input, eval_ctx);
            sort_with_lambda.has_value())
        {
            return sort_with_lambda.value();
        }

        if (auto filter_or_projection = try_evaluate_list_filter_or_projection(expression, input, eval_ctx);
            filter_or_projection.has_value())
        {
            return filter_or_projection.value();
        }

        if (auto list_replace_match = try_evaluate_list_replace_match_overload(expression, input, eval_ctx);
            list_replace_match.has_value())
        {
            return list_replace_match.value();
        }

        // AST-based evaluation path (all FEEL features supported)
        try
        {
            Lexer lexer;
            auto tokens = lexer.tokenize(expression);

            if (std::ranges::any_of(tokens, [](const Token& token) {
                return token.type == TokenType::IDENTIFIER && token.text == "function";
            }))
            {
                return nullptr;
            }

            Parser parser;
            auto ast = parser.parse(tokens);

            return ast->evaluate(input, eval_ctx);
        }
        catch (const std::bad_alloc&)
        {
            throw;
        }
        catch (const std::exception& e)
        {
            throw std::runtime_error(std::string("FEEL expression evaluation failed: ").append(expression) + " - " + e.what());
        }
    }

    std::unique_ptr<ASTNode> Evaluator::compile(std::string_view expression)
    {
        // Conservative superset of the text forms intercepted by evaluate() before parsing
        const std::string_view expr = trim_view(expression);
        if (starts_with_ci(expr, "sort") || starts_with_ci(expr, "list replace") || starts_with_ci(expr, "replace"))
        {
            return nullptr;
        }
        if (!expr.empty() && expr.back() == ']')
        {
            return nullptr;
        }
        if (auto dot_pos = find_last_top_level_char(expr, '.');
            dot_pos.has_value() && trim_view(expr.substr(0, dot_pos.value())).ends_with(']'))
        {
            return nullptr;
        }

        try
        {
            Lexer lexer;
            auto tokens = lexer.tokenize(expression);
            if (std::ranges::any_of(tokens, [](const Token& token) {
                return token.type == TokenType::IDENTIFIER && token.text == "function";
            }))
            {
                return nullptr;
            }
            Parser parser;
            return parser.parse(tokens);
        }
        catch (const std::bad_alloc&)
        {
            throw;
        }
        catch (const std::exception&)
        {
            return nullptr;
        }
    }
}
