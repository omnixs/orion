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

#include <orion/bre/feel/unary.hpp>
#include <orion/bre/feel/types.hpp>
#include <orion/bre/feel/parser.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include <orion/bre/evaluation_context.hpp>
#include <ctre.hpp>
#include <algorithm>
#include <charconv>
#include <iostream>
#include <new>
#include "common/util.hpp" // added for orion::common::trim, split

namespace orion::bre::feel {
    static std::string_view unquote_view(std::string_view str)
    {
        if (str.size() >= 2 && ((str.front() == '"' && str.back() == '"') || (str.front() == '\'' && str.back() == '\'')))
        {
            return str.substr(1, str.size() - 2);
        }
        return str;
    }

    static std::string unquote(std::string str)
    {
        if (const std::string_view inner = unquote_view(str); inner.size() != str.size())
        {
            return std::string(inner);
        }
        return str;
    }

    static bool parse_bool(std::string_view str, bool& value)
    {
        if (str == "true" || str == "True" || str == "TRUE")
        {
            value = true;
            return true;
        }
        if (str == "false" || str == "False" || str == "FALSE")
        {
            value = false;
            return true;
        }
        return false;
    }

    // Text form of a FEEL function-call result as used in unary test comparisons
    static std::string feel_result_text(const nlohmann::json& result)
    {
        if (result.is_string()) {
            return result.get<std::string>();  // Avoid quotes around strings
        }
        // For all other types (int, float, bool, null, objects, arrays), dump() handles formatting correctly
        return result.dump();
    }

    // Helper: Evaluate FEEL expressions (typically function calls)
    // E.g., "duration(\"PT31H\")" -> "PT31H"
    // Returns original expression if it's not a FEEL function call
    static std::string evaluate_feel_functions(std::string_view expression)
    {
        // Check if expression looks like a FEEL function call
        // FEEL functions have the pattern: function_name(args)
        // If no parenthesis, it's a plain literal - return as-is
        if (expression.find('(') == std::string_view::npos)
        {
            return std::string(expression);
        }
        
        feel::Lexer lexer;
        std::string expression_str(expression);  // Store expression to keep string_view tokens valid
        auto tokens = lexer.tokenize(expression_str);
        
        feel::Parser parser;
        auto ast = parser.parse(tokens);
        
        feel::RegexCache regex_cache;
        orion::bre::EvaluationContext eval_ctx(regex_cache);
        return feel_result_text(ast->evaluate(nlohmann::json::object(), eval_ctx));
    }

    static bool parse_number(std::string_view str, double& out)
    {
        auto str_view = std::string_view(str);
        double value{};
        auto [ptr, error_code] = std::from_chars(str_view.data(), str_view.data() + str_view.size(), value);
        if (error_code == std::errc() && ptr == str_view.data() + str_view.size())
        {
            out = value;
            return true;
        }
        return false;
    }

    // Helper: Three-way comparison for numeric types
    static int compare_numbers(double lhs, double rhs)
    {
        if (lhs < rhs) { return -1;
}
        if (lhs > rhs) { return 1;
}
        return 0;
    }

    // Main dispatcher for numeric and temporal values, with lexical fallback. Both operands are already
    // evaluated (function calls resolved to their text).
    static int cmp_evaluated(std::string_view lhs_evaluated, std::string_view rhs_evaluated)
    {
        // Unquote string literals for comparison
        const std::string_view lhs_unquoted = unquote_view(lhs_evaluated);
        const std::string_view rhs_unquoted = unquote_view(rhs_evaluated);
        
        // Try numeric comparison
        double num_lhs = 0.0;
        double num_rhs = 0.0;
        if (parse_number(lhs_unquoted, num_lhs) && parse_number(rhs_unquoted, num_rhs))
        {
            return compare_numbers(num_lhs, num_rhs);
        }
        
        if (auto result = compare_temporal_values(lhs_unquoted, rhs_unquoted))
        {
            return *result;
        }
        
        // Fallback: String comparison (use unquoted for consistent behavior)
        if (lhs_unquoted < rhs_unquoted) { return -1;
}
        if (lhs_unquoted > rhs_unquoted) { return 1;
}
        return 0;
    }

    static int cmp_values(std::string_view lhs, std::string_view rhs)
    {
        // Evaluate any FEEL function calls first (e.g., duration("PT31H"))
        const std::string lhs_evaluated = evaluate_feel_functions(lhs);
        const std::string rhs_evaluated = evaluate_feel_functions(rhs);
        return cmp_evaluated(lhs_evaluated, rhs_evaluated);
    }

    static bool match_single_literal(std::string_view test, std::string_view cand)
    {
        std::string test_val = unquote(orion::common::trim(test));
        std::string cand_val = orion::common::trim(cand);
        double num_test = 0.0;
        double num_cand = 0.0;
        if (parse_number(test_val, num_test) && parse_number(cand_val, num_cand))
        {
            return num_test == num_cand;
        }
        bool bool_test = false;
        bool bool_cand = false;
        if (parse_bool(test_val, bool_test) && parse_bool(cand_val, bool_cand))
        {
            return bool_test == bool_cand;
        }
        if (auto date_test = parse_date(test_val))
        {
            if (auto date_cand = parse_date(cand_val))
            {
                return *date_test == *date_cand;
            }
            else
            {
                return false;
            }
        }
        if (auto time_test = parse_time(test_val))
        {
            if (auto time_cand = parse_time(cand_val))
            {
                return *time_test == *time_cand;
            }
            else
            {
                return false;
            }
        }
        if (auto datetime_test = parse_datetime(test_val))
        {
            if (auto datetime_cand = parse_datetime(cand_val))
            {
                return *datetime_test == *datetime_cand;
            }
            else
            {
                return false;
            }
        }
        if (auto duration_test = parse_duration(test_val))
        {
            if (auto duration_cand = parse_duration(cand_val))
            {
                return *duration_test == *duration_cand;
            }
            else
            {
                return false;
            }
        }
        return test_val == cand_val;
    }

    static std::optional<size_t> not_test_open_paren(std::string_view test)
    {
        if (!test.starts_with("not"))
        {
            return std::nullopt;
        }
        const auto open = test.find_first_not_of(" \t\r\n", 3);
        if (open == std::string_view::npos || test[open] != '(')
        {
            return std::nullopt;
        }
        return open;
    }

    // Helper: Handle not() function - returns true if NONE of the inner tests match
    static bool match_not_function(std::string_view test, size_t open, std::string_view candidate)
    {
        if (!test.ends_with(")"))
        {
            return false;
        }
        auto inner = test.substr(open + 1, test.size() - open - 2);
        for (auto& part : orion::common::split(inner, ','))
        {
            if (unary_test_matches(orion::common::trim(part), candidate))
            {
                return false;
            }
        }
        return true;
    }

    // Helper: Handle comma-separated list - returns true if ANY test matches
    static bool match_list(std::string_view test, std::string_view candidate)
    {
        for (auto& part : orion::common::split(test, ','))
        {
            if (unary_test_matches(orion::common::trim(part), candidate))
            {
                return true;
            }
        }
        return false;
    }

    // Helper: Handle comparison operators (<, <=, >, >=, ==)
    static auto match_comparison_pattern(std::string_view test)
    {
        return ctre::match<R"(^\s*([<>]=?|==)\s*(.+)\s*$)">(test);
    }

    static bool match_comparison(std::string_view test, std::string_view candidate)
    {
        if (auto match = match_comparison_pattern(test))
        {
            std::string oper = match.get<1>().to_string();
            std::string rhs = orion::common::trim(match.get<2>().to_string());
            
            // FEEL evaluation happens inside cmp_values()
            int cmp_result = cmp_values(candidate, rhs);

            if (oper == "<") { return cmp_result < 0;
}
            if (oper == "<=") { return cmp_result <= 0;
}
            if (oper == ">") { return cmp_result > 0;
}
            if (oper == ">=") { return cmp_result >= 0;
}
            if (oper == "==") { return cmp_result == 0;
}
        }
        return false;
    }

    // Helper: Handle range test [a..b], (a..b), [a..b), (a..b], including the ]a..b] / [a..b[ aliases
    static auto match_range_pattern(std::string_view test)
    {
        return ctre::match<R"(^\s*([\[(\]])\s*(.+)\s*\.\.\s*(.+)\s*([\])\[])\s*$)">(test);
    }

    static bool match_range(std::string_view test, std::string_view candidate)
    {
        if (auto match = match_range_pattern(test))
        {
            bool inc_l = match.get<1>().to_view() == "[";
            bool inc_r = match.get<4>().to_view() == "]";
            std::string lower = orion::common::trim(match.get<2>().to_string());
            std::string upper = orion::common::trim(match.get<3>().to_string());
            
            int cmp_lower = cmp_values(candidate, lower);
            int cmp_upper = cmp_values(candidate, upper);
            
            bool left_ok = inc_l ? (cmp_lower >= 0) : (cmp_lower > 0);
            bool right_ok = inc_r ? (cmp_upper <= 0) : (cmp_upper < 0);
            return left_ok && right_ok;
        }
        return false;
    }

    // Main dispatcher: Try each test type in order
    bool unary_test_matches(std::string_view test_raw, std::string_view candidate)
    {
        std::string test = orion::common::trim(test_raw);
        
        // Special case: "-" or empty means always match
        if (test == "-" || test.empty())
        {
            return true;
        }

        // Try not() function
        if (const auto open = not_test_open_paren(test))
        {
            return match_not_function(test, *open, candidate);
        }

        // Try comma-separated list
        if (test.find(',') != std::string::npos)
        {
            return match_list(test, candidate);
        }

        // Try comparison operators
        if (match_comparison(test, candidate))
        {
            return true;
        }

        // Try range test
        if (match_range(test, candidate))
        {
            return true;
        }

        // Fallback: literal match
        return match_single_literal(test, candidate);
    }

    namespace
    {
        template <typename T>
        void classify(T& value)
        {
            double num = 0.0;
            if (parse_number(value.text, num)) { value.number = num; }
            bool flag = false;
            if (parse_bool(value.text, flag)) { value.boolean = flag; }
            value.date = parse_date(value.text);
            value.time = parse_time(value.text);
            value.datetime = parse_datetime(value.text);
            value.duration = parse_duration(value.text);
        }

        // Same decision order as match_single_literal(), on pre-classified values.
        template <typename Lit, typename Cand>
        bool literal_matches(const Lit& lit, const Cand& cand)
        {
            if (lit.number && cand.number) { return *lit.number == *cand.number; }
            if (lit.boolean && cand.boolean) { return *lit.boolean == *cand.boolean; }
            if (lit.date) { return cand.date && *lit.date == *cand.date; }
            if (lit.time) { return cand.time && *lit.time == *cand.time; }
            if (lit.datetime) { return cand.datetime && *lit.datetime == *cand.datetime; }
            if (lit.duration) { return cand.duration && *lit.duration == *cand.duration; }
            return lit.text == cand.text;
        }
    } // namespace

    UnaryCandidate::UnaryCandidate(std::string candidate)
        : raw(std::move(candidate)), text(orion::common::trim(raw))
    {
        classify(*this);
    }

    namespace
    {
        constexpr bool has_call(std::string_view text) noexcept
        {
            return text.find('(') != std::string_view::npos;
        }

        // Parsed once at model load; the text is the bound as unary_test_matches() would evaluate it.
        // Returns nullptr when the bound does not parse (it then keeps failing at evaluation, as before).
        std::unique_ptr<ASTNode> parse_call_bound(std::string_view text)
        {
            try
            {
                Lexer lexer;
                const std::string owned(text); // tokens are views into the text
                auto tokens = lexer.tokenize(owned);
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
    } // namespace

    std::optional<CompiledUnaryTests::Item> CompiledUnaryTests::compile_call_bounds(const std::string& item)
    {
        auto make_bound = [](std::string_view text, bool& ok) {
            Bound bound;
            bound.text = orion::common::trim(text);
            if (has_call(bound.text))
            {
                bound.ast = parse_call_bound(bound.text);
                ok = ok && bound.ast != nullptr;
            }
            return bound;
        };

        if (auto match = match_comparison_pattern(item))
        {
            bool ok = true;
            Comparison comparison;
            comparison.text = item;
            const std::string_view oper = match.get<1>().to_view();
            comparison.op = oper == "<"    ? CompareOp::Less
                            : oper == "<=" ? CompareOp::LessEqual
                            : oper == ">"  ? CompareOp::Greater
                            : oper == ">=" ? CompareOp::GreaterEqual
                                           : CompareOp::Equal;
            comparison.rhs = make_bound(match.get<2>().to_view(), ok);
            if (ok && comparison.rhs.ast) return Item(std::move(comparison));
            return std::nullopt;
        }
        if (auto match = match_range_pattern(item))
        {
            bool ok = true;
            Range range;
            range.text = item;
            range.include_lower = match.get<1>().to_view() == "[";
            range.include_upper = match.get<4>().to_view() == "]";
            range.lower = make_bound(match.get<2>().to_view(), ok);
            range.upper = make_bound(match.get<3>().to_view(), ok);
            if (ok && (range.lower.ast || range.upper.ast)) return Item(std::move(range));
        }
        return std::nullopt;
    }

    CompiledUnaryTests::Item CompiledUnaryTests::compile_item(std::string item)
    {
        const bool literal = !item.empty() && item != "-" && !not_test_open_paren(item) &&
                             !match_comparison_pattern(item) && !match_range_pattern(item);
        if (!literal)
        {
            if (auto bounds = compile_call_bounds(item)) return std::move(*bounds);
            return item;
        }
        Literal lit;
        lit.text = unquote(std::move(item));
        classify(lit);
        return lit;
    }

    std::optional<CompiledUnaryTests> CompiledUnaryTests::compile(std::string_view test)
    {
        // Lists take the match_list() route in unary_test_matches(); a single test is compiled
        // only when it has function-call bounds to parse.
        std::string trimmed = orion::common::trim(test);
        if (not_test_open_paren(trimmed))
        {
            return std::nullopt;
        }

        CompiledUnaryTests compiled;
        if (trimmed.find(',') == std::string::npos)
        {
            auto bounds = compile_call_bounds(trimmed);
            if (!bounds) return std::nullopt;
            compiled.items_.push_back(std::move(*bounds));
        }
        else
        {
            for (const auto& part : orion::common::split(trimmed, ','))
            {
                compiled.items_.push_back(compile_item(orion::common::trim(part)));
            }
        }
        return compiled;
    }

    namespace
    {
        // Text of an evaluated bound. A function call runs with the caller's context in `input`, or in an
        // empty scope that is created only here, so matching without calls never allocates one.
        std::string evaluate_bound_text(const std::string& text, const ASTNode* ast,
                                        const EvaluationContext* eval_ctx, const nlohmann::json* input)
        {
            if (ast == nullptr) return text;
            if (input != nullptr) return feel_result_text(ast->evaluate(*input, *eval_ctx));
            return feel_result_text(ast->evaluate(nlohmann::json::object(), *eval_ctx));
        }

        // Comparison and range tests never equal a literal other than their own text, which is the only
        // thing unary_test_matches() falls back to once the comparison or range is false.
        bool equals_own_text(const std::string& text, const UnaryCandidate& candidate)
        {
            return unquote_view(text) == candidate.text;
        }
    } // namespace

    bool CompiledUnaryTests::comparison_matches(const Comparison& comparison, std::string_view lhs,
                                                const UnaryCandidate& candidate, const EvalScope& scope)
    {
        const std::string rhs = evaluate_bound_text(comparison.rhs.text, comparison.rhs.ast.get(), scope.ctx, scope.input);
        const int result = cmp_evaluated(lhs, rhs);
        switch (comparison.op)
        {
            case CompareOp::Less: if (result < 0) return true; break;
            case CompareOp::LessEqual: if (result <= 0) return true; break;
            case CompareOp::Greater: if (result > 0) return true; break;
            case CompareOp::GreaterEqual: if (result >= 0) return true; break;
            case CompareOp::Equal: if (result == 0) return true; break;
        }
        return equals_own_text(comparison.text, candidate);
    }

    bool CompiledUnaryTests::range_matches(const Range& range, std::string_view lhs,
                                           const UnaryCandidate& candidate, const EvalScope& scope)
    {
        const std::string lower = evaluate_bound_text(range.lower.text, range.lower.ast.get(), scope.ctx, scope.input);
        const int cmp_lower = cmp_evaluated(lhs, lower);
        const std::string upper = evaluate_bound_text(range.upper.text, range.upper.ast.get(), scope.ctx, scope.input);
        const int cmp_upper = cmp_evaluated(lhs, upper);
        const bool left_ok = range.include_lower ? (cmp_lower >= 0) : (cmp_lower > 0);
        const bool right_ok = range.include_upper ? (cmp_upper <= 0) : (cmp_upper < 0);
        return (left_ok && right_ok) || equals_own_text(range.text, candidate);
    }

    bool CompiledUnaryTests::item_matches(const Item& item, const UnaryCandidate& candidate, const EvalScope& scope)
    {
        if (const auto* lit = std::get_if<Literal>(&item))
        {
            return literal_matches(*lit, candidate);
        }
        if (const auto* text = std::get_if<std::string>(&item))
        {
            return unary_test_matches(*text, candidate.raw);
        }

        // The candidate keeps its legacy treatment: text that contains a call is evaluated as FEEL.
        const bool candidate_has_call = has_call(candidate.raw);
        const std::string lhs_storage = candidate_has_call ? evaluate_feel_functions(candidate.raw) : std::string();
        const std::string_view lhs = candidate_has_call ? std::string_view(lhs_storage) : std::string_view(candidate.raw);

        if (const auto* comparison = std::get_if<Comparison>(&item))
        {
            return comparison_matches(*comparison, lhs, candidate, scope);
        }
        return range_matches(std::get<Range>(item), lhs, candidate, scope);
    }

    bool CompiledUnaryTests::matches_impl(const UnaryCandidate& candidate, const EvalScope& scope) const
    {
        return std::ranges::any_of(items_, [&](const Item& item) {
            return item_matches(item, candidate, scope);
        });
    }

    bool CompiledUnaryTests::has_call_bounds() const noexcept
    {
        return std::ranges::any_of(items_, [](const Item& item) {
            if (const auto* comparison = std::get_if<Comparison>(&item)) return comparison->rhs.ast != nullptr;
            if (const auto* range = std::get_if<Range>(&item))
            {
                return range->lower.ast != nullptr || range->upper.ast != nullptr;
            }
            return false;
        });
    }

    bool CompiledUnaryTests::matches(const UnaryCandidate& candidate, const EvaluationContext& eval_ctx) const
    {
        return matches_impl(candidate, EvalScope{&eval_ctx, nullptr});
    }

    bool CompiledUnaryTests::matches(const UnaryCandidate& candidate, const EvaluationContext& eval_ctx,
                                     const nlohmann::json& input) const
    {
        return matches_impl(candidate, EvalScope{&eval_ctx, &input});
    }

    bool CompiledUnaryTests::matches(const UnaryCandidate& candidate) const
    {
        if (!has_call_bounds()) return matches_impl(candidate, EvalScope{});

        RegexCache regex_cache;
        const EvaluationContext eval_ctx(regex_cache);
        return matches_impl(candidate, EvalScope{&eval_ctx, nullptr});
    }
}
