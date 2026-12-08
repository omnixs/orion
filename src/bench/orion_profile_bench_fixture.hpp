/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#pragma once

#include "orion_bench_fixture_dmn.hpp"
#include <nlohmann/json.hpp>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace orion::bench
{
inline nlohmann::json make_boxed_context_filter_input()
{
    return {{"xs", {{{"a", 1}, {"b", nullptr}}, {{"a", 2}, {"b", 3}}}}};
}

inline void check_boxed_context_filter_result(const nlohmann::json& result)
{
    const auto profile = result.find("profile");
    if (profile == result.end() || !profile->is_object() || profile->value("selectedCount", 0) != 1)
    {
        throw std::runtime_error("Boxed-context filter benchmark model returned " + result.dump());
    }
}

inline constexpr std::string_view k_decision_table_function_entries_dmn = R"(
<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="profile-functions">
  <inputData id="i_elapsed" name="elapsed"><variable name="elapsed" typeRef="Any"/></inputData>
  <decision id="d_elapsed" name="elapsedResult">
    <informationRequirement><requiredInput href="#i_elapsed"/></informationRequirement>
    <decisionTable hitPolicy="FIRST">
      <input><inputExpression typeRef="Any"><text>elapsed</text></inputExpression></input>
      <output name="result" typeRef="string"/>
      <rule><inputEntry><text>&lt;= duration("PT31H")</text></inputEntry><outputEntry><text>"short"</text></outputEntry></rule>
      <rule><inputEntry><text>-</text></inputEntry><outputEntry><text>"long"</text></outputEntry></rule>
    </decisionTable>
  </decision>
</definitions>
)";

// Literal decisions calling BKMs (one nested): the per-evaluation and per-decision BKM lookup map cost.
inline constexpr std::string_view k_bkm_literal_decisions_dmn = R"(
<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="profile-bkm">
  <inputData id="i_base" name="baseValue"><variable name="baseValue" typeRef="number"/></inputData>
  <businessKnowledgeModel name="increment"><encapsulatedLogic><formalParameter name="value"/>
    <literalExpression><text>value + 1</text></literalExpression>
  </encapsulatedLogic></businessKnowledgeModel>
  <businessKnowledgeModel name="incrementTwice"><encapsulatedLogic><formalParameter name="value"/>
    <literalExpression><text>increment(increment(value))</text></literalExpression>
  </encapsulatedLogic></businessKnowledgeModel>
  <decision id="d_one" name="firstResult"><informationRequirement><requiredInput href="#i_base"/></informationRequirement>
    <literalExpression><text>increment(baseValue)</text></literalExpression></decision>
  <decision id="d_two" name="secondResult"><informationRequirement><requiredInput href="#i_base"/></informationRequirement>
    <literalExpression><text>incrementTwice(baseValue)</text></literalExpression></decision>
  <decision id="d_three" name="thirdResult"><informationRequirement><requiredInput href="#i_base"/></informationRequirement>
    <literalExpression><text>baseValue * 2</text></literalExpression></decision>
</definitions>
)";

// A boxed-context-shaped FEEL string with long names, close to the profiled 17.6 KB / 2,073-token expression.
inline std::string make_large_context_expression(std::size_t target_size = 17600)
{
    constexpr std::string_view entry_prefix = "computedEntryValueForSegment";
    constexpr std::string_view entry_body =
        ": if count(sourceItemCollectionForRequest[itemAmountValue > 1 and optionalAttributeValue != null]) > 0 "
        "then sum(for currentSourceItem in sourceItemCollectionForRequest[optionalAttributeValue != null] "
        "return currentSourceItem.itemAmountValue) else 0";
    std::string expression = "{";
    for (std::size_t index = 0; expression.size() < target_size; ++index)
    {
        if (index != 0) expression += ", ";
        expression += entry_prefix;
        expression += std::to_string(index);
        expression += entry_body;
    }
    expression += "}";
    return expression;
}

// A large boxed context (~17.6 KB of FEEL once folded into a string). The result entry either evaluates
// (`1`) or fails at runtime with an undefined name, so both variants share the same size and structure.
inline std::string make_large_boxed_context_dmn(bool failing, std::size_t target_size = 17600)
{
    constexpr std::string_view entry_body =
        "if count(sourceItemCollection[itemAmount &gt; 1 and optionalAttribute != null]) &gt; 0 "
        "then sum(for currentItem in sourceItemCollection[optionalAttribute != null] "
        "return currentItem.itemAmount) else 0";
    std::string dmn =
        R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="profile-large-context">)"
        R"(<inputData id="i_items" name="sourceItemCollection"><variable name="sourceItemCollection" typeRef="Any"/></inputData>)"
        R"(<decision id="d_large" name="largeContext"><variable name="largeContext" typeRef="Any"/>)"
        R"(<informationRequirement><requiredInput href="#i_items"/></informationRequirement><context>)";
    std::size_t expression_size = 0;
    for (std::size_t index = 0; expression_size < target_size; ++index)
    {
        const std::string name = "computedEntryValueForSegment" + std::to_string(index);
        dmn += "<contextEntry><variable name=\"" + name + "\"/><literalExpression><text>";
        dmn += entry_body;
        dmn += "</text></literalExpression></contextEntry>";
        expression_size += name.size() + entry_body.size() + 4;
    }
    dmn += "<contextEntry><literalExpression><text>";
    dmn += failing ? "missingNameInContext + 1" : "1";
    dmn += "</text></literalExpression></contextEntry></context></decision></definitions>";
    return dmn;
}

// The large context from make_large_context_expression() selected from with a trailing selector, a form the evaluator
// handles on the text (not as a cached AST). The selector calls an undefined function, so the failure is raised after
// the whole text is tokenized, parsed and evaluated: the cost of the text path that the cached-AST path avoids.
inline std::string make_large_text_handled_failing_dmn()
{
    std::string expression = make_large_context_expression() + ".computedEntryValueForSegment0[missingFunctionInSelector()]";
    std::string escaped;
    escaped.reserve(expression.size() + 256);
    for (const char character : expression)
    {
        if (character == '>') escaped += "&gt;";
        else escaped += character;
    }
    return R"(<definitions xmlns="https://www.omg.org/spec/DMN/20230324/MODEL/" namespace="profile-text-handled">)"
           R"(<decision id="d_text" name="textHandled"><variable name="textHandled" typeRef="Any"/>)"
           R"(<literalExpression><text>)" + escaped + "</text></literalExpression></decision></definitions>";
}

inline nlohmann::json make_large_boxed_context_input()
{
    return {{"sourceItemCollection", {{{"itemAmount", 1}, {"optionalAttribute", nullptr}},
                                      {{"itemAmount", 2}, {"optionalAttribute", 3}}}}};
}
}