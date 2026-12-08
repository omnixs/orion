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

#include <orion/bre/dmn_parser.hpp>
#include <orion/api/logger.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <orion/bre/bkm_manager.hpp>
#include "orion/bre/contract_violation.hpp"
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include <orion/bre/feel/evaluator.hpp>
#include <orion/bre/type_validator.hpp>
#include <rapidxml/rapidxml.hpp>  // Use RapidXML instead of TinyXML2

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

using std::string;
using std::unique_ptr;
using std::make_unique;
using std::exception;
using std::vector;

namespace orion::bre
{
    // Import logger
    using orion::api::warn;

    /**
     * @brief Helper function to parse FEEL expression into AST during model load
     * 
     * Attempts to pre-compile FEEL expressions into AST for performance.
     * Returns nullptr if expression is a simple unary test or parsing fails.
     * 
     * @param expression FEEL expression string
     * @return Parsed AST or nullptr if not parseable/simple unary test
     */
    static unique_ptr<ASTNode> tryParseExpressionToAST(const string& expression)
    {
        // Skip AST for simple unary tests (handled by unary_test_matches)
        if (expression == "-" || expression.empty()) {
            return nullptr;
}
            
        // Skip if it looks like a simple comparison or range (unary_test_matches handles these)
        if (expression.find('?') != string::npos)
        {
            string generalized_expression = expression;
            size_t position = 0;
            while ((position = generalized_expression.find('?', position)) != string::npos)
            {
                generalized_expression.replace(position, 1, "__feel_implicit_value");
                position += 21;
            }
            feel::Lexer lexer;
            auto tokens = lexer.tokenize(generalized_expression);
            feel::Parser parser;
            return parser.parse(tokens);
        }

        if (expression.find(">=") != string::npos ||
            expression.find("<=") != string::npos ||
            expression.find("..") != string::npos ||
            expression.find('[') != string::npos ||
            expression.find('(') != string::npos) // Ranges and function calls
        {
            return nullptr; // Use unary_test_matches for these
        }
        
        // Try to parse as FEEL expression
        try
        {
            feel::Lexer lexer;
            auto tokens = lexer.tokenize(expression);
            
            feel::Parser parser;
            return parser.parse(tokens);
        }
        catch (const std::runtime_error&)
        {
            // Parsing failed - will use unary_test_matches fallback
            return nullptr;
        }
        catch (const std::invalid_argument&)
        {
            // Invalid expression - will use unary_test_matches fallback
            return nullptr;
        }
    }
    
    static HitPolicy parse_hit_policy(std::string_view hp, CollectAggregation& agg)
    {
    agg = CollectAggregation::NONE; // Default

    if (hp == "FIRST" || hp == "F") { return HitPolicy::FIRST; }
    if (hp == "UNIQUE" || hp == "U") { return HitPolicy::UNIQUE; }
    if (hp == "PRIORITY" || hp == "P") { return HitPolicy::PRIORITY; }
    if (hp == "ANY" || hp == "A") { return HitPolicy::ANY; }
    if (hp == "RULE_ORDER" || hp == "RULE ORDER" || hp == "R") { return HitPolicy::RULE_ORDER; }
    if (hp == "OUTPUT_ORDER" || hp == "OUTPUT ORDER" || hp == "O") { return HitPolicy::OUTPUT_ORDER; }      // Handle collect policies with aggregation
        if (hp == "COLLECT" || hp == "C")
        {
            agg = CollectAggregation::NONE;
            return HitPolicy::COLLECT;
        }
        if (hp == "C+")
        {
            agg = CollectAggregation::SUM;
            return HitPolicy::COLLECT;
        }
        if (hp == "C#")
        {
            agg = CollectAggregation::COUNT;
            return HitPolicy::COLLECT;
        }
        if (hp == "C<")
        {
            agg = CollectAggregation::MIN;
            return HitPolicy::COLLECT;
        }
        if (hp == "C>")
        {
            agg = CollectAggregation::MAX;
            return HitPolicy::COLLECT;
        }

        warn("Unknown hit policy '{}', defaulting to FIRST", hp);
        return HitPolicy::FIRST; // Default fallback
    }

    [[nodiscard]] static bool is_dmn_namespace(std::string_view uri)
    {
        if (uri == "http://www.omg.org/spec/DMN/20151101" ||
            uri == "http://www.omg.org/spec/DMN/20151101/dmn.xsd") return true;
        constexpr std::string_view http_prefix = "http://www.omg.org/spec/DMN/";
        constexpr std::string_view https_prefix = "https://www.omg.org/spec/DMN/";
        if (uri.starts_with(http_prefix)) uri.remove_prefix(http_prefix.size());
        else if (uri.starts_with(https_prefix)) uri.remove_prefix(https_prefix.size());
        else return false;
        if (uri.size() != 15 || !uri.ends_with("/MODEL/")) return false;
        return std::ranges::all_of(uri.substr(0, 8), [](char character) {
            return character >= '0' && character <= '9';
        });
    }

    [[nodiscard]] static std::optional<std::string_view> element_namespace(rapidxml::xml_node<>* node)
    {
        const std::string_view name(node->name(), node->name_size());
        const auto colon = name.find(':');
        const auto prefix = colon == std::string_view::npos ? std::string_view{} : name.substr(0, colon);
        for (auto* current = node; current != nullptr; current = current->parent())
        {
            for (auto* attribute = current->first_attribute(); attribute != nullptr; attribute = attribute->next_attribute())
            {
                const std::string_view attribute_name(attribute->name(), attribute->name_size());
                const bool matches = prefix.empty() ? attribute_name == "xmlns" :
                    attribute_name.starts_with("xmlns:") && attribute_name.substr(6) == prefix;
                if (matches)
                {
                    return std::string_view(attribute->value(), attribute->value_size());
                }
            }
        }
        if (prefix.empty()) return std::string_view{};
        return std::nullopt;
    }

    [[nodiscard]] static rapidxml::xml_node<>* model_root(rapidxml::xml_node<>* node)
    {
        while (node->parent() != nullptr && node->parent()->type() == rapidxml::node_element)
        {
            node = node->parent();
        }
        return node;
    }

    static bool validate_model_namespace_node(rapidxml::xml_node<>* node,
                                              std::optional<std::string_view>& model_uri)
    {
        if (node->type() != rapidxml::node_element) return false;
        const auto uri = element_namespace(node);
        if (!uri || (!uri->empty() && !is_dmn_namespace(*uri))) return false;
        if (!uri->empty())
        {
            if (model_uri && *model_uri != *uri)
            {
                throw std::runtime_error("DMN: multiple model namespaces in namespace-less definitions");
            }
            model_uri = *uri;
        }
        const std::string_view name(node->name(), node->name_size());
        const auto colon = name.find(':');
        const auto local_name = colon == std::string_view::npos ? name : name.substr(colon + 1);
        return local_name != "extensionElements";
    }

    static void validate_model_namespaces(rapidxml::xml_node<>* root)
    {
        const auto root_uri = element_namespace(root);
        if (!root_uri || !root_uri->empty()) return;

        std::optional<std::string_view> model_uri;
        auto* node = root->first_node();
        while (node != nullptr)
        {
            if (validate_model_namespace_node(node, model_uri) && node->first_node() != nullptr)
            {
                node = node->first_node();
                continue;
            }
            while (node != root && node->next_sibling() == nullptr) node = node->parent();
            node = node == root ? nullptr : node->next_sibling();
        }
    }

    [[nodiscard]] static bool is_dmn_element(rapidxml::xml_node<>* node)
    {
        if (node == nullptr || node->type() != rapidxml::node_element) return false;
        const auto uri = element_namespace(node);
        if (!uri) return false;
        if (!uri->empty() && !is_dmn_namespace(*uri)) return false;

        const auto model_uri = element_namespace(model_root(node));
        return model_uri && (model_uri->empty() || *uri == *model_uri);
    }

    [[nodiscard]] static std::string_view local_element_name(rapidxml::xml_node<>* node)
    {
        if (!is_dmn_element(node)) return {};
        const std::string_view name(node->name(), node->name_size());
        const auto colon = name.find(':');
        return (colon == std::string_view::npos) ? name : name.substr(colon + 1);
    }

    [[nodiscard]] static rapidxml::xml_node<>* next_named_node(rapidxml::xml_node<>* node, std::string_view name)
    {
        for (; node != nullptr; node = node->next_sibling())
        {
            if (node->type() != rapidxml::node_element) continue;
            const std::string_view qualified_name(node->name(), node->name_size());
            const auto colon = qualified_name.find(':');
            const auto local_name = colon == std::string_view::npos ? qualified_name : qualified_name.substr(colon + 1);
            if (local_name == name && is_dmn_element(node)) return node;
        }
        return nullptr;
    }

    [[nodiscard]] static rapidxml::xml_node<>* first_named_child(rapidxml::xml_node<>* parent, std::string_view name)
    {
        return parent == nullptr ? nullptr : next_named_node(parent->first_node(), name);
    }

    DecisionTable parse_dmn_decision_table(std::string_view xml)
    {
        rapidxml::xml_document<> doc;
        std::string buf(xml);
        doc.parse<0>(buf.data());

        auto* root = doc.first_node();
        if (root == nullptr) { throw std::runtime_error("DMN: empty document"); }
        validate_model_namespaces(root);

        rapidxml::xml_node<>* dec = nullptr;
        rapidxml::xml_node<>* table = nullptr;
        for (auto* n = root->first_node(); n != nullptr; n = n->next_sibling())
        {
            if (local_element_name(n) == "decision")
            {
                dec = n;
                break;
            }
        }
        if (dec != nullptr)
        {
            for (auto* n = dec->first_node(); n != nullptr; n = n->next_sibling())
            {
                if (local_element_name(n) == "decisionTable")
                {
                    table = n;
                    break;
                }
            }
        }
        if (table == nullptr) { throw std::runtime_error("DMN: decisionTable not found");
}

        DecisionTable dt{};
        if (auto* a = dec->first_attribute("id")) { dt.id = a->value();
}
        if (auto* a = dec->first_attribute("name")) { dt.name = a->value();
}
        if (auto* a = table->first_attribute("hitPolicy"))
        {
            dt.hitPolicy = parse_hit_policy(a->value(), dt.aggregation);
        }

        // Parse aggregation attribute separately (DMN XML format)
        if (auto* a = table->first_attribute("aggregation"))
        {
            std::string agg = a->value();
            if (agg == "SUM") { dt.aggregation = CollectAggregation::SUM;
            } else if (agg == "COUNT") { dt.aggregation = CollectAggregation::COUNT;
            } else if (agg == "MIN") { dt.aggregation = CollectAggregation::MIN;
            } else if (agg == "MAX") { dt.aggregation = CollectAggregation::MAX;
            } else { dt.aggregation = CollectAggregation::NONE;
}
        }

        for (auto* in = first_named_child(table, "input"); in != nullptr; in = next_named_node(in->next_sibling(), "input"))
        {
            InputClause ic{};
            auto* ie = first_named_child(in, "inputExpression");
            if (ie != nullptr)
            {
                if (auto* a = ie->first_attribute("typeRef")) { ic.typeRef = a->value();
}
                auto* txt = first_named_child(ie, "text");
                if ((txt != nullptr) && (txt->value() != nullptr))
                {
                    ic.label = txt->value();
                    ic.inputExpression = txt->value();
                    try
                    {
                        feel::Lexer lexer;
                        auto tokens = lexer.tokenize(ic.inputExpression);
                        feel::Parser parser;
                        ic.inputExpression_ast = parser.parse(tokens);
                    }
                    catch (...)
                    {
                        ic.inputExpression_ast = nullptr;
                    }
                }
            }
            dt.inputs.push_back(std::move(ic));
        }
        for (auto* on = first_named_child(table, "output"); on != nullptr; on = next_named_node(on->next_sibling(), "output"))
        {
            OutputClause oc{};
            if (auto* a = on->first_attribute("name")) { oc.label = a->value();
}
            if (auto* a = on->first_attribute("typeRef")) { oc.typeRef = a->value();
}

            // Parse output values (priorities for PRIORITY hit policy)
            if (auto* outputValuesNode = first_named_child(on, "outputValues"))
            {
                if (auto* textNode = first_named_child(outputValuesNode, "text"))
                {
                    if (textNode->value() != nullptr)
                    {
                        // Reuse parse_allowed_values from type_validator
                        oc.outputValues = parse_allowed_values(textNode->value());
                    }
                }
            }

            dt.outputs.push_back(std::move(oc));
        }
        for (auto* rn = first_named_child(table, "rule"); rn != nullptr; rn = next_named_node(rn->next_sibling(), "rule"))
        {
            Rule r{};
            for (auto* ien = first_named_child(rn, "inputEntry"); ien != nullptr; ien = next_named_node(ien->next_sibling(), "inputEntry"))
            {
                auto* txt = first_named_child(ien, "text");
                string entry_text = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "-";
                
                // Store original string
                r.inputEntries.emplace_back(entry_text);
                
                // Phase 3: Pre-parse as AST for performance (cache during model load)
                r.inputEntries_ast.push_back(tryParseExpressionToAST(entry_text));
                r.inputEntries_compiled.push_back(r.inputEntries_ast.back() ? std::nullopt : feel::CompiledUnaryTests::compile(entry_text));
            }

            // Handle multiple output entries for multi-output tables
            for (auto* oen = first_named_child(rn, "outputEntry"); oen != nullptr; oen = next_named_node(oen->next_sibling(), "outputEntry"))
            {
                auto* txt = first_named_child(oen, "text");
                string output_text = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "{}";
                
                // Store original string
                r.outputEntries.emplace_back(output_text);
                
                // Parse output entry as FEEL expression (for proper type evaluation)
                r.outputEntries_ast.push_back(tryParseExpressionToAST(output_text));
            }

            // Fallback for single output entry (backward compatibility)
            if (r.outputEntries.empty())
            {
                auto* oen = first_named_child(rn, "outputEntry");
                if (oen != nullptr)
                {
                    auto* txt = first_named_child(oen, "text");
                    r.outputEntry = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "{}";
                }
            }

            dt.rules.push_back(std::move(r));
        }

        return dt;
    }

    std::pair<std::string, std::string> parse_dmn_literal_decision(std::string_view xml)
    {
        rapidxml::xml_document<> doc;
        std::string buf(xml);
        doc.parse<0>(&buf[0]);
        auto* root = doc.first_node();
        if (root == nullptr) { throw std::runtime_error("DMN: empty document");
}
        validate_model_namespaces(root);
        for (auto* dec = first_named_child(root, "decision"); dec != nullptr; dec = next_named_node(dec->next_sibling(), "decision"))
        {
            std::string dname;
            if (const auto* a = dec->first_attribute("name")) { dname = a->value();
            } else if (auto* attribute = dec->first_attribute("id")) { dname = attribute->value();
}
            for (auto* child = dec->first_node(); child != nullptr; child = child->next_sibling())
            {
                if (local_element_name(child) == "literalExpression")
                {
                    if (auto* txt = first_named_child(child, "text"))
                    {
                        return {dname, (txt->value() != nullptr) ? std::string(txt->value()) : std::string()};
                    }
                }
            }
        }
        throw std::runtime_error("DMN: no literalExpression decision found");
    }

    // Parse Business Knowledge Model from DMN XML
    std::tuple<std::string, std::vector<std::string>, std::string> parse_dmn_business_knowledge_model(
        std::string_view xml, std::string_view bkm_name)
    {
        rapidxml::xml_document<> doc;
        std::string buf(xml);
        doc.parse<0>(&buf[0]);

        auto* root = doc.first_node();
        if (root == nullptr)
        {
            throw std::runtime_error("DMN: empty document");
        }
        validate_model_namespaces(root);

        for (auto* bkm = first_named_child(root, "businessKnowledgeModel"); bkm != nullptr;
             bkm = next_named_node(bkm->next_sibling(), "businessKnowledgeModel"))
        {
            std::string name;
            if (auto* a = bkm->first_attribute("name"))
            {
                name = a->value();
            }
            else if (auto* attribute = bkm->first_attribute("id"))
            {
                name = attribute->value();
            }

            if (bkm_name.empty() || name == bkm_name)
            {
                std::vector<std::string> parameters;
                std::string expression;

                // Find encapsulatedLogic
                auto* logic = first_named_child(bkm, "encapsulatedLogic");
                if (logic != nullptr)
                {
                    // Get formal parameters
                    for (auto* param = first_named_child(logic, "formalParameter"); param != nullptr;
                         param = next_named_node(param->next_sibling(), "formalParameter"))
                    {
                        if (auto* nameAttr = param->first_attribute("name"))
                        {
                            parameters.push_back(nameAttr->value());
                        }
                    }

                    // Get literal expression
                    auto* litExpr = first_named_child(logic, "literalExpression");
                    if (litExpr != nullptr)
                    {
                        auto* txt = first_named_child(litExpr, "text");
                        if ((txt != nullptr) && (txt->value() != nullptr))
                        {
                            expression = txt->value();
                        }
                    }
                }

                return {name, parameters, expression};
            }
        }

        throw std::runtime_error(std::string("DMN: businessKnowledgeModel '").append(bkm_name) + "' not found");
    }

    static std::tuple<std::string, std::string, bool> parse_bkm_result_metadata(
        std::string_view xml, std::string_view bkm_name)
    {
        rapidxml::xml_document<> doc;
        std::string buffer(xml);
        doc.parse<0>(&buffer[0]);
        auto* root = doc.first_node();
        if (root == nullptr) return {};

        std::string result_type_ref;
        for (auto* bkm = first_named_child(root, "businessKnowledgeModel"); bkm != nullptr;
             bkm = next_named_node(bkm->next_sibling(), "businessKnowledgeModel"))
        {
            auto* name = bkm->first_attribute("name");
            if (name == nullptr || name->value() != bkm_name) continue;
            auto* logic = first_named_child(bkm, "encapsulatedLogic");
            auto* expression = first_named_child(logic, "literalExpression");
            if (expression != nullptr && expression->first_attribute("typeRef") != nullptr)
            {
                result_type_ref = expression->first_attribute("typeRef")->value();
            }
            break;
        }

        std::string element_type_ref;
        bool is_collection = false;
        for (auto* item = first_named_child(root, "itemDefinition"); item != nullptr;
             item = next_named_node(item->next_sibling(), "itemDefinition"))
        {
            auto* name = item->first_attribute("name");
            if (name == nullptr || name->value() != result_type_ref) continue;
            auto* collection = item->first_attribute("isCollection");
            is_collection = collection != nullptr && std::string(collection->value()) == "true";
            auto* type = first_named_child(item, "typeRef");
            if (type != nullptr) element_type_ref = type->value();
            if (!is_collection && !element_type_ref.empty()) result_type_ref = element_type_ref;
            break;
        }
        return {result_type_ref, element_type_ref, is_collection};
    }

    // Helper to find XML node with or without namespace prefix
    static rapidxml::xml_node<>* find_node(rapidxml::xml_node<>* parent, const char*, const char* name_without_prefix)
    {
        return first_named_child(parent, name_without_prefix);
    }

    // Helper to render a context entry name as a quoted FEEL string key
    [[nodiscard]] static std::string quote_feel_key(std::string_view name)
    {
        std::string quoted;
        quoted.reserve(name.size() + 2);
        quoted.push_back('"');
        for (const char character : name)
        {
            if (character == '"' || character == '\\') quoted.push_back('\\');
            quoted.push_back(character);
        }
        quoted.push_back('"');
        return quoted;
    }

    [[nodiscard]] static std::string boxed_context_to_feel(rapidxml::xml_node<>* context_node);

    /**
     * @brief Convert a boxed expression element to equivalent FEEL text
     *
     * Supports literalExpression and (recursively) nested boxed contexts.
     *
     * @param expr_node XML node of the boxed expression
     * @return FEEL expression text, or empty string when the kind is unsupported
     */
    [[nodiscard]] static std::string boxed_expression_to_feel(rapidxml::xml_node<>* expr_node)
    {
        const std::string_view element_name = local_element_name(expr_node);

        if (element_name == "literalExpression")
        {
            auto* text = find_node(expr_node, "dmn:text", "text");
            if (text != nullptr && text->value() != nullptr && text->value()[0] != '\0')
            {
                return text->value();
            }
            return "null";
        }

        if (element_name == "context")
        {
            return boxed_context_to_feel(expr_node);
        }

        if (element_name == "list")
        {
            // DMN boxed list maps to FEEL list literal: [item1, item2, ...]
            std::string feel_list = "[";
            bool first = true;

            for (auto* item = expr_node->first_node(); item != nullptr; item = item->next_sibling())
            {
                if (!is_dmn_element(item)) continue;
                const std::string item_expr = boxed_expression_to_feel(item);
                if (item_expr.empty()) return {};
                if (!first) feel_list += ", ";
                first = false;
                feel_list += item_expr;
            }

            feel_list += "]";
            return feel_list;
        }

        return {};
    }

    /**
     * @brief Convert a boxed <context> element into an equivalent FEEL context literal
     *
     * DMN 1.5 §10.2.1.4: the meaning of a boxed context is
     * `{ "Name 1": Value 1, ..., "Name n": Value n }` when no result box is present.
     * When a result box (a contextEntry without a variable) is present, the meaning is
     * `{ "Name 1": Value 1, ..., "result": Result }.result`.
     *
     * @param context_node XML node of the boxed context
     * @return FEEL expression text, or empty string when the context cannot be converted
     */
    [[nodiscard]] static std::string boxed_context_to_feel(rapidxml::xml_node<>* context_node)
    {
        std::vector<std::pair<std::string, std::string>> entries;
        std::string result_expression;
        bool has_result = false;

        for (auto* entry = context_node->first_node(); entry != nullptr; entry = entry->next_sibling())
        {
            if (local_element_name(entry) != "contextEntry") continue;

            std::string entry_name;
            rapidxml::xml_node<>* value_node = nullptr;

            for (auto* child = entry->first_node(); child != nullptr; child = child->next_sibling())
            {
                const std::string_view child_name = local_element_name(child);
                if (child_name.empty()) continue;
                if (child_name == "variable")
                {
                    if (auto* name_attr = child->first_attribute("name"))
                    {
                        entry_name = name_attr->value();
                    }
                }
                else if (child_name != "description" && child_name != "extensionElements" && value_node == nullptr)
                {
                    value_node = child;
                }
            }

            if (value_node == nullptr) return {};

            std::string value_expression = boxed_expression_to_feel(value_node);
            if (value_expression.empty()) return {}; // Unsupported boxed expression kind

            if (entry_name.empty())
            {
                has_result = true;
                result_expression = std::move(value_expression);
            }
            else
            {
                entries.emplace_back(std::move(entry_name), std::move(value_expression));
            }
        }

        if (entries.empty() && !has_result) return {};

        // Pick a result key that cannot collide with a declared entry name
        std::string result_key = "result";
        if (has_result)
        {
            const auto collides = [&entries](const std::string& key) {
                return std::any_of(entries.begin(), entries.end(),
                                   [&key](const auto& entry) { return entry.first == key; });
            };
            while (collides(result_key)) result_key.push_back('_');
        }

        std::string feel_expression = "{";
        bool first_entry = true;
        for (const auto& [name, expression] : entries)
        {
            if (!first_entry) feel_expression += ", ";
            first_entry = false;
            feel_expression += quote_feel_key(name);
            feel_expression += ": ";
            feel_expression += expression;
        }
        if (has_result)
        {
            if (!first_entry) feel_expression += ", ";
            feel_expression += result_key;
            feel_expression += ": ";
            feel_expression += result_expression;
        }
        feel_expression += "}";

        if (has_result)
        {
            feel_expression += ".";
            feel_expression += result_key;
        }
        return feel_expression;
    }

    /**
     * @brief Extract text content from first text child element
     * 
     * Searches for a "text" child element and returns its value, or empty string if not found.
     * Used by ItemDefinition parsers to extract label, description, and allowedValues text content.
     * 
     * @param parent Parent XML node to search for text element
     * @param matches_element Helper function to match element names with namespace awareness
     * @return Text content or empty string
     */
    [[nodiscard]] static std::string extract_text_from_element(
        rapidxml::xml_node<>* parent,
        const std::function<bool(rapidxml::xml_node<>*, const char*)>& matches_element)
    {
        if (parent == nullptr) return "";
        for (auto* text_child = parent->first_node(); text_child != nullptr; text_child = text_child->next_sibling()) {
            if (matches_element(text_child, "text") && text_child->value() != nullptr) {
                return text_child->value();
            }
        }
        return "";
    }

    /**
     * @brief Parse ItemComponent child element with attributes and constraints
     * 
     * Extracts name, typeRef, isCollection, and allowedValues from itemComponent node.
     * Follows DMN 1.5 complex type specification for structured ItemDefinitions.
     * 
     * @param comp_node XML node for itemComponent element
     * @param matches_element Helper function for namespace-aware element matching
     * @return Populated ItemComponent structure
     */
    [[nodiscard]] static ItemComponent parse_item_component(
        rapidxml::xml_node<>* comp_node,
        const std::function<bool(rapidxml::xml_node<>*, const char*)>& matches_element)
    {
        ItemComponent component;
        
        if (auto* name_attr = comp_node->first_attribute("name")) {
            component.name = name_attr->value();
        }
        if (auto* coll_attr = comp_node->first_attribute("isCollection")) {
            std::string val = coll_attr->value();
            component.isCollection = (val == "true" || val == "1");
        }

        for (auto* child = comp_node->first_node(); child != nullptr; child = child->next_sibling()) {
            if (matches_element(child, "typeRef") && child->value() != nullptr) {
                component.typeRef = child->value();
            } else if (matches_element(child, "isCollection") && child->value() != nullptr) {
                std::string val = child->value();
                component.isCollection = (val == "true" || val == "1");
            } else if (matches_element(child, "allowedValues")) {
                component.allowedValues = extract_text_from_element(child, matches_element);
            }
        }
        
        return component;
    }

    /**
     * @brief Parse all child elements of ItemDefinition node
     * 
     * Processes typeRef, label, description, allowedValues, and itemComponent children
     * following DMN 1.5 specification. Updates ItemDefinition structure in-place.
     * 
     * @param item_def_node XML node for itemDefinition element
     * @param item_def ItemDefinition structure to populate
     * @param matches_element Helper function for namespace-aware element matching
     */
    static void parse_item_definition_children(
        rapidxml::xml_node<>* item_def_node,
        ItemDefinition& item_def,
        const std::function<bool(rapidxml::xml_node<>*, const char*)>& matches_element)
    {
        for (auto* child = item_def_node->first_node(); child != nullptr; child = child->next_sibling()) {
            if (matches_element(child, "typeRef") && child->value() != nullptr) {
                item_def.typeRef = child->value();
            } else if (matches_element(child, "label")) {
                item_def.label = extract_text_from_element(child, matches_element);
            } else if (matches_element(child, "description")) {
                item_def.description = extract_text_from_element(child, matches_element);
            } else if (matches_element(child, "allowedValues")) {
                item_def.allowedValues = extract_text_from_element(child, matches_element);
            } else if (matches_element(child, "itemComponent")) {
                auto component = parse_item_component(child, matches_element);
                if (!component.name.empty()) {
                    item_def.itemComponents.push_back(std::move(component));
                }
            }
        }
    }

    DmnModel DmnParser::parse(std::string_view xml)
    {
        rapidxml::xml_document<> doc;
        std::string buf(xml);
        doc.parse<0>(&buf[0]);

        auto* root = doc.first_node();
        if (root == nullptr)
        {
            throw std::runtime_error("DMN: empty document");
        }
        validate_model_namespaces(root);

        DmnModel model;

        // Parse namespace from definitions element
        if (auto* ns_attr = root->first_attribute("namespace"))
        {
            model.namespace_uri = ns_attr->value();
        }

        auto matches_element = [](rapidxml::xml_node<>* node, const char* element_name) -> bool {
            return local_element_name(node) == element_name;
        };

        // Parse ItemDefinitions (custom data types) - must happen before decisions
        for (auto* item_def_node = root->first_node();
             item_def_node != nullptr;
             item_def_node = item_def_node->next_sibling())
        {
            if (!matches_element(item_def_node, "itemDefinition")) continue;
            ItemDefinition item_def;

            // Parse attributes: name, id, label, typeLanguage, isCollection
            if (auto* attr = item_def_node->first_attribute("name")) item_def.name = attr->value();
            if (auto* attr = item_def_node->first_attribute("id")) item_def.id = attr->value();
            if (auto* attr = item_def_node->first_attribute("label")) item_def.label = attr->value();
            if (auto* attr = item_def_node->first_attribute("typeLanguage")) item_def.typeLanguage = attr->value();
            if (auto* attr = item_def_node->first_attribute("isCollection")) {
                std::string val = attr->value();
                item_def.isCollection = (val == "true" || val == "1");
            }

            // Parse child elements (typeRef, label, description, allowedValues, itemComponent)
            parse_item_definition_children(item_def_node, item_def, matches_element);

            // Store ItemDefinition by name
            if (!item_def.name.empty()) {
                model.item_definitions[item_def.name] = std::move(item_def);
            }
        }

        // Parse all decisions in the model
        auto* decision_node = find_node(root, "dmn:decision", "decision");
        while (decision_node != nullptr)
        {
            Decision decision;
            decision.id = (decision_node->first_attribute("id") != nullptr) ? decision_node->first_attribute("id")->value() : "";
            decision.name = (decision_node->first_attribute("name") != nullptr)
                                ? decision_node->first_attribute("name")->value()
                                : "";
            // If no id attribute, use name as id (DMN spec allows this)
            if (decision.id.empty() && !decision.name.empty())
            {
                decision.id = decision.name;
            }

            // Parse decision table if present (try both prefixed and unprefixed)
            auto* decision_table = find_node(decision_node, "dmn:decisionTable", "decisionTable");
            if (decision_table != nullptr)
            {
                decision.decisionTable = parse_decision_table_from_validated_node(decision_table, decision_node);
            }

            // Parse literal expression if present (try both prefixed and unprefixed)
            auto* literal_expr = find_node(decision_node, "dmn:literalExpression", "literalExpression");
            if (literal_expr != nullptr)
            {
                auto* text = find_node(literal_expr, "dmn:text", "text");
                if (text != nullptr && text->value() != nullptr)
                {
                    decision.expression = std::string(text->value());
                }
            }

            // Parse boxed context if present (converted to an equivalent FEEL context literal)
            if (!decision.decisionTable.has_value() && decision.expression.empty())
            {
                auto* context_node = find_node(decision_node, "dmn:context", "context");
                if (context_node != nullptr)
                {
                    decision.expression = boxed_context_to_feel(context_node);
                }
            }

            // Parse boxed list if present (converted to equivalent FEEL list literal)
            if (!decision.decisionTable.has_value() && decision.expression.empty())
            {
                auto* list_node = find_node(decision_node, "dmn:list", "list");
                if (list_node != nullptr)
                {
                    decision.expression = boxed_expression_to_feel(list_node);
                }
            }

            // Parse relation if present (converts to FEEL list-of-contexts expression)
            if (!decision.decisionTable.has_value() && decision.expression.empty())
            {
                auto* relation_node = find_node(decision_node, "dmn:relation", "relation");
                if (relation_node != nullptr)
                {
                    // Collect column names
                    std::vector<std::string> column_names;
                    for (auto* col = first_named_child(relation_node, "column"); col;
                         col = next_named_node(col->next_sibling(), "column"))
                    {
                        if (auto* name_attr = col->first_attribute("name"))
                            column_names.emplace_back(name_attr->value());
                    }

                    // Build FEEL expression: [{col1: val1, col2: val2}, ...]
                    std::string feel_expr = "[";
                    bool first_row = true;
                    for (auto* row = first_named_child(relation_node, "row"); row;
                         row = next_named_node(row->next_sibling(), "row"))
                    {
                        if (!first_row) feel_expr += ", ";
                        first_row = false;
                        feel_expr += "{";

                        size_t col_idx = 0;
                        for (auto* cell = first_named_child(row, "literalExpression"); cell;
                             cell = next_named_node(cell->next_sibling(), "literalExpression"))
                        {
                            if (col_idx > 0) feel_expr += ", ";
                            auto* text = find_node(cell, "dmn:text", "text");
                            std::string cell_text = (text && text->value()) ? text->value() : "null";
                            if (col_idx < column_names.size())
                                feel_expr += column_names[col_idx] + ": " + cell_text;
                            col_idx++;
                        }
                        feel_expr += "}";
                    }
                    feel_expr += "]";
                    decision.expression = feel_expr;
                }
            }

            // Parse information requirements (decision dependencies)
            auto* info_req = find_node(decision_node, "dmn:informationRequirement", "informationRequirement");
            while (info_req != nullptr)
            {
                InformationRequirement requirement;
                
                if (auto* id_attr = info_req->first_attribute("id"))
                {
                    requirement.id = id_attr->value();
                }
                
                // Parse requiredDecision element
                auto* req_decision = find_node(info_req, "dmn:requiredDecision", "requiredDecision");
                if (req_decision != nullptr)
                {
                    if (auto* href_attr = req_decision->first_attribute("href"))
                    {
                        std::string href = href_attr->value();
                        // href format: "#decision_id"
                        if (!href.empty() && href[0] == '#')
                        {
                            requirement.requiredDecisionId = href.substr(1);
                        }
                    }
                }
                
                // Parse requiredInput element (for input data dependencies)
                auto* req_input = find_node(info_req, "dmn:requiredInput", "requiredInput");
                if (req_input != nullptr)
                {
                    if (auto* href_attr = req_input->first_attribute("href"))
                    {
                        std::string href = href_attr->value();
                        // href format: "#input_id"
                        if (!href.empty() && href[0] == '#')
                        {
                            requirement.requiredInputId = href.substr(1);
                        }
                    }
                }
                
                decision.informationRequirements.push_back(std::move(requirement));
                
                info_req = next_named_node(info_req->next_sibling(), "informationRequirement");
            }

            model.decisions.push_back(std::move(decision));
            
            decision_node = next_named_node(decision_node->next_sibling(), "decision");
        }

        return model;
    }

    // Helper: Parse input clauses from decision table XML
    void DmnParser::parse_input_clauses(rapidxml::xml_node<>* table, DecisionTable& decision_table)
    {
        auto* in = find_node(table, "dmn:input", "input");
        while (in != nullptr)
        {
            InputClause ic{};
            
            // Get label from input element attribute
            if (auto* label_attr = in->first_attribute("label")) {
                ic.label = label_attr->value();
            }
            
            // Parse input expression
            auto* ie = find_node(in, "dmn:inputExpression", "inputExpression");
            if (ie != nullptr)
            {
                if (auto* a = ie->first_attribute("typeRef")) { ic.typeRef = a->value();
}
                // Get expression text from <text> element
                auto* txt = find_node(ie, "dmn:text", "text");
                if ((txt != nullptr) && (txt->value() != nullptr)) { 
                    ic.inputExpression = txt->value();
                    // Pre-parse inputExpression as AST for performance
                    if (!ic.inputExpression.empty())
                    {
                        try
                        {
                            feel::Lexer lexer;
                            auto tokens = lexer.tokenize(ic.inputExpression);
                            feel::Parser parser;
                            ic.inputExpression_ast = parser.parse(tokens);
                        }
                        catch (...)
                        {
                            ic.inputExpression_ast = nullptr;
                        }
                    }
}
            }
            decision_table.inputs.push_back(std::move(ic));
            
            in = next_named_node(in->next_sibling(), "input");
        }
    }   // Helper: Parse output clauses from decision table XML (including output values for PRIORITY)
    void DmnParser::parse_output_clauses(rapidxml::xml_node<>* table, DecisionTable& decision_table)
    {
        auto* on = find_node(table, "dmn:output", "output");
        while (on != nullptr)
        {
            OutputClause oc{};
            if (auto* a = on->first_attribute("name")) { oc.label = a->value();
}
            if (auto* a = on->first_attribute("typeRef")) { oc.typeRef = a->value();
}

            // Parse output values (priorities for PRIORITY hit policy)
            auto* outputValuesNode = find_node(on, "dmn:outputValues", "outputValues");
            if (outputValuesNode != nullptr)
            {
                auto* textNode = find_node(outputValuesNode, "dmn:text", "text");
                if (textNode != nullptr && textNode->value() != nullptr)
                {
                    // Reuse parse_allowed_values from type_validator
                    oc.outputValues = parse_allowed_values(textNode->value());
                }
            }

            decision_table.outputs.push_back(std::move(oc));
            
            on = next_named_node(on->next_sibling(), "output");
        }
    }   // Helper: Parse rules from decision table XML
    void DmnParser::parse_rules(rapidxml::xml_node<>* table, DecisionTable& decision_table)
    {
        auto* rn = find_node(table, "dmn:rule", "rule");
        while (rn != nullptr)
        {
            Rule r{};
            
            // Parse input entries
            auto* ien = find_node(rn, "dmn:inputEntry", "inputEntry");
            while (ien != nullptr)
            {
                auto* txt = find_node(ien, "dmn:text", "text");
                string entry_text = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "-";
                
                // Store original string
                r.inputEntries.emplace_back(entry_text);
                
                // Phase 3: Pre-parse as AST for performance (cache during model load)
                r.inputEntries_ast.push_back(tryParseExpressionToAST(entry_text));
                r.inputEntries_compiled.push_back(r.inputEntries_ast.back() ? std::nullopt : feel::CompiledUnaryTests::compile(entry_text));
                
                ien = next_named_node(ien->next_sibling(), "inputEntry");
            }

            // Handle multiple output entries for multi-output tables
            auto* oen = find_node(rn, "dmn:outputEntry", "outputEntry");
            while (oen != nullptr)
            {
                auto* txt = find_node(oen, "dmn:text", "text");
                string output_text = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "{}";
                
                // Store original string
                r.outputEntries.emplace_back(output_text);
                
                // Parse output entry as FEEL expression (for proper type evaluation)
                r.outputEntries_ast.push_back(tryParseExpressionToAST(output_text));
                
                oen = next_named_node(oen->next_sibling(), "outputEntry");
            }

            // Fallback for single output entry (backward compatibility)
            if (r.outputEntries.empty())
            {
                auto* oe_fallback = find_node(rn, "dmn:outputEntry", "outputEntry");
                if (oe_fallback != nullptr)
                {
                    auto* txt = find_node(oe_fallback, "dmn:text", "text");
                    r.outputEntry = (txt != nullptr) && (txt->value() != nullptr) ? txt->value() : "{}";
                }
            }

            decision_table.rules.push_back(std::move(r));
            
            rn = next_named_node(rn->next_sibling(), "rule");
        }
    }   DecisionTable DmnParser::parse_decision_table_from_node(rapidxml::xml_node<>* table,
                                                            rapidxml::xml_node<>* decision_node)
    {
        validate_model_namespaces(model_root(decision_node));
        return parse_decision_table_from_validated_node(table, decision_node);
    }

    DecisionTable DmnParser::parse_decision_table_from_validated_node(rapidxml::xml_node<>* table,
                                                                      rapidxml::xml_node<>* decision_node)
    {
        DecisionTable dt{};
        
        // Parse decision attributes
        if (auto* a = decision_node->first_attribute("id")) { dt.id = a->value();
}
        if (auto* a = decision_node->first_attribute("name")) { dt.name = a->value();
}
        
        // Parse hit policy
        if (auto* a = table->first_attribute("hitPolicy"))
        {
            dt.hitPolicy = parse_hit_policy(a->value(), dt.aggregation);
        }

        // Parse aggregation attribute separately (DMN XML format)
        if (auto* a = table->first_attribute("aggregation"))
        {
            std::string agg = a->value();
            if (agg == "SUM") { dt.aggregation = CollectAggregation::SUM;
            } else if (agg == "COUNT") { dt.aggregation = CollectAggregation::COUNT;
            } else if (agg == "MIN") { dt.aggregation = CollectAggregation::MIN;
            } else if (agg == "MAX") { dt.aggregation = CollectAggregation::MAX;
            } else { dt.aggregation = CollectAggregation::NONE;
}
        }

        // Delegate to helper methods for cleaner organization
        parse_input_clauses(table, dt);
        parse_output_clauses(table, dt);
        parse_rules(table, dt);

        return dt;
    }

    // Enhanced parse_business_knowledge_model with contract enforcement
    unique_ptr<BusinessKnowledgeModel> parse_business_knowledge_model(std::string_view dmn_xml,
                                                                   std::string_view bkm_name,
                                                                   string& error_message)
    {
        if (dmn_xml.empty()) [[unlikely]]
        {
            error_message = "DMN XML cannot be empty";
            return nullptr;
        }

        try
        {
            auto [name, parameters, expression] = parse_dmn_business_knowledge_model(dmn_xml, bkm_name);
            auto [result_type_ref, result_element_type_ref, result_is_collection] =
                parse_bkm_result_metadata(dmn_xml, bkm_name);

            // Validate parsed data
            if (name.empty()) [[unlikely]]
            {
                error_message = "BKM name cannot be empty in DMN XML";
                return nullptr;
            }

            auto bkm = make_unique<BusinessKnowledgeModel>();
            bkm->name = name;
            bkm->parameters = parameters;
            bkm->expression_text = expression;
            bkm->result_type_ref = result_type_ref;
            bkm->result_element_type_ref = result_element_type_ref;
            bkm->result_is_collection = result_is_collection;

            if (expression.empty())
            {
                rapidxml::xml_document<> document;
                std::string buffer(dmn_xml);
                document.parse<0>(&buffer[0]);
                auto* root = document.first_node();
                for (auto* node = first_named_child(root, "businessKnowledgeModel"); node != nullptr;
                     node = next_named_node(node->next_sibling(), "businessKnowledgeModel"))
                {
                    const auto* name_attribute = node->first_attribute("name");
                    if (name_attribute == nullptr || name != name_attribute->value()) continue;

                    auto* logic = first_named_child(node, "encapsulatedLogic");
                    auto* table = first_named_child(logic, "decisionTable");
                    if (table != nullptr)
                    {
                        DmnParser parser;
                        bkm->decision_table = make_unique<DecisionTable>(
                            parser.parse_decision_table_from_node(table, node));
                    }
                    else
                    {
                        auto* context = first_named_child(logic, "context");
                        if (context != nullptr)
                        {
                            bkm->expression_text = boxed_context_to_feel(context);
                        }
                    }
                    break;
                }
            }

            if (!bkm->is_valid())
            {
                error_message = "BKM logic cannot be empty in DMN XML for BKM: " + name;
                return nullptr;
            }

            if (!bkm->decision_table)
            {
                bkm->expression_ast = feel::Evaluator::compile(bkm->expression_text);
            }

            return bkm;
        }
        catch (const exception& e)
        {
            error_message = e.what();
            return nullptr;
        }
    }

    vector<unique_ptr<BusinessKnowledgeModel>> parse_all_business_knowledge_models(
        std::string_view dmn_xml, string& error_message)
    {
        vector<unique_ptr<BusinessKnowledgeModel>> result;
        if (dmn_xml.empty())
        {
            error_message = "DMN XML cannot be empty";
            return result;
        }

        rapidxml::xml_document<> doc;
        string buffer(dmn_xml);
        try
        {
            doc.parse<0>(&buffer[0]);
            auto* root = doc.first_node();
            if (root == nullptr) throw std::runtime_error("DMN: empty document");
            validate_model_namespaces(root);

            for (auto* node = first_named_child(root, "businessKnowledgeModel"); node != nullptr;
                 node = next_named_node(node->next_sibling(), "businessKnowledgeModel"))
            {
                auto* name = node->first_attribute("name");
                if (name == nullptr) continue;
                string parse_error;
                auto bkm = parse_business_knowledge_model(dmn_xml, name->value(), parse_error);
                if (!bkm)
                {
                    error_message = parse_error;
                    continue;
                }
                result.push_back(std::move(bkm));
            }
            return result;
        }
        catch (const exception& e)
        {
            error_message = e.what();
            return {};
        }
    }

    // Enhanced parseDecisionTable with contract checking
    unique_ptr<DecisionTable> parseDecisionTable(const string& dmn_xml, string& error_message)
    {
        if (dmn_xml.empty()) [[unlikely]]
        {
            error_message = "DMN XML cannot be empty";
            return nullptr;
        }

        try
        {
            auto dt = make_unique<DecisionTable>(parse_dmn_decision_table(dmn_xml));
            if (dt && dt->name.empty()) [[unlikely]]
            {
                THROW_CONTRACT_VIOLATION("Parsed decision table has empty name");
            }
            return dt;
        }
        catch (const exception& e)
        {
            error_message = e.what();
            return nullptr;
        }
    }

    // Enhanced parseLiteralDecision with contract checking  
    unique_ptr<LiteralDecision> parseLiteralDecision(const string& dmn_xml, string& error_message)
    {
        if (dmn_xml.empty()) [[unlikely]]
        {
            error_message = "DMN XML cannot be empty";
            return nullptr;
        }

        try
        {
            auto [name, expression] = parse_dmn_literal_decision(dmn_xml);
            auto ld = make_unique<LiteralDecision>();
            ld->name = name;
            ld->expression_text = expression;
            
            // Phase 3: Pre-parse expression as AST for performance (cache during model load)
            ld->expression_ast = tryParseExpressionToAST(expression);
            ld->text_fallback = needs_bkm_text_path(expression);
            
            if (ld && ld->name.empty()) [[unlikely]]
            {
                THROW_CONTRACT_VIOLATION("Parsed literal decision has empty name");
            }
            return ld;
        }
        catch (const exception& e)
        {
            error_message = e.what();
            return nullptr;
        }
    }
} // namespace orion::bre
