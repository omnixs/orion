/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#include <boost/test/unit_test.hpp>
#include <orion/api/engine.hpp>
#include <orion/bre/bkm_manager.hpp>
#include <nlohmann/json.hpp>
#include <memory>
#include <string>

namespace
{
std::unique_ptr<orion::bre::BusinessKnowledgeModel> make_bkm(const std::string& name, const std::string& expression)
{
    auto bkm = std::make_unique<orion::bre::BusinessKnowledgeModel>();
    bkm->name = name;
    bkm->expression_text = expression;
    return bkm;
}
} // namespace

BOOST_AUTO_TEST_SUITE(bkm_manager_map)

BOOST_AUTO_TEST_CASE(map_tracks_add_replace_remove_and_clear)
{
    orion::bre::BKMManager manager;
    BOOST_CHECK(manager.bkm_map().empty());

    manager.add_bkm(make_bkm("first", "1"));
    manager.add_bkm(make_bkm("second", "2"));
    BOOST_REQUIRE_EQUAL(manager.bkm_map().size(), 2U);
    BOOST_CHECK(manager.bkm_map().at("first") == manager.get_bkm("first"));
    BOOST_CHECK(manager.bkm_map().at("second") == manager.get_bkm("second"));

    // Replacing a model must not leave the map pointing at the destroyed one.
    manager.add_bkm(make_bkm("first", "10"));
    BOOST_REQUIRE_EQUAL(manager.bkm_map().size(), 2U);
    BOOST_CHECK(manager.bkm_map().at("first") == manager.get_bkm("first"));
    BOOST_CHECK_EQUAL(manager.bkm_map().at("first")->expression_text, "10");

    BOOST_CHECK(manager.remove_bkm("first"));
    BOOST_CHECK(!manager.bkm_map().contains("first"));
    BOOST_CHECK(!manager.remove_bkm("first"));
    BOOST_CHECK_EQUAL(manager.bkm_map().size(), 1U);

    manager.clear();
    BOOST_CHECK(manager.bkm_map().empty());
}

BOOST_AUTO_TEST_CASE(map_survives_manager_move)
{
    orion::bre::BKMManager manager;
    manager.add_bkm(make_bkm("moved", "1"));
    const orion::bre::BusinessKnowledgeModel* const original = manager.get_bkm("moved");

    orion::bre::BKMManager target = std::move(manager);
    BOOST_REQUIRE_EQUAL(target.bkm_map().size(), 1U);
    BOOST_CHECK(target.bkm_map().at("moved") == original);
}

BOOST_AUTO_TEST_CASE(create_bkm_map_returns_equal_copy)
{
    orion::bre::BKMManager manager;
    manager.add_bkm(make_bkm("only", "1"));
    BOOST_CHECK(manager.create_bkm_map() == manager.bkm_map());
}

BOOST_AUTO_TEST_CASE(engine_reload_and_clear_use_current_models)
{
    const auto model = [](const char* increment) {
        return std::string(R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <businessKnowledgeModel name="step"><encapsulatedLogic><formalParameter name="value"/>
    <literalExpression><text>value + )") + increment + R"(</text></literalExpression>
  </encapsulatedLogic></businessKnowledgeModel>
  <decision name="result"><literalExpression><text>step(1)</text></literalExpression></decision>
</definitions>)";
    };

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(model("1")).has_value());
    BOOST_CHECK_EQUAL(engine.evaluate(nlohmann::json::object()).at("result"), 2);

    // A second load replaces the BKM of the same name; evaluation must use the new one.
    BOOST_REQUIRE(engine.load_dmn_model(model("10")).has_value());
    BOOST_CHECK_EQUAL(engine.evaluate(nlohmann::json::object()).at("result"), 11);

    BOOST_CHECK(engine.remove_business_knowledge_model("step"));
    BOOST_CHECK(engine.get_business_knowledge_model_names().empty());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result").is_null());
}

BOOST_AUTO_TEST_CASE(model_with_only_unsupported_bkm_logic_still_loads)
{
    // A BKM whose logic is not supported is skipped; it must not reject the decisions of the model.
    const std::string model = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <businessKnowledgeModel name="unsupported"><encapsulatedLogic/></businessKnowledgeModel>
  <decision name="result"><literalExpression><text>1 + 1</text></literalExpression></decision>
</definitions>)";

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(model).has_value());
    BOOST_CHECK(engine.get_business_knowledge_model_names().empty());
    BOOST_CHECK_EQUAL(engine.evaluate(nlohmann::json::object()).at("result"), 2);
}

BOOST_AUTO_TEST_CASE(decision_table_call_bounds_can_read_outer_inputs_in_a_bkm)
{
    const std::string model = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <businessKnowledgeModel name="threshold">
    <encapsulatedLogic><formalParameter name="value"/>
      <literalExpression><text>value + surcharge</text></literalExpression>
    </encapsulatedLogic>
  </businessKnowledgeModel>
  <decision name="result">
    <decisionTable hitPolicy="FIRST">
      <input><inputExpression typeRef="number"><text>candidate</text></inputExpression></input>
      <output name="result" typeRef="string"/>
      <rule><inputEntry><text>&lt;= threshold(1)</text></inputEntry><outputEntry><text>"matched"</text></outputEntry></rule>
      <rule><inputEntry><text>-</text></inputEntry><outputEntry><text>"not matched"</text></outputEntry></rule>
    </decisionTable>
  </decision>
</definitions>)";

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(model).has_value());
    BOOST_CHECK_EQUAL(engine.evaluate(nlohmann::json{{"candidate", 6}, {"surcharge", 5}}).at("result"), "matched");
}

BOOST_AUTO_TEST_SUITE_END()
