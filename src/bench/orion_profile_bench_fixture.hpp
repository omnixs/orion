/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 */

#pragma once

#include <nlohmann/json.hpp>
#include <cstddef>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace orion::bench
{
inline std::string read_boxed_context_filter_dmn()
{
    std::ifstream file(ORION_SOURCE_DIR "/tst/data/boxed_context_filter_chain.dmn", std::ios::binary);
    if (!file) throw std::runtime_error("Unable to open tst/data/boxed_context_filter_chain.dmn");
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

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

inline constexpr char k_decision_table_function_entries_dmn[] = R"(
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
}