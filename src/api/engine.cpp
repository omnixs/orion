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

#include <orion/api/engine.hpp>
#include <orion/bre/dmn_model.hpp>
#include <orion/bre/dmn_parser.hpp>
#include <orion/bre/drg_evaluator.hpp>
#include <orion/api/logger.hpp>
#include <orion/bre/evaluation_context.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include <orion/bre/contract_violation.hpp>
#include <orion/bre/type_validator.hpp>
#include <expected>
#include <stdexcept>
#include <sstream>
#include <set>
#include <array>
#include <algorithm>
#include <orion/bre/bkm_manager.hpp>
#include <orion/bre/feel/evaluator.hpp>
#include "bre/failure_path.hpp"
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
#include <orion/bre/ast_node.hpp>
#include <nlohmann/json.hpp>

using namespace std;
using json = nlohmann::json;

namespace orion
{
    namespace api
    {
        // Import BRE types into api namespace for implementation
        using bre::DecisionTable;
        using bre::BKMManager;
        using bre::LiteralDecision;
        using bre::BusinessKnowledgeModel;
        using bre::DmnParser;
        using bre::DRGEvaluator;

        // Pimpl implementation class
        class BusinessRulesEngine::Impl
        {
        public:
            std::map<std::string, std::unique_ptr<DecisionTable>, std::less<>> decision_tables_;
            BKMManager bkm_manager_; // Use BKMManager instead of raw map
            std::map<std::string, std::unique_ptr<LiteralDecision>, std::less<>> literal_decisions_;
            std::unique_ptr<DRGEvaluator> drg_evaluator_; // Decision Requirement Graph evaluator (optional)
            std::vector<bre::Decision> decisions_; // Store parsed decisions for DRG
            std::string namespace_uri_; // Store namespace from DMN model
            bre::feel::RegexCache regex_cache_; // Regex cache for FEEL evaluation
            std::map<std::string, bre::ItemDefinition> item_definitions_; // DMN 1.5 custom data types

            // Helper methods
            [[nodiscard]] nlohmann::json resolve_variable(std::string_view name, const nlohmann::json& input) const;
            [[nodiscard]] std::string format_result(std::string_view decision_name, const nlohmann::json& result) const;
            
            // Evaluation helper methods
            void evaluate_with_drg(const nlohmann::json& data, nlohmann::json& results, bre::EvaluationContext& eval_ctx) const;
            void evaluate_without_drg(const nlohmann::json& data, nlohmann::json& results, bre::EvaluationContext& eval_ctx) const;
            bool try_evaluate_decision_table(std::string_view name, const nlohmann::json& input, bre::EvaluationContext& eval_ctx, nlohmann::json& result) const;
            bool try_evaluate_literal_decision(std::string_view name, const nlohmann::json& input, bre::EvaluationContext& eval_ctx, nlohmann::json& result) const;

            // Internal component management (moved from public API)
            void add_decision_table(std::unique_ptr<DecisionTable> table);
            void add_business_knowledge_model(std::unique_ptr<BusinessKnowledgeModel> bkm);
            void add_literal_decision(std::unique_ptr<LiteralDecision> decision);
        };

        // Constructor/Destructor
        BusinessRulesEngine::BusinessRulesEngine() : pimpl(std::make_unique<Impl>()) {}
        BusinessRulesEngine::~BusinessRulesEngine() = default;

        // Move constructor and assignment
        BusinessRulesEngine::BusinessRulesEngine(BusinessRulesEngine&&) noexcept = default;
        BusinessRulesEngine& BusinessRulesEngine::operator=(BusinessRulesEngine&&) noexcept = default;

        // BusinessRulesEngine implementation
        std::expected<void, string> BusinessRulesEngine::load_dmn_model(string_view dmn_xml)
        {
            if (dmn_xml.empty()) [[unlikely]]
            {
                return std::unexpected(string("DMN XML cannot be empty"));
            }

            try
            {
                // Parse the entire DMN model to get all decisions
                DmnParser parser;
                auto model = parser.parse(dmn_xml);

                // Parse BKMs before mutating the engine so a BKM parse failure cannot leave
                // decisions from an unsuccessful model load installed.
                string temp_error;
                const bool loaded_bkms = pimpl->bkm_manager_.load_bkm_from_dmn(dmn_xml, temp_error, "");
                if (!loaded_bkms && !temp_error.empty())
                {
                    return std::unexpected(std::move(temp_error));
                }
                
                pimpl->namespace_uri_ = model.namespace_uri;
                
                // Store ItemDefinitions (custom data types)
                pimpl->item_definitions_ = std::move(model.item_definitions);
                
                // Process decisions into tables/literal decisions FIRST
                // (extract/move decision tables before DRG analyzes structure)
                // DRG only needs IDs and informationRequirements, not the actual tables
                for (auto& decision : model.decisions)
                {
                    // Handle decision table if present
                    if (decision.decisionTable.has_value())
                    {
                        auto dTable = make_unique<DecisionTable>(std::move(decision.decisionTable.value()));
                        dTable->name = decision.name;
                        pimpl->add_decision_table(std::move(dTable));
                    }
                    
                    // Handle literal decisions (FEEL expressions)
                    else if (!decision.expression.empty())
                    {
                        auto literalDec = make_unique<LiteralDecision>();
                        literalDec->name = decision.name;
                        literalDec->expression_text = decision.expression;
                        // Pre-parse expression as AST for performance
                        try
                        {
                            bre::feel::Lexer lexer;
                            auto tokens = lexer.tokenize(literalDec->expression_text);
                            bre::feel::Parser parser;
                            literalDec->expression_ast = parser.parse(tokens);
                            literalDec->text_fallback = bre::needs_bkm_text_path(literalDec->expression_text);
                        }
                        catch (const exception&)
                        {
                            // AST parsing failed - will use legacy path at evaluation time
                        }
                        pimpl->add_literal_decision(std::move(literalDec));
                    }
                }
                
                // Try to build DRG if there are dependencies (takes ownership)
                // Decision tables are already extracted, but IDs/names/requirements remain
                // Let all exceptions propagate - caller should handle DRG construction errors
                pimpl->drg_evaluator_ = std::make_unique<DRGEvaluator>(std::move(model.decisions));

                return {};
            }
            catch (const orion::bre::ContractViolation&)
            {
                // Re-throw contract violations (critical errors that should not be caught)
                throw;
            }
            catch (const exception& e)
            {
                return std::unexpected(string(e.what()));
            }
        }

nlohmann::json BusinessRulesEngine::evaluate(const nlohmann::json& input) const
        {
            json results = json::object();
            bre::EvaluationContext eval_ctx{pimpl->regex_cache_};
            eval_ctx.bkm_map = &pimpl->bkm_manager_.bkm_map();
            
            if (pimpl->drg_evaluator_)
            {
                pimpl->evaluate_with_drg(input, results, eval_ctx);
            }
            else
            {
                pimpl->evaluate_without_drg(input, results, eval_ctx);
            }
            
            // Return native JSON object (not string) - zero-copy API
            return results;
        }

        vector<string> BusinessRulesEngine::get_decision_table_names() const
        {
            vector<string> names;
            for (const auto& [name, _] : pimpl->decision_tables_)
            {
                names.push_back(name);
            }
            return names;
        }

        vector<string> BusinessRulesEngine::get_business_knowledge_model_names() const
        {
            return pimpl->bkm_manager_.get_bkm_names();
        }

        vector<string> BusinessRulesEngine::get_literal_decision_names() const
        {
            vector<string> names;
            for (const auto& [name, _] : pimpl->literal_decisions_)
            {
                names.push_back(name);
            }
            return names;
        }

        bool BusinessRulesEngine::remove_decision_table(string_view name)
        {
            auto it = pimpl->decision_tables_.find(name);
            if (it == pimpl->decision_tables_.end()) return false;
            pimpl->decision_tables_.erase(it);
            return true;
        }

        bool BusinessRulesEngine::remove_business_knowledge_model(string_view name)
        {
            return pimpl->bkm_manager_.remove_bkm(name);
        }

        bool BusinessRulesEngine::remove_literal_decision(string_view name)
        {
            auto it = pimpl->literal_decisions_.find(name);
            if (it == pimpl->literal_decisions_.end()) return false;
            pimpl->literal_decisions_.erase(it);
            return true;
        }

        void BusinessRulesEngine::clear()
        {
            pimpl->decision_tables_.clear();
            pimpl->bkm_manager_.clear();
            pimpl->literal_decisions_.clear();
            pimpl->item_definitions_.clear();
            pimpl->namespace_uri_.clear();
        }
        
        string BusinessRulesEngine::get_namespace() const
        {
            return pimpl->namespace_uri_;
        }

        [[nodiscard]] vector<string> BusinessRulesEngine::validate_models() const
        {
            vector<string> errors;
            
            // Built-in DMN types - use constexpr array with std::ranges::contains
            static constexpr std::array<std::string_view, 9> BUILTIN_TYPES = {{
                "string", "number", "boolean", "date", "time", 
                "dateTime", "duration", "dayTimeDuration", "yearMonthDuration"
            }};

            for (const auto& [name, item_def] : pimpl->item_definitions_)
            {
                // Validate typeRef against built-in types or existing ItemDefinitions
                if (!item_def.typeRef.empty() && 
                    !std::ranges::contains(BUILTIN_TYPES, item_def.typeRef) &&
                    pimpl->item_definitions_.find(item_def.typeRef) == pimpl->item_definitions_.end())
                {
                    std::ostringstream oss;
                    oss << "ItemDefinition '" << name << "' references unknown type '" << item_def.typeRef << "'";
                    errors.push_back(oss.str());
                }
                
                // Check structured types have components
                if (item_def.is_structured_type() && item_def.itemComponents.empty())
                {
                    std::ostringstream oss;
                    oss << "ItemDefinition '" << name << "' is structured but has no components";
                    errors.push_back(oss.str());
                }
            }
            
            return errors;
        }

        // Impl helper methods implementation
        void BusinessRulesEngine::Impl::evaluate_with_drg(const json& data, json& results, bre::EvaluationContext& eval_ctx) const
        {
            // Create augmented context for cascading evaluations (don't modify original data)
            json augmented_context = data;
            
            // Get evaluation order for all decisions (cached — zero allocations)
            const std::vector<std::string>* eval_order_ptr = nullptr;
            std::vector<std::string> fallback_order;
            try
            {
                eval_order_ptr = &drg_evaluator_->get_evaluation_order();
            }
            catch (const std::exception&)
            {
                // Fall back to independent evaluation
                for (const auto& [name, _] : decision_tables_)
                    fallback_order.push_back(name);
                for (const auto& [name, _] : literal_decisions_)
                    fallback_order.push_back(name);
                eval_order_ptr = &fallback_order;
            }
            
            // Evaluate decisions in order, augmenting context as we go
            for (const auto& name : *eval_order_ptr)
            {
                json result;
                
                // Try decision table first
                if (try_evaluate_decision_table(name, augmented_context, eval_ctx, result))
                {
                    augmented_context[name] = std::move(result);   // Move into context (avoids copy)
                    results[name] = augmented_context[name];        // Copy from context to output
                    continue;
                }
                
                // Try literal decision
                bool literal_success = try_evaluate_literal_decision(name, augmented_context, eval_ctx, result);
                
                // Only add successful evaluations to augmented context for dependent decisions
                if (literal_success)
                {
                    augmented_context[name] = std::move(result);   // Move into context
                    results[name] = augmented_context[name];        // Copy from context to output
                }
                else
                {
                    // Always add result to output (even if evaluation failed - DMN spec requires error results)
                    results[name] = std::move(result);
                }
            }
        }
        
        void BusinessRulesEngine::Impl::evaluate_without_drg(const json& data, json& results, bre::EvaluationContext& eval_ctx) const
        {
            // Evaluate decision tables
            for (const auto& [name, table] : decision_tables_)
            {
                json result;
                if (!try_evaluate_decision_table(name, data, eval_ctx, result))
                {
                    result = json{};  // Set empty result on error
                }
                results[name] = std::move(result);
            }
            
            // Evaluate literal decisions
            for (const auto& [name, decision] : literal_decisions_)
            {
                json result;
                if (!try_evaluate_literal_decision(name, data, eval_ctx, result))
                {
                    result = json{};  // Set empty result on error
                }
                results[name] = std::move(result);
            }
        }
        
        bool BusinessRulesEngine::Impl::try_evaluate_decision_table(string_view name, const json& input, bre::EvaluationContext& eval_ctx, json& result) const
        {
            auto it = decision_tables_.find(name);
            if (it == decision_tables_.end())
            {
                return false;
            }
            
            try
            {
                result = it->second->evaluate(input, eval_ctx);
                return true;  // Success - result is valid
            }
            catch (const exception&)
            {
                result = json{};  // Set empty on error
                return false;  // Failure - error occurred
            }
        }
        
        bool BusinessRulesEngine::Impl::try_evaluate_literal_decision(string_view name, const json& input, bre::EvaluationContext& eval_ctx, json& result) const
        {
            auto it = literal_decisions_.find(name);
            if (it == literal_decisions_.end())
            {
                return false;
            }
            
            try
            {
                result = it->second->evaluate(input, bkm_manager_.bkm_map(), eval_ctx);
                return true;  // Success - result is valid
            }
            catch (const exception&)
            {
                result = json{};  // Set empty on error
                return false;  // Failure - error occurred
            }
        }
        
            json BusinessRulesEngine::Impl::resolve_variable(string_view name, const json& input) const
        {
            if (input.contains(name))
            {
                return input[name];
            }
            return json{};
        }

            string BusinessRulesEngine::Impl::format_result(string_view decision_name, const json& result) const
        {
            json wrapper = json::object();
            wrapper[decision_name.empty() ? "result" : decision_name] = result;
            return wrapper.dump();
        }

        // Internal component management methods (moved from public API)
        void BusinessRulesEngine::Impl::add_decision_table(unique_ptr<DecisionTable> table)
        {
            if (table)
            {
                decision_tables_[table->name] = std::move(table);
            }
        }

        void BusinessRulesEngine::Impl::add_business_knowledge_model(unique_ptr<BusinessKnowledgeModel> bkm)
        {
            bkm_manager_.add_bkm(std::move(bkm));
        }

        void BusinessRulesEngine::Impl::add_literal_decision(unique_ptr<LiteralDecision> decision)
        {
            if (decision)
            {
                literal_decisions_[decision->name] = std::move(decision);
            }
        }

        // Note: parseBusinessKnowledgeModel, parseDecisionTable, and parseLiteralDecision 
        // are now implemented in dmn_parser.cpp to avoid multiple definitions
        // The DmnParser should have a parse() method that returns a DmnModel

        // ...existing code...

        bool named_time_zones_supported() noexcept
        {
            return ORION_TZDB_ENABLED != 0;
        }
    }
} // namespace orion::api
