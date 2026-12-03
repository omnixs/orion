/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#include <boost/test/unit_test.hpp>
#include <orion/bre/feel/evaluator.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include <orion/bre/ast_node.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <nlohmann/json.hpp>
#include "test_helpers.hpp"
#include <map>
#include <memory>
#include <stdexcept>

using json = nlohmann::json;
using namespace orion::bre;
using orion::bre::feel::test::get_test_eval_ctx;

namespace {

json evaluate_text(const std::string& expression, const json& input)
{
    return orion::bre::feel::Evaluator::evaluate(expression, input, get_test_eval_ctx());
}

// Same path the engine uses for literal decisions: parse once, evaluate the AST.
json evaluate_ast(const std::string& expression, const json& input)
{
    orion::bre::feel::Lexer lexer;
    orion::bre::feel::Parser parser;
    const auto ast = parser.parse(lexer.tokenize(expression));
    return ast->evaluate(input, get_test_eval_ctx());
}

} // namespace

BOOST_AUTO_TEST_SUITE(test_list_operations_suite)

// Test: Empty list literal
BOOST_AUTO_TEST_CASE(test_empty_list_literal)
{
    std::string expression = "[]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 0);
}

// Test: Simple number list
BOOST_AUTO_TEST_CASE(test_number_list_literal)
{
    std::string expression = "[1, 2, 3]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_EQUAL(result[0], 1);
    BOOST_CHECK_EQUAL(result[1], 2);
    BOOST_CHECK_EQUAL(result[2], 3);
}

// Test: String list
BOOST_AUTO_TEST_CASE(test_string_list_literal)
{
    std::string expression = "[\"apple\", \"banana\", \"cherry\"]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_EQUAL(result[0], "apple");
    BOOST_CHECK_EQUAL(result[1], "banana");
    BOOST_CHECK_EQUAL(result[2], "cherry");
}

// Test: Mixed type list
BOOST_AUTO_TEST_CASE(test_mixed_type_list)
{
    std::string expression = "[1, \"hello\", true, null]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 4);
    BOOST_CHECK_EQUAL(result[0], 1);
    BOOST_CHECK_EQUAL(result[1], "hello");
    BOOST_CHECK_EQUAL(result[2], true);
    BOOST_CHECK(result[3].is_null());
}

// Test: List with expressions
BOOST_AUTO_TEST_CASE(test_list_with_expressions)
{
    std::string expression = "[1 + 2, 3 * 4, 10 - 5]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_EQUAL(result[0], 3);
    BOOST_CHECK_EQUAL(result[1], 12);
    BOOST_CHECK_EQUAL(result[2], 5);
}

// Test: List with variables
BOOST_AUTO_TEST_CASE(test_list_with_variables)
{
    std::string expression = "[x, y, z]";
    json input = {
        {"x", 10},
        {"y", 20},
        {"z", 30}
    };
    
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, input, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_EQUAL(result[0], 10);
    BOOST_CHECK_EQUAL(result[1], 20);
    BOOST_CHECK_EQUAL(result[2], 30);
}

// Test: Nested lists
BOOST_AUTO_TEST_CASE(test_nested_lists)
{
    std::string expression = "[[1, 2], [3, 4], [5, 6]]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK(result[0].is_array());
    BOOST_CHECK_EQUAL(result[0].size(), 2);
    BOOST_CHECK_EQUAL(result[0][0], 1);
    BOOST_CHECK_EQUAL(result[0][1], 2);
    BOOST_CHECK_EQUAL(result[1][0], 3);
    BOOST_CHECK_EQUAL(result[1][1], 4);
    BOOST_CHECK_EQUAL(result[2][0], 5);
    BOOST_CHECK_EQUAL(result[2][1], 6);
}

// Test: List in function call
BOOST_AUTO_TEST_CASE(test_list_in_function_call)
{
    std::string expression = "all([true, true, true])";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_boolean());
    BOOST_CHECK_EQUAL(result, true);
}

// Test: Single element list
BOOST_AUTO_TEST_CASE(test_single_element_list)
{
    std::string expression = "[42]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 1);
    BOOST_CHECK_EQUAL(result[0], 42);
}

// Test: List with decimal numbers
BOOST_AUTO_TEST_CASE(test_decimal_list)
{
    std::string expression = "[1.5, 2.7, 3.14]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_CLOSE(result[0].get<double>(), 1.5, 0.001);
    BOOST_CHECK_CLOSE(result[1].get<double>(), 2.7, 0.001);
    BOOST_CHECK_CLOSE(result[2].get<double>(), 3.14, 0.001);
}

// Test: List with negative numbers
BOOST_AUTO_TEST_CASE(test_negative_number_list)
{
    std::string expression = "[-1, -2, -3]";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_array());
    BOOST_CHECK_EQUAL(result.size(), 3);
    BOOST_CHECK_EQUAL(result[0], -1);
    BOOST_CHECK_EQUAL(result[1], -2);
    BOOST_CHECK_EQUAL(result[2], -3);
}

// Test: List passed to any() function
BOOST_AUTO_TEST_CASE(test_any_with_list_literal)
{
    std::string expression = "any([false, false, true])";
    orion::bre::feel::Evaluator evaluator;
    json result = evaluator.evaluate(expression, {}, get_test_eval_ctx());
    
    BOOST_CHECK(result.is_boolean());
    BOOST_CHECK_EQUAL(result, true);
}

BOOST_AUTO_TEST_CASE(test_filter_predicate_uses_item_scope)
{
    const json input = {
        {"xs", {{{"a", 1}, {"b", nullptr}}, {{"a", 2}, {"b", 3}}, {{"a", 4}, {"b", 5}}}},
        {"threshold", 1}
    };

    const json result = orion::bre::feel::Evaluator::evaluate("count(xs[a > 1])", input, get_test_eval_ctx());
    BOOST_REQUIRE(result.is_number());
    BOOST_CHECK_EQUAL(result.get<int>(), 2);
}

BOOST_AUTO_TEST_CASE(test_filter_boolean_keyword_closers_are_preserved)
{
    const json input = {
        {"xs", {{{"a", 1}, {"b", true}}, {{"a", 2}, {"b", false}}, {{"a", 3}, {"b", true}}}}
    };

    const json matches_true = orion::bre::feel::Evaluator::evaluate("count(xs[b = true])", input, get_test_eval_ctx());
    const json matches_false = orion::bre::feel::Evaluator::evaluate("count(xs[b = false])", input, get_test_eval_ctx());
    BOOST_CHECK_EQUAL(matches_true.get<int>(), 2);
    BOOST_CHECK_EQUAL(matches_false.get<int>(), 1);
}

BOOST_AUTO_TEST_CASE(test_filter_index_selectors_use_one_based_indexing)
{
    const json input = {
        {"xs", {{{"a", 1}, {"b", nullptr}}, {{"a", 2}, {"b", 3}}, {{"a", 4}, {"b", 5}}}},
        {"n", 2}
    };

    BOOST_CHECK(orion::bre::feel::Evaluator::evaluate("xs[1]", input, get_test_eval_ctx()) == input["xs"][0]);
    BOOST_CHECK(orion::bre::feel::Evaluator::evaluate("xs[-1]", input, get_test_eval_ctx()) == input["xs"][2]);
    BOOST_CHECK(orion::bre::feel::Evaluator::evaluate("xs[0]", input, get_test_eval_ctx()).is_null());
    BOOST_CHECK(orion::bre::feel::Evaluator::evaluate("xs[n]", input, get_test_eval_ctx()) == input["xs"][1]);
}

BOOST_AUTO_TEST_CASE(test_filter_predicates_support_chaining_outer_variables_and_item)
{
    const json input = {
        {"ys", {{{"x", 1}, {"y", 8}}, {{"x", 2}, {"y", 4}}, {{"x", 3}, {"y", 2}}}},
        {"threshold", 1}
    };

    const json chained = orion::bre::feel::Evaluator::evaluate("ys[x > 0][y < 5]", input, get_test_eval_ctx());
    BOOST_REQUIRE(chained.is_array());
    BOOST_REQUIRE_EQUAL(chained.size(), 2);
    BOOST_CHECK_EQUAL(chained[0]["x"].get<int>(), 2);
    BOOST_CHECK_EQUAL(chained[1]["x"].get<int>(), 3);

    const json outer = orion::bre::feel::Evaluator::evaluate("ys[x > threshold]", input, get_test_eval_ctx());
    BOOST_REQUIRE(outer.is_array());
    BOOST_REQUIRE_EQUAL(outer.size(), 2);

    const json explicit_item = orion::bre::feel::Evaluator::evaluate("ys[item.x > 1]", input, get_test_eval_ctx());
    BOOST_REQUIRE(explicit_item.is_array());
    BOOST_REQUIRE_EQUAL(explicit_item.size(), 2);

    const json by_item = orion::bre::feel::Evaluator::evaluate("[1, 2, 3][item > 1]", json::object(), get_test_eval_ctx());
    BOOST_REQUIRE(by_item.is_array());
    BOOST_REQUIRE_EQUAL(by_item.size(), 2);
    BOOST_CHECK_EQUAL(by_item[0].get<int>(), 2);
    BOOST_CHECK_EQUAL(by_item[1].get<int>(), 3);
}

BOOST_AUTO_TEST_CASE(test_filter_computed_numeric_selectors_are_indexes)
{
    const json input = {
        {"xs", {10, 20, 30}},
        {"cfg", {{"idx", 2}}},
        {"flag", true},
        {"Index_Value", 3}
    };

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK_EQUAL(evaluate("[10, 20, 30][count([1, 2])]", input), 20);
        BOOST_CHECK_EQUAL(evaluate("xs[cfg.idx]", input), 20);
        BOOST_CHECK_EQUAL(evaluate("xs[if flag then 1 else 2]", input), 10);
        BOOST_CHECK_EQUAL(evaluate("xs[Index Value]", input), 30);
        BOOST_CHECK_EQUAL(evaluate("[10, 20, 30][[1, 2][1]]", input), 10);
        BOOST_CHECK(evaluate("xs[5]", input).is_null());
    }
}

BOOST_AUTO_TEST_CASE(test_filter_numeric_selector_with_unused_branch_or_local_binding)
{
    const json input = {{"xs", {10, 20}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK_EQUAL(evaluate("xs[if true then 2 else missing]", input), 20);
        BOOST_CHECK_EQUAL(evaluate("xs[count(for x in [1, 2] return x)]", input), 20);
    }
}

BOOST_AUTO_TEST_CASE(test_filter_index_beyond_int_range_is_null)
{
    const json input = {{"xs", {10, 20}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK(evaluate("xs[2147483648]", input).is_null());
        BOOST_CHECK(evaluate("xs[-2147483648]", input).is_null());
        BOOST_CHECK(evaluate("xs[9223372036854775807]", input).is_null());
        BOOST_CHECK(evaluate("xs[-9223372036854775807]", input).is_null());
        BOOST_CHECK_EQUAL(evaluate("xs[-2]", input), 10);
    }
}

BOOST_AUTO_TEST_CASE(test_filter_fractional_indexes_are_not_truncated)
{
    const json input = {{"xs", {10, 20, 30}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK(evaluate("xs[1.9]", input).is_null());
        BOOST_CHECK(evaluate("xs[-1.9]", input).is_null());
    }
}

BOOST_AUTO_TEST_CASE(test_filter_scalar_index_and_predicate_semantics)
{
    const json input = {{"x", 42}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK_EQUAL(evaluate("x[1]", input), 42);
        BOOST_CHECK(evaluate("x[-1]", input).is_null());
        BOOST_CHECK(evaluate("x[2]", input).is_null());
        BOOST_CHECK_EQUAL(evaluate("[x][-1]", input), 42);
        BOOST_CHECK(evaluate("x[item > 1]", input) == json::array({42}));
        BOOST_CHECK(evaluate("x[item < 1]", input) == json::array());
    }
}

BOOST_AUTO_TEST_CASE(test_filter_does_not_hide_unknown_function_errors)
{
    const json input = {{"xs", {1, 2}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK_THROW(evaluate("xs[unknownFunction()]", input), std::runtime_error);
    }
}

BOOST_AUTO_TEST_CASE(test_filter_applies_after_standalone_function_call)
{
    const std::string replaced = "list replace([1, 2], function(x, y) x = 1, 9)[keep]";
    BOOST_CHECK(evaluate_text(replaced, {{"keep", false}}) == json::array());
    BOOST_CHECK(evaluate_text(replaced, {{"keep", true}}) == json::array({9, 2}));
    BOOST_CHECK_EQUAL(evaluate_text("list replace([1, 2], function(x, y) x = 1, 9)[2]", json::object()), 2);
    BOOST_CHECK_EQUAL(evaluate_text("sort([3, 1, 2], function(x, y) x < y)[1]", json::object()), 1);
}

BOOST_AUTO_TEST_CASE(test_sort_lambda_call_boundary_preserves_half_open_ranges)
{
    BOOST_CHECK(evaluate_text(
        "sort([2, 1], function(x, y) x < y and x in [0..10))", json::object()) == json::array({1, 2}));
    BOOST_CHECK_EQUAL(evaluate_text(
        "sort([2, 1], function(x, y) x < y and x in [0..10))[1]", json::object()), 1);
    BOOST_CHECK(evaluate_text(
        "sort([2, 1], function(x, y) x < y and x in (0..10])", json::object()) == json::array({1, 2}));
}

BOOST_AUTO_TEST_CASE(test_lambda_call_with_escaped_backslash)
{
    const std::string expression = R"feel(sort([2, 1], function(x, y) x < y and string length("\\") = 1))feel";
    BOOST_CHECK(evaluate_text(expression, json::object()) == json::array({1, 2}));
    BOOST_CHECK_EQUAL(evaluate_text(expression + "[1]", json::object()), 1);
}

BOOST_AUTO_TEST_CASE(test_lambda_call_allows_trailing_feel_comments)
{
    BOOST_CHECK(evaluate_text("sort([2, 1], function(x, y) x < y) // trailing comment", json::object()) ==
                json::array({1, 2}));
    BOOST_CHECK(evaluate_text("sort([2, 1], function(x, y) x < y) /* trailing comment */", json::object()) ==
                json::array({1, 2}));
}

BOOST_AUTO_TEST_CASE(test_filter_after_lambda_call_allows_trailing_comments)
{
    BOOST_CHECK_EQUAL(evaluate_text(
        "sort([2, 1], function(x, y) x < y)[1] /* trailing comment */", json::object()), 1);
    BOOST_CHECK_EQUAL(evaluate_text(
        "list replace([1, 2], function(x, y) x = 1, 9)[2] // trailing comment", json::object()), 2);
}

BOOST_AUTO_TEST_CASE(test_lambda_call_with_comments_containing_delimiters)
{
    const std::string sorted = "sort([2, 1], function(x, y) x < y /* ), [ */)";
    BOOST_CHECK(evaluate_text(sorted, json::object()) == json::array({1, 2}));
    BOOST_CHECK_EQUAL(evaluate_text(sorted + "[1]", json::object()), 1);
    BOOST_CHECK(evaluate_text("sort([2, 1], function(x, y) x < y // )\n)", json::object()) == json::array({1, 2}));
    BOOST_CHECK(evaluate_text("list replace([1, 2], function(x, y) x = 1 /* , ) */, 9)", json::object()) == json::array({9, 2}));
}

BOOST_AUTO_TEST_CASE(test_filter_items_missing_a_field_are_not_selected)
{
    const json input = {
        {"xs", {{{"active", true}, {"name", "one"}}, {{"active", false}, {"name", "two"}}, {{"other", 1}}}}
    };

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK(evaluate("[{a: 1}, {c: 2}][a > 0]", input) == json::array({{{"a", 1}}}));
        BOOST_CHECK(evaluate("xs[active]", input) == json::array({input["xs"][0]}));
        BOOST_CHECK(evaluate("xs[contains(name, \"o\")]", input) == json::array({input["xs"][0], input["xs"][1]}));
    }
}

BOOST_AUTO_TEST_CASE(test_filter_items_missing_a_field_are_null_in_predicates)
{
    const json input = {{"xs", {{{"a", 1}}, {{"a", 2}, {"b", 3}}, {{"a", 3}, {"b", nullptr}}}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        // An unresolved name is null in item scope (as is item.b), so null-true predicates select the item.
        BOOST_CHECK(evaluate("xs[b = null]", input) == json::array({input["xs"][0], input["xs"][2]}));
        BOOST_CHECK(evaluate("xs[item.b = null]", input) == json::array({input["xs"][0], input["xs"][2]}));
        BOOST_CHECK(evaluate("xs[b = 3]", input) == json::array({input["xs"][1]}));
    }
}

BOOST_AUTO_TEST_CASE(test_nested_filter_selector_does_not_see_outer_null_binding)
{
    // The inner selector's field `g` belongs to the inner items; it must not resolve to null while the
    // selector is probed as an index in the outer item scope.
    const json input = {{"outer", {{{"ys", {{{"g", true}}, {{"g", false}}}}}}}};

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK_EQUAL(evaluate("count(outer[count(ys[if g then 1 else 2]) > 0])", input), 0);
    }
}

BOOST_AUTO_TEST_CASE(test_sort_with_range_and_filter_inside_call_parentheses)
{
    const json input = {{"xs", {5, 7, 6}}};
    const std::string sorted = "sort(for i in 1..3 return xs[i], function(a, b) a > b)";
    BOOST_CHECK(evaluate_text(sorted, input) == json::array({7, 6, 5}));
    BOOST_CHECK_EQUAL(evaluate_text(sorted + "[1]", input), 7);
}

BOOST_AUTO_TEST_CASE(test_request_data_cannot_make_undefined_names_null)
{
    // Name resolution is switched by the evaluation context, never by keys in the data scope.
    const json marker_input = {{"orion.unresolved_name_is_null", true}, {"xs", {1, 2}}};
    BOOST_CHECK_THROW(evaluate_ast("missing_name", marker_input), std::runtime_error);
    BOOST_CHECK_THROW(evaluate_text("missing_name + 1", marker_input), std::runtime_error);
    BOOST_CHECK_THROW(evaluate_ast("xs[1] + missing_name", marker_input), std::runtime_error);

    // An item field of that name must not disturb null-binding for the following items.
    const json items = {{"xs", {{{"orion.unresolved_name_is_null", 1}, {"a", 1}}, {{"a", 2}}, {{"a", 3}}}}};
    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK(evaluate("xs[b = null]", items) == items["xs"]);
    }
}

BOOST_AUTO_TEST_CASE(test_bkm_called_from_filter_predicate_keeps_undefined_names_strict)
{
    // Direct references to a missing item field are null in a predicate; a BKM body keeps its errors.
    BusinessKnowledgeModel bkm;
    bkm.name = "strict_bkm";
    bkm.expression_text = "undefined_name";
    bkm.expression_ast = std::make_unique<ASTNode>(ASTNodeType::VARIABLE, "undefined_name");
    const std::map<std::string, const BusinessKnowledgeModel*, std::less<>> bkms{{bkm.name, &bkm}};
    orion::bre::feel::RegexCache cache;
    EvaluationContext context(cache);
    context.bkm_map = &bkms;

    const json input = {{"xs", {1, 2}}};
    BOOST_CHECK_THROW(static_cast<void>(orion::bre::feel::Evaluator::evaluate("xs[strict_bkm() = 1]", input, context)),
                      std::runtime_error);
    BOOST_CHECK(orion::bre::feel::Evaluator::evaluate("xs[undefined_name = null]", input, context) == input["xs"]);
}

BOOST_AUTO_TEST_CASE(test_filter_repros_from_profile)
{
    const json input = {
        {"xs", {{{"a", 1}, {"b", nullptr}}, {{"a", 2}, {"b", 3}}}}
    };

    for (const auto& evaluate : {evaluate_text, evaluate_ast})
    {
        BOOST_CHECK(evaluate("for x in xs[b != null] return x.a", input) == json::array({2}));
        BOOST_CHECK(evaluate("for x in xs[a > 1 and b != null] return x.a", input) == json::array({2}));
        BOOST_CHECK(evaluate("every x in xs[b != null] satisfies x.a > 1", input) == true);
        BOOST_CHECK_EQUAL(evaluate("if count(xs[b != null]) > 0 then 1 else 0", input), 1);
        BOOST_CHECK(evaluate("[{item: 5}][item > 1]", input) == json::array({{{"item", 5}}}));
    }
}

BOOST_AUTO_TEST_SUITE_END()


// Test: Empty list literal
