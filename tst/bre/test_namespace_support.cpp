#include <boost/test/unit_test.hpp>
#include <orion/api/engine.hpp>
#include <orion/bre/bkm_manager.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <orion/bre/dmn_parser.hpp>
#include <orion/bre/feel/regex_cache.hpp>

BOOST_AUTO_TEST_SUITE(namespace_support_tests)

BOOST_AUTO_TEST_CASE(test_dmn_namespace_parsing)
{
    // Test DMN with namespace declaration
    const std::string dmn_with_namespace = R"(
<?xml version="1.0" encoding="UTF-8"?>
<definitions xmlns="http://www.omg.org/spec/DMN/20151101" 
             namespace="http://example.com/dmn"
             name="Test Model" 
             id="test">
  <decision id="decision1" name="TestDecision">
    <literalExpression>
      <text>42</text>
    </literalExpression>
  </decision>
</definitions>
    )";

    // Test DMN without namespace declaration
    const std::string dmn_without_namespace = R"(
<?xml version="1.0" encoding="UTF-8"?>
<definitions xmlns="http://www.omg.org/spec/DMN/20151101" 
             name="Test Model" 
             id="test">
  <decision id="decision1" name="TestDecision">
    <literalExpression>
      <text>42</text>
    </literalExpression>
  </decision>
</definitions>
    )";

    // Test parser directly
    orion::bre::DmnParser parser;
    
    // Test with namespace
    auto model_with_ns = parser.parse(dmn_with_namespace);
    BOOST_CHECK_EQUAL(model_with_ns.namespace_uri, "http://example.com/dmn");
    BOOST_CHECK_EQUAL(model_with_ns.decisions.size(), 1);
    
    // Test without namespace
    auto model_without_ns = parser.parse(dmn_without_namespace);
    BOOST_CHECK(model_without_ns.namespace_uri.empty());
    BOOST_CHECK_EQUAL(model_without_ns.decisions.size(), 1);
}

BOOST_AUTO_TEST_CASE(test_engine_namespace_api)
{
    const std::string dmn_xml = R"(
<?xml version="1.0" encoding="UTF-8"?>
<definitions xmlns="http://www.omg.org/spec/DMN/20151101" 
             namespace="http://test.example/namespace"
             name="Engine Test" 
             id="engine_test">
  <decision id="decision1" name="SimpleDecision">
    <literalExpression>
      <text>100</text>
    </literalExpression>
  </decision>
</definitions>
    )";

    orion::api::BusinessRulesEngine engine;
    
    // Initially no namespace
    BOOST_CHECK(engine.get_namespace().empty());
    
    // Load model with namespace
    auto result = engine.load_dmn_model(dmn_xml);
    BOOST_CHECK(result.has_value());
    
    // Check namespace is stored
    BOOST_CHECK_EQUAL(engine.get_namespace(), "http://test.example/namespace");
    
    // Verify engine still works normally
    auto evaluation_result = engine.evaluate(nlohmann::json::object());
    BOOST_CHECK(!evaluation_result.empty());
    
    // Clear should reset namespace
    engine.clear();
    BOOST_CHECK(engine.get_namespace().empty());
}

BOOST_AUTO_TEST_CASE(test_prefixed_namespace_integration)
{
    // Test with minimal DMN that has namespace - just enough to test functionality
  const std::string prefixed_dmn = R"(<?xml version="1.0" encoding="UTF-8"?>
<dmn:definitions xmlns:dmn="http://www.omg.org/spec/DMN/20180521/MODEL/" namespace="http://example.com/dmn">
  <dmn:decision id="test_decision" name="TestDecision">
    <dmn:decisionTable hitPolicy="FIRST">
      <dmn:input><dmn:inputExpression><dmn:text>input1</dmn:text></dmn:inputExpression></dmn:input>
      <dmn:output/>
      <dmn:rule>
        <dmn:inputEntry><dmn:text>"test"</dmn:text></dmn:inputEntry>
        <dmn:outputEntry><dmn:text>42</dmn:text></dmn:outputEntry>
      </dmn:rule>
    </dmn:decisionTable>
  </dmn:decision>
</dmn:definitions>)";

    orion::api::BusinessRulesEngine engine;
    
    // Load the DMN with namespace
    auto result = engine.load_dmn_model(prefixed_dmn);
    if (!result.has_value()) {
        BOOST_TEST_MESSAGE("Load failed with error: " << result.error());
    }
    BOOST_CHECK(result.has_value());
    
    // Verify namespace extraction
    BOOST_CHECK_EQUAL(engine.get_namespace(), "http://example.com/dmn");
    
    // Verify engine still works for evaluation
    const std::string test_data = R"({"input1": "test"})";
    auto evaluation_result = engine.evaluate(nlohmann::json::parse(test_data));
    BOOST_CHECK(!evaluation_result.empty());
}

BOOST_AUTO_TEST_CASE(test_prefixed_business_knowledge_model)
{
    const std::string dmn_xml = R"(<dmn:definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <dmn:businessKnowledgeModel name="increment">
    <dmn:encapsulatedLogic>
      <dmn:formalParameter name="value"/>
      <dmn:literalExpression><dmn:text>value + 1</dmn:text></dmn:literalExpression>
    </dmn:encapsulatedLogic>
  </dmn:businessKnowledgeModel>
  <dmn:decision name="result"><dmn:literalExpression><dmn:text>increment(41)</dmn:text></dmn:literalExpression></dmn:decision>
</dmn:definitions>)";

    const auto [name, parameters, expression] = orion::bre::parse_dmn_business_knowledge_model(dmn_xml, "increment");
    BOOST_CHECK_EQUAL(name, "increment");
    BOOST_REQUIRE_EQUAL(parameters.size(), 1);
    BOOST_CHECK_EQUAL(parameters.front(), "value");
    BOOST_CHECK_EQUAL(expression, "value + 1");

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_dmn_11_default_namespace)
{
    const std::string dmn_xml = R"(<definitions xmlns="http://www.omg.org/spec/DMN/20151101/dmn.xsd" namespace="test">
  <businessKnowledgeModel name="increment"><encapsulatedLogic><formalParameter name="value"/>
    <literalExpression><text>value + 1</text></literalExpression>
  </encapsulatedLogic></businessKnowledgeModel>
  <decision name="result"><literalExpression><text>increment(41)</text></literalExpression></decision>
</definitions>)";

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_dmn_11_prefixed_namespace)
{
    const std::string dmn_xml = R"(<dmn:definitions xmlns:dmn="http://www.omg.org/spec/DMN/20151101/dmn.xsd" namespace="test">
  <dmn:decision name="result"><dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression></dmn:decision>
</dmn:definitions>)";

    const auto [name, expression] = orion::bre::parse_dmn_literal_decision(dmn_xml);
    BOOST_CHECK_EQUAL(name, "result");
    BOOST_CHECK_EQUAL(expression, "42");
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

constexpr std::string_view mixed_prefix_bkm_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:other="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <dmn:itemDefinition name="numbers" isCollection="true"><dmn:typeRef>number</dmn:typeRef></dmn:itemDefinition>
  <businessKnowledgeModel name="first"><encapsulatedLogic><literalExpression><text>1</text></literalExpression></encapsulatedLogic></businessKnowledgeModel>
  <dmn:businessKnowledgeModel name="combined"><dmn:encapsulatedLogic>
    <formalParameter name="a"/><dmn:formalParameter name="b"/><formalParameter name="c"/>
    <dmn:literalExpression><dmn:text>a + b + c</dmn:text></dmn:literalExpression>
  </dmn:encapsulatedLogic></dmn:businessKnowledgeModel>
  <other:businessKnowledgeModel name="values"><other:encapsulatedLogic><other:literalExpression typeRef="numbers"><other:text>[1, 2]</other:text></other:literalExpression></other:encapsulatedLogic></other:businessKnowledgeModel>
  <dmn:businessKnowledgeModel name="lookup"><dmn:encapsulatedLogic>
    <dmn:formalParameter name="value"/><dmn:decisionTable hitPolicy="FIRST">
      <dmn:input><dmn:inputExpression><dmn:text>value</dmn:text></dmn:inputExpression></dmn:input><dmn:output/>
      <dmn:rule><dmn:inputEntry><dmn:text>1</dmn:text></dmn:inputEntry><dmn:outputEntry><dmn:text>10</dmn:text></dmn:outputEntry></dmn:rule>
    </dmn:decisionTable></dmn:encapsulatedLogic></dmn:businessKnowledgeModel>
  <dmn:businessKnowledgeModel name="boxed"><dmn:encapsulatedLogic><dmn:formalParameter name="value"/><dmn:context>
    <dmn:contextEntry><dmn:variable name="double"/><dmn:literalExpression><dmn:text>value * 2</dmn:text></dmn:literalExpression></dmn:contextEntry>
    <dmn:contextEntry><dmn:literalExpression><dmn:text>double</dmn:text></dmn:literalExpression></dmn:contextEntry>
  </dmn:context></dmn:encapsulatedLogic></dmn:businessKnowledgeModel>
  <dmn:decision name="result"><dmn:literalExpression><dmn:text>first() + lookup(1) + boxed(2) + count(values()) + combined(1, 2, 3)</dmn:text></dmn:literalExpression></dmn:decision>
</definitions>)";

BOOST_AUTO_TEST_CASE(test_mixed_prefix_bkm_parameter_order)
{
    const auto [name, parameters, expression] = orion::bre::parse_dmn_business_knowledge_model(mixed_prefix_bkm_xml, "combined");
    BOOST_CHECK_EQUAL(name, "combined");
    BOOST_CHECK_EQUAL(expression, "a + b + c");
    BOOST_REQUIRE_EQUAL(parameters.size(), 3);
    BOOST_CHECK_EQUAL(parameters[0], "a");
    BOOST_CHECK_EQUAL(parameters[1], "b");
    BOOST_CHECK_EQUAL(parameters[2], "c");
}

BOOST_AUTO_TEST_CASE(test_mixed_prefix_bkm_result_metadata)
{
    std::string error;
    auto bkm = orion::bre::parse_business_knowledge_model(mixed_prefix_bkm_xml, "values", error);
    BOOST_REQUIRE_MESSAGE(bkm != nullptr, error);
    BOOST_CHECK_EQUAL(bkm->result_type_ref, "numbers");
    BOOST_CHECK_EQUAL(bkm->result_element_type_ref, "number");
    BOOST_CHECK(bkm->result_is_collection);
}

BOOST_AUTO_TEST_CASE(test_mixed_prefix_bkm_evaluation)
{
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(mixed_prefix_bkm_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 23);
}

BOOST_AUTO_TEST_CASE(test_mixed_prefix_decisions_and_relations)
{
    const std::string dmn_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <decision name="first"><literalExpression><text>1</text></literalExpression></decision>
  <dmn:decision name="second"><dmn:relation>
    <column name="a"/><dmn:column name="b"/>
    <row><literalExpression><text>1</text></literalExpression><dmn:literalExpression><dmn:text>2</dmn:text></dmn:literalExpression></row>
    <dmn:row><dmn:literalExpression><dmn:text>3</dmn:text></dmn:literalExpression><literalExpression><text>4</text></literalExpression></dmn:row>
  </dmn:relation></dmn:decision>
  <decision name="third"><decisionTable hitPolicy="FIRST">
    <input><inputExpression><text>x</text></inputExpression></input><dmn:input><dmn:inputExpression><dmn:text>y</dmn:text></dmn:inputExpression></dmn:input>
    <output/><rule><inputEntry><text>1</text></inputEntry><dmn:inputEntry><dmn:text>2</dmn:text></dmn:inputEntry><outputEntry><text>3</text></outputEntry></rule>
  </decisionTable></decision>
</definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 3);
    BOOST_CHECK_EQUAL(model.decisions[0].name, "first");
    BOOST_CHECK_EQUAL(model.decisions[1].expression, "[{a: 1, b: 2}, {a: 3, b: 4}]");
    BOOST_REQUIRE(model.decisions[2].decisionTable.has_value());
    const auto& table = *model.decisions[2].decisionTable;
    BOOST_REQUIRE_EQUAL(table.inputs.size(), 2);
    BOOST_CHECK_EQUAL(table.inputs[0].inputExpression, "x");
    BOOST_CHECK_EQUAL(table.inputs[1].inputExpression, "y");
    BOOST_REQUIRE_EQUAL(table.rules.size(), 1);
    BOOST_REQUIRE_EQUAL(table.rules[0].inputEntries.size(), 2);
    BOOST_CHECK_EQUAL(table.rules[0].inputEntries[0], "1");
    BOOST_CHECK_EQUAL(table.rules[0].inputEntries[1], "2");
}

BOOST_AUTO_TEST_CASE(test_namespace_less_model_rejects_mixed_versions)
{
    const std::string dmn_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/">
  <businessKnowledgeModel name="function"><encapsulatedLogic><dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression></encapsulatedLogic></businessKnowledgeModel>
  <decision name="result"><old:literalExpression><old:text>12</old:text></old:literalExpression>
    <dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression></decision>
</definitions>)";

    orion::bre::DmnParser parser;
    BOOST_CHECK_THROW(static_cast<void>(parser.parse(dmn_xml)), std::runtime_error);
    BOOST_CHECK_THROW(static_cast<void>(orion::bre::parse_dmn_literal_decision(dmn_xml)), std::runtime_error);
    BOOST_CHECK_THROW(static_cast<void>(orion::bre::parse_dmn_business_knowledge_model(dmn_xml, "function")), std::runtime_error);

    std::string error;
    BOOST_CHECK(orion::bre::parse_all_business_knowledge_models(dmn_xml, error).empty());
    BOOST_CHECK_NE(error.find("multiple model namespaces"), std::string::npos);
    orion::api::BusinessRulesEngine engine;
    const auto result = engine.load_dmn_model(dmn_xml);
    BOOST_REQUIRE(!result.has_value());
    BOOST_CHECK_NE(result.error().find("multiple model namespaces"), std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_namespace_less_table_rejects_mixed_versions)
{
    const std::string dmn_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/">
  <decision name="result"><decisionTable><old:input/><dmn:input/></decisionTable></decision>
</definitions>)";
    BOOST_CHECK_EXCEPTION(static_cast<void>(orion::bre::parse_dmn_decision_table(dmn_xml)), std::runtime_error,
        [](const std::runtime_error& error) {
            return std::string_view(error.what()).find("multiple model namespaces") != std::string_view::npos;
        });
}

BOOST_AUTO_TEST_CASE(test_namespace_less_model_rejects_rebound_prefix)
{
    const std::string dmn_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/">
  <dmn:decision name="result">
    <dmn:literalExpression xmlns:dmn="http://www.omg.org/spec/DMN/20180521/MODEL/"><dmn:text>12</dmn:text></dmn:literalExpression>
    <dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression>
  </dmn:decision>
</definitions>)";

    orion::api::BusinessRulesEngine engine;
    const auto result = engine.load_dmn_model(dmn_xml);
    BOOST_REQUIRE(!result.has_value());
    BOOST_CHECK_NE(result.error().find("multiple model namespaces"), std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_namespace_less_model_ignores_unused_and_extension_namespaces)
{
    const std::string dmn_xml = R"(<definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:alias="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/" xmlns:ext="urn:extension">
  <extensionElements><old:literalExpression><old:text>0</old:text></old:literalExpression></extensionElements>
  <ext:payload><old:decision name="ignored"/></ext:payload>
  <dmn:decision name="result"><literalExpression><alias:text>42</alias:text></literalExpression></dmn:decision>
</definitions>)";

    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_foreign_namespaces_do_not_override_decisions)
{
    const std::string dmn_xml = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:alias="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/" xmlns:ext="urn:extension">
  <ext:decision name="foreign"><ext:literalExpression><ext:text>0</ext:text></ext:literalExpression></ext:decision>
  <old:decision name="old"><old:literalExpression><old:text>0</old:text></old:literalExpression></old:decision>
  <dmn:decision xmlns:dmn="urn:extension" name="rebound"><dmn:literalExpression><dmn:text>0</dmn:text></dmn:literalExpression></dmn:decision>
  <alias:decision name="result">
    <ext:literalExpression><ext:text>1</ext:text></ext:literalExpression>
    <literalExpression xmlns="urn:extension"><text>2</text></literalExpression>
    <old:literalExpression><old:text>12</old:text></old:literalExpression>
    <alias:literalExpression><ext:text>3</ext:text><old:text>4</old:text><alias:text>42</alias:text></alias:literalExpression>
  </alias:decision>
</definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 1);
    BOOST_CHECK_EQUAL(model.decisions[0].name, "result");
    BOOST_CHECK_EQUAL(model.decisions[0].expression, "42");
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_empty_namespace_does_not_override_default_namespace)
{
    const std::string dmn_xml = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <decision xmlns="" name="ignored"><literalExpression><text>0</text></literalExpression></decision>
  <decision name="result">
    <literalExpression xmlns=""><text>12</text></literalExpression>
    <literalExpression><text xmlns="">13</text><text>42</text></literalExpression>
  </decision>
</definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 1);
    BOOST_CHECK_EQUAL(model.decisions[0].name, "result");
    BOOST_CHECK_EQUAL(model.decisions[0].expression, "42");
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_empty_namespace_does_not_override_prefixed_namespace)
{
    const std::string dmn_xml = R"(<dmn:definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="test">
  <decision name="ignored"><literalExpression><text>0</text></literalExpression></decision>
  <dmn:decision name="result"><literalExpression><text>12</text></literalExpression>
    <dmn:literalExpression><text>13</text><dmn:text>42</dmn:text></dmn:literalExpression>
  </dmn:decision>
</dmn:definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 1);
    BOOST_CHECK_EQUAL(model.decisions[0].name, "result");
    BOOST_CHECK_EQUAL(model.decisions[0].expression, "42");
}

BOOST_AUTO_TEST_CASE(test_foreign_namespaces_do_not_override_bkm_parts)
{
    const std::string dmn_xml = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/" xmlns:ext="urn:extension">
  <old:businessKnowledgeModel name="increment"><old:encapsulatedLogic><old:literalExpression><old:text>0</old:text></old:literalExpression></old:encapsulatedLogic></old:businessKnowledgeModel>
  <ext:businessKnowledgeModel name="increment"><ext:encapsulatedLogic><ext:literalExpression><ext:text>0</ext:text></ext:literalExpression></ext:encapsulatedLogic></ext:businessKnowledgeModel>
  <businessKnowledgeModel name="increment"><encapsulatedLogic>
    <ext:formalParameter name="wrong"/><old:formalParameter name="old"/><dmn:formalParameter name="value"/>
    <ext:literalExpression><ext:text>0</ext:text></ext:literalExpression>
    <old:literalExpression><old:text>0</old:text></old:literalExpression>
    <literalExpression><text>value + 1</text></literalExpression>
  </encapsulatedLogic></businessKnowledgeModel>
  <decision name="result"><literalExpression><text>increment(41)</text></literalExpression></decision>
</definitions>)";

    const auto [name, parameters, expression] = orion::bre::parse_dmn_business_knowledge_model(dmn_xml, "increment");
    BOOST_CHECK_EQUAL(name, "increment");
    BOOST_REQUIRE_EQUAL(parameters.size(), 1);
    BOOST_CHECK_EQUAL(parameters[0], "value");
    BOOST_CHECK_EQUAL(expression, "value + 1");
    orion::api::BusinessRulesEngine engine;
    BOOST_REQUIRE(engine.load_dmn_model(dmn_xml).has_value());
    BOOST_CHECK(engine.evaluate(nlohmann::json::object()).at("result") == 42);
}

BOOST_AUTO_TEST_CASE(test_cross_version_namespace_with_prefixed_root)
{
    const std::string dmn_xml = R"(<dmn:definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:alias="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:old="http://www.omg.org/spec/DMN/20180521/MODEL/" xmlns="urn:extension">
  <old:decision name="old"><old:literalExpression><old:text>12</old:text></old:literalExpression></old:decision>
  <alias:decision name="result"><old:literalExpression><old:text>12</old:text></old:literalExpression>
    <dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression>
  </alias:decision>
</dmn:definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 1);
    BOOST_CHECK_EQUAL(model.decisions[0].name, "result");
    BOOST_CHECK_EQUAL(model.decisions[0].expression, "42");
}

BOOST_AUTO_TEST_CASE(test_foreign_namespaces_in_item_definitions_and_contexts)
{
    const std::string dmn_xml = R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" xmlns:ext="urn:extension">
  <ext:itemDefinition name="ignored"><ext:typeRef>string</ext:typeRef></ext:itemDefinition>
  <itemDefinition name="numberType"><ext:typeRef>string</ext:typeRef><typeRef>number</typeRef></itemDefinition>
  <decision name="result"><context><contextEntry>
    <ext:variable name="wrong"/><variable name="value"/><ext:literalExpression><ext:text>0</ext:text></ext:literalExpression>
    <literalExpression><text>42</text></literalExpression>
  </contextEntry></context></decision>
</definitions>)";

    orion::bre::DmnParser parser;
    const auto model = parser.parse(dmn_xml);
    BOOST_CHECK_EQUAL(model.item_definitions.size(), 1);
    BOOST_CHECK_EQUAL(model.item_definitions.at("numberType").typeRef, "number");
    BOOST_REQUIRE_EQUAL(model.decisions.size(), 1);
    BOOST_CHECK_EQUAL(model.decisions[0].expression, "{\"value\": 42}");
}

BOOST_AUTO_TEST_CASE(test_prefixed_legacy_decision_parsers)
{
    const std::string table_xml = R"(<dmn:definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/">
  <dmn:decision name="table"><dmn:decisionTable><dmn:input><dmn:inputExpression><dmn:text>x + 1</dmn:text></dmn:inputExpression></dmn:input>
    <dmn:output/><dmn:rule><dmn:inputEntry><dmn:text>2</dmn:text></dmn:inputEntry><dmn:outputEntry><dmn:text>42</dmn:text></dmn:outputEntry></dmn:rule>
  </dmn:decisionTable></dmn:decision></dmn:definitions>)";
    const auto table = orion::bre::parse_dmn_decision_table(table_xml);
    BOOST_REQUIRE_EQUAL(table.inputs.size(), 1);
    BOOST_REQUIRE_EQUAL(table.rules.size(), 1);
    BOOST_REQUIRE_EQUAL(table.rules[0].outputEntries.size(), 1);
    BOOST_CHECK_EQUAL(table.inputs[0].inputExpression, "x + 1");
    BOOST_CHECK_EQUAL(table.rules[0].outputEntries[0], "42");
    orion::bre::feel::RegexCache cache;
    orion::bre::EvaluationContext context(cache);
    BOOST_CHECK(table.evaluate({{"x", 1}}, context) == 42);

    const std::string literal_xml = R"(<dmn:definitions xmlns:dmn="https://www.omg.org/spec/DMN/20230324/MODEL/"><dmn:decision name="literal"><dmn:literalExpression><dmn:text>42</dmn:text></dmn:literalExpression></dmn:decision></dmn:definitions>)";
    const auto [name, expression] = orion::bre::parse_dmn_literal_decision(literal_xml);
    BOOST_CHECK_EQUAL(name, "literal");
    BOOST_CHECK_EQUAL(expression, "42");
}

BOOST_AUTO_TEST_SUITE_END()