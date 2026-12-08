/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#include <boost/test/unit_test.hpp>
#include <orion/api/engine.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <orion/bre/dmn_model.hpp>
#include <orion/bre/feel/evaluator.hpp>
#include <nlohmann/json.hpp>
#include "feel/test_helpers.hpp"
#include "../../src/bre/failure_path.hpp"
#include <chrono>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
using json = nlohmann::json;
using orion::bre::feel::Evaluator;
using orion::bre::feel::make_evaluation_failure_message;

constexpr std::string_view failure_prefix = "FEEL expression evaluation failed: ";
constexpr size_t message_limit = 512;

std::string make_large_failing_expression(size_t terms = 5000)
{
    std::string expression = "sum([1";
    for (size_t i = 0; i < terms; ++i) expression += ", 1";
    return expression + "]) + missing_name";
}

std::string failure_message_of(std::string_view expression)
{
    try
    {
        static_cast<void>(Evaluator::evaluate(expression, json::object(), orion::bre::feel::test::get_test_eval_ctx()));
    }
    catch (const std::runtime_error& e)
    {
        return e.what();
    }
    return {};
}
}

BOOST_AUTO_TEST_SUITE(failure_path_tests)

BOOST_AUTO_TEST_CASE(failure_message_keeps_short_expression_and_cause)
{
    BOOST_CHECK_EQUAL(make_evaluation_failure_message("a + b", "Undefined variable: b"),
                      std::string(failure_prefix) + "a + b - Undefined variable: b");
}

BOOST_AUTO_TEST_CASE(failure_message_bounds_expression_and_cause)
{
    const std::string expression(20000, 'x');
    const std::string cause(5000, 'c');
    const std::string message = make_evaluation_failure_message(expression, cause);
    BOOST_CHECK_LT(message.size(), message_limit);
    BOOST_CHECK(message.starts_with(failure_prefix));
    BOOST_CHECK(message.contains("(20000 chars)"));
    BOOST_CHECK(message.ends_with("..."));
}

BOOST_AUTO_TEST_CASE(failure_message_does_not_grow_when_nested)
{
    const std::string inner = make_evaluation_failure_message(std::string(20000, 'x'), "Undefined variable: y");
    BOOST_CHECK_EQUAL(make_evaluation_failure_message(std::string(30000, 'z'), inner), inner);
}

BOOST_AUTO_TEST_CASE(failure_message_bounds_oversized_already_wrapped_cause)
{
    const std::string wrapped = std::string(failure_prefix) + std::string(5000, 'w');
    const std::string message = make_evaluation_failure_message("expr", wrapped);
    BOOST_CHECK_LT(message.size(), message_limit);
    BOOST_CHECK(message.starts_with(failure_prefix));
    BOOST_CHECK(message.ends_with("..."));
}

BOOST_AUTO_TEST_CASE(failure_message_cuts_on_character_boundary)
{
    // 119 ASCII characters followed by two-byte characters: the 120-byte limit falls inside one
    std::string multibyte(119, 'a');
    for (int i = 0; i < 50; ++i) multibyte += "\xC3\xA9";
    const std::string message = make_evaluation_failure_message(multibyte, "cause");
    const size_t excerpt_end = message.find("... (");
    BOOST_REQUIRE(excerpt_end != std::string::npos);
    BOOST_CHECK_EQUAL(excerpt_end, failure_prefix.size() + 119);
}

BOOST_AUTO_TEST_CASE(failing_large_expression_reports_bounded_message_naming_cause)
{
    const std::string expression = make_large_failing_expression();
    BOOST_REQUIRE_GT(expression.size(), 15000u);
    const std::string message = failure_message_of(expression);
    BOOST_REQUIRE(!message.empty());
    BOOST_CHECK_LT(message.size(), message_limit);
    BOOST_CHECK(message.contains("missing_name"));
}

BOOST_AUTO_TEST_CASE(needs_text_path_flags_only_text_handled_forms)
{
    BOOST_CHECK(!orion::bre::feel::needs_text_path("a + b"));
    BOOST_CHECK(!orion::bre::feel::needs_text_path("count(xs)"));
    BOOST_CHECK(!orion::bre::feel::needs_text_path("if x > 1 then 2 else 3"));
    BOOST_CHECK(!orion::bre::feel::needs_text_path("{a: 1, b: a + 1}.b"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("xs[a > 1]"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("[1, 2, 3][1]"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("xs[a > 1].a"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("sort(xs, function(a, b) a < b)"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("list replace(xs, function(a, b) a > b, 0)"));
    BOOST_CHECK(orion::bre::feel::needs_text_path("f(function(x) x)"));
}

BOOST_AUTO_TEST_CASE(literal_decision_rethrows_ast_failure_without_text_retry)
{
    orion::bre::LiteralDecision decision;
    decision.name = "broken";
    decision.expression_text = "missing_name + 1";
    decision.expression_ast = Evaluator::compile(decision.expression_text);
    decision.text_fallback = orion::bre::feel::needs_text_path(decision.expression_text);
    BOOST_REQUIRE(decision.expression_ast);
    BOOST_REQUIRE(!decision.text_fallback);

    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> no_bkms;
    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    try
    {
        static_cast<void>(decision.evaluate(json::object(), no_bkms, context));
        BOOST_FAIL("Expected the undefined name to fail");
    }
    catch (const std::runtime_error& e)
    {
        // Same wrapped error the text retry used to report
        BOOST_CHECK(std::string_view(e.what()).starts_with(failure_prefix));
        BOOST_CHECK(std::string_view(e.what()).contains("missing_name"));
    }
}

BOOST_AUTO_TEST_CASE(literal_decision_failure_with_very_long_name_is_bounded)
{
    orion::bre::LiteralDecision decision;
    decision.name = "broken";
    decision.expression_text = std::string(5000, 'a') + " + 1";
    decision.expression_ast = Evaluator::compile(decision.expression_text);
    decision.text_fallback = orion::bre::feel::needs_text_path(decision.expression_text);
    BOOST_REQUIRE(decision.expression_ast);
    BOOST_REQUIRE(!decision.text_fallback);

    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> no_bkms;
    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    try
    {
        static_cast<void>(decision.evaluate(json::object(), no_bkms, context));
        BOOST_FAIL("Expected the undefined name to fail");
    }
    catch (const std::runtime_error& e)
    {
        BOOST_CHECK_LT(std::string_view(e.what()).size(), message_limit);
        BOOST_CHECK(std::string_view(e.what()).starts_with(failure_prefix));
    }
}

BOOST_AUTO_TEST_CASE(needs_bkm_text_path_flags_leading_non_builtin_calls)
{
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("a + b"));
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("count(xs)"));
    // Only the first call decides: the text path re-runs a leading built-in through the same evaluator
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("missing_name + count(xs)"));
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("sum(xs) + double_it(1)"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("double_it(21)"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("double_it(21) + missing_name"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("1 + double_it(21)"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("xs[a > 1]")); // text-handled forms stay flagged
}

BOOST_AUTO_TEST_CASE(needs_bkm_text_path_handles_long_argument_lists)
{
    // The scan runs for every literal decision at model load: a long stretch without ')' after a call
    // must neither recurse per character (stack overflow) nor change the answer
    std::string list = "[1";
    for (int i = 0; i < 20000; ++i) list += ", 1"; // ~60 KB: overflowed the stack before the fix
    list += "]";
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("sum(" + list + ")"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("double_it(" + list + ")"));
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("count(" + list + " + 1")); // never closed: not a call
}

BOOST_AUTO_TEST_CASE(needs_bkm_text_path_scan_matches_legacy_call_syntax)
{
    // Whitespace around the name, the parenthesis and the arguments, and a call after other text
    BOOST_CHECK(orion::bre::needs_bkm_text_path("double_it ( 21 )"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("double_it(   )"));
    BOOST_CHECK(orion::bre::needs_bkm_text_path("x + double_it(\n 21\n)"));
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("sum (\t1, 2 ) + double_it"));
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("(1 + 2) * 3")); // parentheses without a name
    BOOST_CHECK(!orion::bre::needs_bkm_text_path("double_it(21")); // no closing parenthesis
}

BOOST_AUTO_TEST_CASE(unbalanced_calls_are_scanned_in_reasonable_time)
{
    // Every '(' of an unclosed chain used to scan to the end of the text (11 s for 10 KB in a Debug build)
    std::string unbalanced;
    for (int i = 0; i < 20000; ++i) unbalanced += "f(";
    const auto start = std::chrono::steady_clock::now();
    BOOST_CHECK(!orion::bre::needs_bkm_text_path(unbalanced));
    BOOST_CHECK(orion::bre::needs_bkm_text_path(unbalanced + "double_it(1)"));
    BOOST_CHECK_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
}

BOOST_AUTO_TEST_CASE(literal_decision_keeps_legacy_result_for_bkm_call_with_unresolved_remainder)
{
    orion::bre::BusinessKnowledgeModel bkm;
    bkm.name = "double_it";
    bkm.parameters = {"x"};
    bkm.expression_text = "x * 2";
    bkm.expression_ast = Evaluator::compile(bkm.expression_text);
    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> bkms{{bkm.name, &bkm}};
    const auto equal_copy = bkms; // the engine passes an equal but separately built map
    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> empty_map;

    orion::bre::LiteralDecision decision;
    decision.name = "doubled";
    decision.expression_text = "double_it(21) + missing_name";
    decision.expression_ast = Evaluator::compile(decision.expression_text);
    decision.text_fallback = orion::bre::needs_bkm_text_path(decision.expression_text);
    BOOST_REQUIRE(decision.expression_ast);
    BOOST_REQUIRE(decision.text_fallback);

    // The AST fails on the unresolved name; the text path answers with the BKM result, as it always did
    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    for (const auto* context_map : {&bkms, &equal_copy, &empty_map, static_cast<const decltype(bkms)*>(nullptr)})
    {
        context.bkm_map = context_map;
        BOOST_CHECK_EQUAL(decision.evaluate(json::object(), bkms, context).get<double>(), 42.0);
    }
}

BOOST_AUTO_TEST_CASE(literal_decision_does_not_retry_failing_leading_builtin_with_bkms_available)
{
    orion::bre::BusinessKnowledgeModel bkm;
    bkm.name = "double_it";
    bkm.parameters = {"x"};
    bkm.expression_text = "x * 2";
    bkm.expression_ast = Evaluator::compile(bkm.expression_text);
    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> bkms{{bkm.name, &bkm}};

    orion::bre::LiteralDecision decision;
    decision.name = "broken";
    decision.expression_text = "missing_name + count(xs)";
    decision.expression_ast = Evaluator::compile(decision.expression_text);
    decision.text_fallback = orion::bre::needs_bkm_text_path(decision.expression_text);
    BOOST_REQUIRE(decision.expression_ast);
    BOOST_REQUIRE(!decision.text_fallback);

    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    context.bkm_map = &bkms;
    try
    {
        static_cast<void>(decision.evaluate(json{{"xs", {1, 2}}}, bkms, context));
        BOOST_FAIL("Expected the undefined name to fail");
    }
    catch (const std::runtime_error& e)
    {
        BOOST_CHECK(std::string_view(e.what()).starts_with(failure_prefix));
        BOOST_CHECK(std::string_view(e.what()).contains("missing_name"));
    }
}

BOOST_AUTO_TEST_CASE(literal_decision_evaluates_text_handled_forms_on_the_text)
{
    orion::bre::LiteralDecision decision;
    decision.name = "picked";
    decision.expression_text = "xs[a > 1]";
    decision.expression_ast = Evaluator::compile(decision.expression_text); // nullptr: evaluated on the text
    decision.text_fallback = orion::bre::needs_bkm_text_path(decision.expression_text);
    BOOST_REQUIRE(!decision.expression_ast);
    BOOST_CHECK(decision.text_fallback);

    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> no_bkms;
    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    const json input = {{"xs", {{{"a", 1}}, {{"a", 2}}}}};
    BOOST_CHECK(decision.evaluate(input, no_bkms, context) == json::parse(R"([{"a": 2}])"));
}

BOOST_AUTO_TEST_CASE(text_pre_pass_failure_reports_bounded_message)
{
    // The unknown function is raised while the trailing selector is applied, before the expression is parsed
    const std::string expression = "xs[" + std::string(5000, 'f') + "()]";
    try
    {
        static_cast<void>(Evaluator::evaluate(expression, json{{"xs", {1, 2}}},
                                              orion::bre::feel::test::get_test_eval_ctx()));
        BOOST_FAIL("Expected the unknown function to fail");
    }
    catch (const std::runtime_error& e)
    {
        BOOST_CHECK_LT(std::string_view(e.what()).size(), message_limit);
        BOOST_CHECK(std::string_view(e.what()).starts_with(failure_prefix));
        BOOST_CHECK(std::string_view(e.what()).contains("Unknown function: fff"));
    }
}

BOOST_AUTO_TEST_CASE(unresolved_names_are_cut_where_the_error_is_raised)
{
    const orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();
    for (const std::string& expression : {std::string(5000, 'a'), std::string(5000, 'f') + "()"})
    {
        const auto ast = Evaluator::compile(expression);
        BOOST_REQUIRE(ast);
        try
        {
            static_cast<void>(ast->evaluate(json::object(), context));
            BOOST_FAIL("Expected the unresolved name to fail");
        }
        catch (const std::runtime_error& e)
        {
            BOOST_CHECK_LT(std::string_view(e.what()).size(), 300u);
        }
    }
}

BOOST_AUTO_TEST_CASE(truncate_utf8_does_not_split_characters)
{
    using orion::bre::feel::truncate_utf8;
    BOOST_CHECK_EQUAL(truncate_utf8("abc", 3), "abc");
    BOOST_CHECK_EQUAL(truncate_utf8("abcd", 2), "ab");
    BOOST_CHECK_EQUAL(truncate_utf8("a\xC3\xA9", 2), "a"); // the limit falls inside the two-byte character
    BOOST_CHECK_EQUAL(truncate_utf8("a\xC3\xA9", 3), "a\xC3\xA9");
}

BOOST_AUTO_TEST_CASE(literal_decision_skips_text_retry_only_when_flag_is_false)
{
    // AST and text deliberately differ: a retry on the text would answer 2, the AST fails on the name
    orion::bre::LiteralDecision decision;
    decision.name = "diverging";
    decision.expression_text = "1 + 1";
    decision.expression_ast = Evaluator::compile("missing_name + 1");
    BOOST_REQUIRE(decision.expression_ast);

    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> no_bkms;
    orion::bre::EvaluationContext context = orion::bre::feel::test::get_test_eval_ctx();

    decision.text_fallback = false;
    BOOST_CHECK_THROW(static_cast<void>(decision.evaluate(json::object(), no_bkms, context)), std::runtime_error);

    decision.text_fallback = true;
    BOOST_CHECK_EQUAL(decision.evaluate(json::object(), no_bkms, context).get<int>(), 2);
}

BOOST_AUTO_TEST_CASE(engine_loads_and_evaluates_decision_with_long_list_literal)
{
    // Loading scans every literal decision for a leading BKM call; a 15 KB argument list overflowed the stack
    std::string list = "[1";
    for (int i = 0; i < 5000; ++i) list += ", 1";
    list += "]";
    const std::string dmn =
        R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="long-list">)"
        R"(<decision id="d_sum" name="total"><variable name="total"/><literalExpression><text>sum()" + list +
        R"()</text></literalExpression></decision></definitions>)";
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn).has_value());
    BOOST_CHECK_EQUAL(engine.evaluate(json::object()).at("total").get<int>(), 5001);
}

BOOST_AUTO_TEST_CASE(engine_returns_null_for_failing_decision_and_keeps_others)
{
    constexpr std::string_view dmn = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="failure-path">
  <decision id="d_broken" name="broken"><variable name="broken"/><literalExpression><text>missing_name + 1</text></literalExpression></decision>
  <decision id="d_fine" name="fine"><variable name="fine"/><literalExpression><text>1 + 1</text></literalExpression></decision>
</definitions>)";
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn).has_value());
    json result;
    BOOST_REQUIRE_NO_THROW(result = engine.evaluate(json::object()));
    BOOST_CHECK(result.at("broken").is_null());
    BOOST_CHECK_EQUAL(result.at("fine").get<int>(), 2);
}

BOOST_AUTO_TEST_SUITE_END()
