/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#include <boost/test/unit_test.hpp>
#include <orion/api/engine.hpp>
#include <orion/bre/dmn_parser.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include <nlohmann/json.hpp>
#include "feel/test_helpers.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace
{
using json = nlohmann::json;

std::string read_dmn_fixture()
{
    std::ifstream file("tst/data/boxed_context_filter_chain.dmn", std::ios::binary);
    if (!file) throw std::runtime_error("Unable to open boxed-context filter fixture");
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

json make_filter_input()
{
    return {{"xs", {{{"a", 1}, {"b", nullptr}}, {{"a", 2}, {"b", 3}}}}};
}

json make_input_with_missing_field()
{
    return {{"xs", {{{"a", 1}}, {{"a", 2}, {"b", 3}}}}};
}

void check_profile(const json& profile)
{
    BOOST_REQUIRE(profile.is_object());
    BOOST_CHECK(profile.at("selected") == json::array({2}));
    BOOST_CHECK_EQUAL(profile.at("selectedCount").get<int>(), 1);
    BOOST_CHECK_EQUAL(profile.at("selectedTotal").get<int>(), 2);
    BOOST_CHECK(profile.at("selectedAgain") == json::array({2}));
    BOOST_CHECK(profile.at("flag").get<bool>());
}

// The FEEL text the engine pre-parses into the literal decision's cached AST.
std::string profile_decision_expression()
{
    orion::bre::DmnParser parser;
    const auto model = parser.parse(read_dmn_fixture());
    const auto decision = std::ranges::find(model.decisions, std::string("profile"), &orion::bre::Decision::name);
    if (decision == model.decisions.end()) throw std::runtime_error("profile decision not found");
    return decision->expression;
}
}

BOOST_AUTO_TEST_SUITE(boxed_context_filter_tests)

BOOST_AUTO_TEST_CASE(boxed_context_filter_chain_evaluates_non_null)
{
    orion::api::BusinessRulesEngine engine;
    const auto loaded = engine.load_dmn_model(read_dmn_fixture());
    BOOST_REQUIRE(loaded.has_value());

    for (const json& input : {make_filter_input(), make_input_with_missing_field()})
    {
        const json result = engine.evaluate(input);
        BOOST_REQUIRE(result.contains("profile"));
        check_profile(result.at("profile"));
    }
}

BOOST_AUTO_TEST_CASE(cached_ast_evaluates_whole_boxed_context)
{
    const std::string expression = profile_decision_expression();
    orion::bre::feel::Lexer lexer;
    orion::bre::feel::Parser parser;
    const auto ast = parser.parse(lexer.tokenize(expression));

    for (const json& input : {make_filter_input(), make_input_with_missing_field()})
    {
        json profile;
        BOOST_REQUIRE_NO_THROW(profile = ast->evaluate(input, orion::bre::feel::test::get_test_eval_ctx()));
        check_profile(profile);
    }
}

BOOST_AUTO_TEST_SUITE_END()