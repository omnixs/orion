/*
 * ORION Optimized Rule Integration & Operations Native
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: 2025 ORION contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy at https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * Modifications: This file has been modified by ORION contributors. See VCS history.
 */

/**
 * @file ast_node.hpp
 * @brief Abstract Syntax Tree (AST) nodes for FEEL expression parsing and evaluation
 * 
 * ## What is an Abstract Syntax Tree (AST)?
 * 
 * An Abstract Syntax Tree is a tree data structure that represents the syntactic 
 * structure of source code. Each node in the tree represents a construct occurring 
 * in the programming language.
 * 
 * In the context of ORION BRE, the AST is used to represent FEEL expressions 
 * (Friendly Enough Expression Language from the DMN standard).
 * 
 * ## Example: FEEL Expression Parsing
 * 
 * **Expression**: `"Greeting " + Name`
 * 
 * **Gets parsed into this AST structure**:
 * ```
 *          BINARY_OP(+)
 *         /            \
 * LITERAL_STRING    VARIABLE
 * ("Greeting ")     ("Name")
 * ```
 * 
 * **More Complex Example**: `(age + 5) * 2`
 * 
 * **AST Structure**:
 * ```
 *          BINARY_OP(*)
 *         /            \
 *    BINARY_OP(+)   LITERAL_NUMBER(2)
 *    /         \
 * VARIABLE   LITERAL_NUMBER(5)
 * ("age")
 * ```
 * 
 * ## Benefits of Using AST:
 * 
 * 1. **Structured Representation** - Converts text into a tree that's easy to traverse programmatically
 * 2. **Recursive Evaluation** - Can evaluate expressions by walking the tree
 * 3. **Type Safety** - Each node type knows how to handle its specific operation
 * 4. **Extensibility** - Easy to add new expression types by adding new node types
 * 
 * ## References:
 * 
 * - **DMN Specification**: https://www.omg.org/spec/DMN/
 * - **FEEL Language**: https://docs.camunda.org/manual/7.15/reference/dmn/feel/
 * - **Abstract Syntax Trees**: https://en.wikipedia.org/wiki/Abstract_syntax_tree
 * - **DMN FEEL Tutorial**: https://blog.kie.org/2018/01/dmn-tutorial-using-feel-expressions.html
 * - **Compiler Design - AST**: https://craftinginterpreters.com/representing-code.html
 */

#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <nlohmann/json.hpp>
#include <orion/bre/evaluation_context.hpp>

namespace orion::bre
{
    using json = nlohmann::json;
    /**
     * @brief FEEL AST Node Types
     * 
     * Defines the different types of nodes that can appear in a FEEL expression AST.
     * Each type corresponds to a specific language construct.
     */
    enum class ASTNodeType : std::uint8_t
    {
        LITERAL_NUMBER, ///< Numeric literal (e.g., 42, 3.14)
        LITERAL_STRING, ///< String literal (e.g., "Hello")
        LITERAL_LIST, ///< List literal (e.g., [1, 2, 3])
        LITERAL_CONTEXT, ///< Context literal (e.g., {name: "John", age: 30})
        VARIABLE, ///< Variable reference (e.g., Full Name, age)
        BINARY_OP, ///< Binary operation (e.g., +, -, *, /)
        UNARY_OP, ///< Unary operation (e.g., -, not)
        FUNCTION_CALL, ///< Function call (e.g., sum(values))
        PROPERTY_ACCESS, ///< Property access (e.g., person.age)
        CONDITIONAL, ///< Conditional expression (e.g., if x > 10 then "high" else "low")
        INSTANCE_OF, ///< Instance of check (e.g., x instance of number)
        BETWEEN, ///< Between expression (e.g., x between 1 and 10)
        FOR_EXPR, ///< For expression (e.g., for x in [1,2,3] return x+1)
        QUANTIFIED_EXPR, ///< some/every expression (e.g., some x in list satisfies x > 0)
        FILTER_EXPR, ///< Filter expression (e.g., list[x > 0] or list[1])
        RANGE, ///< Range expression (e.g., [1..10], (1..10), [1..10), (1..10])
        UNARY_TEST ///< Unary test (e.g., <= 10, > 5, used in 'in' expressions)
    };

    // Forward declaration for FunctionParameter
    struct ASTNode;

    /**
     * @brief Represents a function parameter in a FEEL function call
     * 
     * Supports both positional and named parameters per DMN 1.5 specification.
     * 
     * **Positional parameter**: name is empty, only valueExpr is set
     * **Named parameter**: both name and valueExpr are set
     * 
     * @example Positional: `abs(-42)`
     * ```cpp
     * FunctionParameter param;
     * param.name = "";  // Empty for positional
     * param.valueExpr = std::make_unique<ASTNode>(ASTNodeType::LITERAL_NUMBER, "-42");
     * ```
     * 
     * @example Named: `abs(n: -42)`
     * ```cpp
     * FunctionParameter param;
     * param.name = "n";
     * param.valueExpr = std::make_unique<ASTNode>(ASTNodeType::LITERAL_NUMBER, "-42");
     * ```
     */
    struct FunctionParameter
    {
        std::string name; ///< Parameter name (empty for positional parameters)
        std::unique_ptr<ASTNode> valueExpr; ///< Expression that evaluates to the parameter value
    };

    /**
     * @brief Convert a LITERAL_NUMBER node's source text to its JSON value.
     *
     * The parser also routes the `true`/`false`/`null` keywords through
     * LITERAL_NUMBER, so those are handled here too. Integral text is kept as
     * an integer to preserve exact precision and the original representation.
     *
     * @param text Literal source text
     * @return The literal's JSON value
     * @throws std::runtime_error if the text is not a valid number literal
     */
    [[nodiscard]] inline nlohmann::json parse_number_literal(const std::string& text)
    {
        if (text == "true") return true;
        if (text == "false") return false;
        if (text == "null") return nullptr;

        try
        {
            // Integral text (no fraction or exponent) keeps full 64-bit precision
            if (text.find('.') == std::string::npos &&
                text.find('e') == std::string::npos &&
                text.find('E') == std::string::npos)
            {
                return std::stoll(text);
            }
            return std::stod(text);
        }
        catch (const std::invalid_argument&)
        {
            throw std::runtime_error("Invalid number literal: '" + text + "'");
        }
        catch (const std::out_of_range&)
        {
            throw std::runtime_error("Number literal out of range: '" + text + "'");
        }
    }

    /**
     * @brief FEEL AST Node structure
     * 
     * Represents a single node in the Abstract Syntax Tree for FEEL expressions.
     * Each node contains:
     * - **type**: The kind of node (number, string, variable, operation, etc.)
     * - **value**: The actual value or operator (like "Hello" or "+")
     * - **children**: Child nodes for composite expressions (operands for operations)
     * 
     * @example
     * For the expression `"Greeting " + Name`:
     * ```cpp
     * auto root = std::make_unique<ASTNode>(ASTNodeType::BINARY_OP, "+");
     * root->children.push_back(std::make_unique<ASTNode>(ASTNodeType::LITERAL_STRING, "Greeting "));
     * root->children.push_back(std::make_unique<ASTNode>(ASTNodeType::VARIABLE, "Name"));
     * 
     * // Evaluate with context
     * json context = {{"Name", "World"}};
     * json result = root->evaluate(context); // Returns "Greeting World"
     * ```
     */
    struct ASTNode
    {
        ASTNodeType type; ///< The type of this AST node
        std::string value; ///< The value or operator associated with this node
        std::vector<std::unique_ptr<ASTNode>> children; ///< Child nodes (empty for leaf nodes)
        std::vector<FunctionParameter> parameters; ///< Function parameters (only for FUNCTION_CALL nodes)

        /**
         * @brief Pre-computed value for literal nodes.
         *
         * Literals are constants, so converting the source text on every
         * evaluation is pure waste. It is resolved once at construction, which
         * also moves malformed-number errors to parse time where they belong.
         * Unused (and null) for non-literal node types.
         */
        nlohmann::json literal_value;

        /**
         * @brief Construct a new AST Node
         * @param node_type The type of the node
         * @param node_value The value associated with the node (default: empty string)
         */
        ASTNode(ASTNodeType node_type, std::string node_value = "") : type(node_type), value(std::move(node_value))
        {
            if (type == ASTNodeType::LITERAL_NUMBER)
            {
                literal_value = parse_number_literal(value);
            }
        }

        /**
         * @brief Destructor.
         *
         * Tears the tree down iteratively. The default recursive destructor
         * would blow the stack for deeply nested expressions, which is
         * precisely the input a depth-limited parser is meant to survive.
         */
        virtual ~ASTNode()
        {
            std::vector<std::unique_ptr<ASTNode>> pending;
            pending.reserve(children.size() + parameters.size());
            for (auto& child : children)
            {
                if (child) pending.push_back(std::move(child));
            }
            children.clear();
            for (auto& param : parameters)
            {
                if (param.valueExpr) pending.push_back(std::move(param.valueExpr));
            }
            parameters.clear();

            while (!pending.empty())
            {
                std::unique_ptr<ASTNode> node = std::move(pending.back());
                pending.pop_back();

                for (auto& child : node->children)
                {
                    if (child) pending.push_back(std::move(child));
                }
                node->children.clear();

                for (auto& param : node->parameters)
                {
                    if (param.valueExpr) pending.push_back(std::move(param.valueExpr));
                }
                node->parameters.clear();
            }
        }
        
        // Rule of five for polymorphic base class
        ASTNode(const ASTNode&) = delete;
        ASTNode& operator=(const ASTNode&) = delete;
        ASTNode(ASTNode&&) = default;
        ASTNode& operator=(ASTNode&&) = default;

        /**
         * @brief Check if this function call uses named parameters
         * 
         * Only relevant for FUNCTION_CALL nodes. Returns true if any parameter
         * has a non-empty name.
         * 
         * @return true if using named parameters, false otherwise
         */
        [[nodiscard]] bool has_named_parameters() const
        {
            if (type != ASTNodeType::FUNCTION_CALL)
            {
                return false;
            }
            return std::ranges::any_of(parameters, [](const auto& param) {
                return !param.name.empty();
            });
        }
        
        /**
         * @brief Evaluate this AST node in the given context
         * 
         * Recursively evaluates the AST node and its children, returning the result.
         * 
         * @param context JSON object containing variable bindings for evaluation
         * @param eval_ctx Evaluation context with engine resources (contains regex cache)
         * @return Evaluated result as JSON value (number, string, bool, null, etc.)
         * @throws std::runtime_error if evaluation fails (undefined variable, type error, etc.)
         * 
         * @example
         * ```cpp
         * json input = {{"age", 25}, {"priority", 8}};
         * EvaluationContext eval_ctx{regex_cache};
         * json result = ast->evaluate(context, eval_ctx);
         * ```
         */
        [[nodiscard]] json evaluate(const json& input, const EvaluationContext& eval_ctx) const;
    };

    /**
     * @brief Scope key set by list filters while a predicate runs
     *
     * While present, a name that resolves nowhere in the item scope evaluates to null instead of
     * throwing (FEEL name resolution), so sparse items cost no exception. Scopes handed to code that
     * does not run in the item scope, such as BKM bodies, must remove it.
     */
    inline constexpr std::string_view FILTER_SCOPE_NULL_KEY = "orion.unresolved_name_is_null";

    /**
     * @brief Check whether an expression is boolean by construction (comparison, logic, test)
     *
     * Used to tell list filter predicates from index selectors without evaluating them.
     */
    [[nodiscard]] bool is_boolean_expression(const ASTNode& node) noexcept;

    /**
     * @brief Apply a FEEL list selector `list[selector]` (DMN 1.5 §10.3.2.5)
     *
     * A selector that evaluates to a number in @p input is a 1-based index (negative counts from
     * the end, out of range gives null); any other selector is a predicate evaluated per item.
     *
     * @param list Array to select from (singleton coercion is the caller's responsibility)
     */
    [[nodiscard]] json apply_list_selector(const json& list, const ASTNode& selector, const json& input,
                                           const EvaluationContext& eval_ctx);

    /**
     * @brief Stream operator for ASTNodeType
     * 
     * Enables printing ASTNodeType enum values to streams (useful for debugging and testing).
     * 
     * @param output_stream Output stream
     * @param type AST node type to print
     * @return Reference to the output stream
     */
    inline std::ostream& operator<<(std::ostream& output_stream, ASTNodeType type)
    {
        switch (type)
        {
            case ASTNodeType::LITERAL_NUMBER: return output_stream << "LITERAL_NUMBER";
            case ASTNodeType::LITERAL_STRING: return output_stream << "LITERAL_STRING";
            case ASTNodeType::VARIABLE: return output_stream << "VARIABLE";
            case ASTNodeType::BINARY_OP: return output_stream << "BINARY_OP";
            case ASTNodeType::UNARY_OP: return output_stream << "UNARY_OP";
            case ASTNodeType::FUNCTION_CALL: return output_stream << "FUNCTION_CALL";
            case ASTNodeType::PROPERTY_ACCESS: return output_stream << "PROPERTY_ACCESS";
            default: return output_stream << "UNKNOWN(" << static_cast<int>(type) << ")";
        }
    }
} // namespace orion::bre
