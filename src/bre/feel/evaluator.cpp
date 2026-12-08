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
#include "bre/failure_path.hpp"
#include <orion/bre/feel/regex_cache.hpp>
#include <orion/api/logger.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include "orion/bre/ast_node.hpp"
#include "util_internal.hpp"
#include <array>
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
#include <vector>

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

    [[nodiscard]] bool is_unescaped_quote(std::string_view text, size_t position)
    {
        if (text[position] != '"') return false;
        size_t backslashes = 0;
        while (position > backslashes && text[position - backslashes - 1] == '\\')
        {
            ++backslashes;
        }
        return backslashes % 2 == 0;
    }

    [[nodiscard]] std::optional<size_t> comment_end(std::string_view text, size_t position)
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

    [[nodiscard]] std::optional<size_t> last_significant_position(std::string_view text)
    {
        std::optional<size_t> last;
        bool in_string = false;
        for (size_t position = 0; position < text.size(); ++position)
        {
            if (!in_string)
            {
                if (const auto end = comment_end(text, position))
                {
                    position = *end - 1;
                    continue;
                }
            }
            if (is_unescaped_quote(text, position))
            {
                in_string = !in_string;
            }
            else if (!in_string && std::isspace(static_cast<unsigned char>(text[position])))
            {
                continue;
            }
            last = position;
        }
        return last;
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

    struct DelimiterFrame
    {
        char opening;
        size_t position;
        bool is_range = false;
    };

    class DelimiterStack
    {
    public:
        [[nodiscard]] bool empty() const noexcept { return size_ == 0 && overflow_.empty(); }

        [[nodiscard]] DelimiterFrame& back() noexcept
        {
            return overflow_.empty() ? frames_[size_ - 1] : overflow_.back();
        }

        void push(DelimiterFrame frame)
        {
            if (overflow_.empty() && size_ < frames_.size())
            {
                frames_[size_++] = frame;
            }
            else
            {
                overflow_.push_back(frame);
            }
        }

        void pop() noexcept
        {
            if (overflow_.empty())
            {
                --size_;
            }
            else
            {
                overflow_.pop_back();
            }
        }

    private:
        std::array<DelimiterFrame, 32> frames_{};
        size_t size_ = 0;
        std::vector<DelimiterFrame> overflow_;
    };

    // Same rule as the lexer: a '[' that closes an open-bound range ([a..b[) is followed by a postfix
    // character. Any other '[' (a filter or list, e.g. "return xs[i]" after "1..3") opens a new frame.
    [[nodiscard]] bool ends_open_range_bound(std::string_view text, size_t position)
    {
        if (trim_view(text.substr(0, position)).ends_with("..")) return false;
        const auto next = text.find_first_not_of(" \t\r\n", position + 1);
        return next == std::string_view::npos || std::string_view(".,)}").contains(text[next]);
    }

    void close_paren(DelimiterStack& delimiters, size_t target_open, bool& target_closed)
    {
        if (delimiters.empty()) return;
        const DelimiterFrame& top = delimiters.back();
        if (top.opening == '(')
        {
            target_closed = top.position == target_open;
            delimiters.pop();
        }
        else if (top.is_range && top.opening != '{')
        {
            delimiters.pop(); // (a..b) closing a range opened with '[' or ']'
        }
    }

    void close_bracket(DelimiterStack& delimiters, size_t position)
    {
        if (!delimiters.empty())
        {
            const DelimiterFrame& top = delimiters.back();
            if (top.opening == '[' || (top.is_range && (top.opening == '(' || top.opening == ']')))
            {
                delimiters.pop();
                return;
            }
        }
        delimiters.push({']', position}); // ]a..b] opens a range
    }

    void consume_delimiter(std::string_view text, size_t position,
                           DelimiterStack& delimiters,
                           size_t target_open, bool& target_closed)
    {
        const char current = text[position];
        if (current == '.' && position + 1 < text.size() && text[position + 1] == '.')
        {
            if (!delimiters.empty()) delimiters.back().is_range = true;
            return;
        }
        switch (current)
        {
            case '[':
                if (!delimiters.empty() && delimiters.back().is_range && delimiters.back().opening != '{' &&
                    ends_open_range_bound(text, position))
                {
                    delimiters.pop();
                    return;
                }
                [[fallthrough]];
            case '(':
            case '{':
                delimiters.push({current, position});
                return;
            case ')':
                close_paren(delimiters, target_open, target_closed);
                return;
            case ']':
                close_bracket(delimiters, position);
                return;
            case '}':
                if (!delimiters.empty() && delimiters.back().opening == '{') delimiters.pop();
                return;
            default:
                return;
        }
    }

    [[nodiscard]] std::optional<size_t> find_last_top_level_char(std::string_view text, char target)
    {
        DelimiterStack delimiters;
        bool in_string = false;
        std::optional<size_t> last_position;
        for (size_t position = 0; position < text.size(); ++position)
        {
            if (!in_string)
            {
                if (const auto end = comment_end(text, position))
                {
                    position = *end - 1;
                    continue;
                }
            }
            if (is_unescaped_quote(text, position))
            {
                in_string = !in_string;
            }
            else if (!in_string)
            {
                if (text[position] == target && delimiters.empty()) last_position = position;
                bool target_closed = false;
                consume_delimiter(text, position, delimiters, std::string_view::npos, target_closed);
            }
        }
        return last_position;
    }

    // Position of the ')' closing the call at @p open, skipping strings, comments and FEEL ranges.
    [[nodiscard]] std::optional<size_t> find_closing_paren(std::string_view text, size_t open)
    {
        DelimiterStack delimiters;
        bool in_string = false;
        for (size_t i = open; i < text.size(); ++i)
        {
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
            else if (!in_string)
            {
                bool target_closed = false;
                consume_delimiter(text, i, delimiters, open, target_closed);
                if (target_closed) return i;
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

    [[nodiscard]] json project_property(const json& list, std::string_view property)
    {
        json out = json::array();
        out.get_ref<json::array_t&>().reserve(list.size());
        for (const auto& item : list)
        {
            const auto it = item.find(property); // end() for non-objects, which project as null
            out.push_back(it != item.end() ? *it : json(nullptr));
        }
        return out;
    }

    // Filter: <listExpr>[<selector>]
    std::optional<json> try_apply_trailing_selector(
        std::string_view expr,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        // A trailing selector ends in ']', so an expression without one skips the scans below
        if (!expr.contains(']'))
        {
            return std::nullopt;
        }
        const auto last_significant = last_significant_position(expr);
        if (!last_significant || expr[*last_significant] != ']')
        {
            return std::nullopt;
        }
        const size_t rbracket = *last_significant;

        const auto lbracket_opt = find_last_top_level_char(expr, '[');
        if (!lbracket_opt.has_value())
        {
            return std::nullopt;
        }

        const size_t lbracket = lbracket_opt.value();
        if (lbracket == 0 || lbracket + 1 >= rbracket)
        {
            return std::nullopt;
        }

        const std::string_view base_expr = trim_view(expr.substr(0, lbracket));
        const std::string_view selector_expr = trim_view(expr.substr(lbracket + 1, rbracket - lbracket - 1));
        if (base_expr.empty() || selector_expr.empty())
        {
            return std::nullopt;
        }

        json base_val = Evaluator::evaluate(base_expr, input, eval_ctx);
        if (base_val.is_null())
        {
            return json(nullptr);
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

    std::optional<json> try_evaluate_list_filter_or_projection(
        std::string_view expression,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        const std::string_view expr = trim_view(expression);

        // Projection: <listExpr>.<property>. A '.' is required, so most expressions skip the delimiter scan.
        if (!expr.contains('.'))
        {
            return try_apply_trailing_selector(expr, input, eval_ctx);
        }
        if (const auto dot_pos = find_last_top_level_char(expr, '.');
            dot_pos.has_value() && *dot_pos > 0 && *dot_pos + 1 < expr.size())
        {
            const std::string_view base_expr = trim_view(expr.substr(0, *dot_pos));
            const std::string_view prop_name = trim_view(expr.substr(*dot_pos + 1));
            if (!base_expr.empty() && !prop_name.empty())
            {
                // Restrict projection interception to list-shaped bases (e.g. [..].y)
                // so numeric literals like -3.14 are not treated as property access.
                if (base_expr.back() != ']')
                {
                    return std::nullopt;
                }

                const json base_val = Evaluator::evaluate(base_expr, input, eval_ctx);
                if (base_val.is_array())
                {
                    return project_property(base_val, prop_name);
                }
            }
        }

        return try_apply_trailing_selector(expr, input, eval_ctx);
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

    std::string_view truncate_utf8(std::string_view text, size_t limit) noexcept
    {
        if (text.size() <= limit) return text;
        while (limit > 0 && (static_cast<unsigned char>(text[limit]) & 0xC0) == 0x80) --limit;
        return text.substr(0, limit);
    }

    std::string make_evaluation_failure_message(std::string_view expression, std::string_view cause)
    {
        constexpr std::string_view prefix = "FEEL expression evaluation failed: ";
        constexpr std::string_view ellipsis = "...";
        constexpr size_t max_excerpt = 120;
        constexpr size_t max_cause = 256;
        // A message built below stays under ~450 bytes, so only foreign or oversized ones are cut.
        constexpr size_t max_message = 480;

        if (cause.starts_with(prefix))
        {
            if (cause.size() <= max_message)
            {
                return std::string(cause);
            }
            return std::string(truncate_utf8(cause, max_message - ellipsis.size())).append(ellipsis);
        }

        const std::string_view excerpt = truncate_utf8(expression, max_excerpt);
        const std::string_view cause_head = truncate_utf8(cause, max_cause);
        std::string message;
        message.reserve(prefix.size() + excerpt.size() + cause_head.size() + 40);
        message.append(prefix).append(excerpt);
        if (excerpt.size() < expression.size())
        {
            message.append("... (").append(std::to_string(expression.size())).append(" chars)");
        }
        message.append(" - ").append(cause_head);
        if (cause_head.size() < cause.size())
        {
            message.append(ellipsis);
        }
        return message;
    }

    namespace {
    // Text-level interceptors that run before the expression is parsed
    [[nodiscard]] std::optional<json> try_evaluate_on_text(
        std::string_view expression,
        const json& input,
        const EvaluationContext& eval_ctx)
    {
        if (auto sort_with_lambda = try_evaluate_sort_with_lambda_precedes(expression, input, eval_ctx);
            sort_with_lambda.has_value())
        {
            return sort_with_lambda;
        }

        if (auto filter_or_projection = try_evaluate_list_filter_or_projection(expression, input, eval_ctx);
            filter_or_projection.has_value())
        {
            return filter_or_projection;
        }

        return try_evaluate_list_replace_match_overload(expression, input, eval_ctx);
    }
    } // namespace

    json Evaluator::evaluate(std::string_view expression, const json& input, const EvaluationContext& eval_ctx)
    {
        try
        {
            if (auto text_result = try_evaluate_on_text(expression, input, eval_ctx); text_result.has_value())
            {
                return std::move(text_result).value();
            }
        }
        catch (const std::runtime_error& e)
        {
            // Same bound as the AST path below; other exception types keep propagating unchanged
            throw std::runtime_error(make_evaluation_failure_message(expression, e.what()));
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
            throw std::runtime_error(make_evaluation_failure_message(expression, e.what()));
        }
    }

    namespace {
    // Conservative superset of the text forms intercepted by Evaluator::evaluate() before parsing
    [[nodiscard]] bool is_handled_on_text(std::string_view expression)
    {
        const std::string_view expr = trim_view(expression);
        if (starts_with_ci(expr, "sort") || starts_with_ci(expr, "list replace") || starts_with_ci(expr, "replace"))
        {
            return true;
        }
        if (const auto last = last_significant_position(expr); last.has_value() && expr[*last] == ']')
        {
            return true;
        }
        if (auto dot_pos = find_last_top_level_char(expr, '.'); dot_pos.has_value())
        {
            const auto base_last = last_significant_position(expr.substr(0, dot_pos.value()));
            if (base_last.has_value() && expr[*base_last] == ']') return true;
        }
        return false;
    }
    } // namespace

    bool needs_text_path(std::string_view expression)
    {
        return is_handled_on_text(expression) || expression.contains("function");
    }

    std::unique_ptr<ASTNode> Evaluator::compile(std::string_view expression)
    {
        if (is_handled_on_text(expression))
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
