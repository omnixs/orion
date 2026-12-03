#include <orion/bre/ast_node.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <orion/bre/feel/regex_cache.hpp>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <map>
#include <stdexcept>
#include <string>

namespace
{
thread_local constinit int allocations_before_failure = -1;
thread_local constinit std::size_t failure_size_threshold = 0;
thread_local constinit bool failure_injected = false;
thread_local constinit std::size_t allocated_bytes = 0;
}

void* operator new(std::size_t size)
{
    allocated_bytes += size;
    if (allocations_before_failure == 0 || (failure_size_threshold != 0 && size >= failure_size_threshold))
    {
        allocations_before_failure = -1;
        failure_size_threshold = 0;
        failure_injected = true;
        throw std::bad_alloc();
    }
    if (allocations_before_failure > 0) --allocations_before_failure;
    if (void* allocation = std::malloc(size == 0 ? 1 : size)) return allocation;
    throw std::bad_alloc();
}

void operator delete(void* allocation) noexcept { std::free(allocation); }
void operator delete(void* allocation, std::size_t) noexcept { std::free(allocation); }

namespace
{
struct VariableEvaluationResult
{
    bool failure_injected;
    bool bad_alloc_propagated;
    bool expected_error;
};

VariableEvaluationResult evaluate_variable_at_allocation_offset(
    int offset, const orion::bre::ASTNode& variable, const nlohmann::json& input,
    const orion::bre::EvaluationContext& context, const std::string& expected_message)
{
    bool propagated = false;
    bool expected_error = false;
    failure_injected = false;
    allocations_before_failure = offset;
    try
    {
        static_cast<void>(variable.evaluate(input, context));
    }
    catch (const std::bad_alloc&)
    {
        propagated = true;
    }
    catch (const std::runtime_error& error)
    {
        expected_error = error.what() == expected_message;
    }
    catch (const std::exception&)
    {
    }
    allocations_before_failure = -1;
    return {failure_injected, propagated, expected_error};
}

bool verify_missing_variable_allocation_sweep(
    const orion::bre::ASTNode& variable, const nlohmann::json& input,
    const orion::bre::EvaluationContext& context, const std::string& expected_message)
{
    for (int offset = 0; offset < 100; ++offset)
    {
        const auto result = evaluate_variable_at_allocation_offset(offset, variable, input, context, expected_message);
        if (!result.failure_injected)
        {
            if (!result.expected_error)
            {
                std::fputs("Unexpected missing-variable diagnostic\n", stderr);
                return false;
            }
            return true;
        }
        if (!result.bad_alloc_propagated)
        {
            std::fprintf(stderr, "Missing-variable allocation failure swallowed at offset %d\n", offset);
            return false;
        }
    }
    std::fputs("Allocation sweep did not complete\n", stderr);
    return false;
}

orion::bre::ASTNode make_filter_predicate(const std::string& bkm_name)
{
    orion::bre::ASTNode predicate(orion::bre::ASTNodeType::BINARY_OP, "=");
    predicate.children.push_back(
        std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::FUNCTION_CALL, bkm_name));
    predicate.children.push_back(
        std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::LITERAL_NUMBER, "true"));
    return predicate;
}

bool verify_filter_allocation_failure(orion::bre::feel::RegexCache& cache, const nlohmann::json& input)
{
    orion::bre::BusinessKnowledgeModel bkm;
    bkm.name = "predicate";
    bkm.expression_text = std::string(256, 'x');
    bkm.expression_ast = std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::VARIABLE, bkm.expression_text);
    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> bkms{{bkm.name, &bkm}};
    orion::bre::EvaluationContext context(cache);
    context.bkm_map = &bkms;
    auto predicate = make_filter_predicate(bkm.name);
    const nlohmann::json list = nlohmann::json::array({1, 2});

    bool propagated = false;
    failure_injected = false;
    failure_size_threshold = 256;
    try
    {
        static_cast<void>(orion::bre::apply_list_selector(list, predicate, input, context));
    }
    catch (const std::bad_alloc&)
    {
        propagated = true;
    }
    catch (const std::exception&)
    {
    }
    failure_size_threshold = 0;
    if (!failure_injected || !propagated)
    {
        std::fputs("BKM filter allocation failure did not propagate\n", stderr);
        return false;
    }
    return true;
}
// An index selector must not copy the scope, also while an enclosing filter predicate is running
// (unresolved_names_are_null is set then). A scope copy would allocate at least the payload size.
bool verify_index_selector_does_not_copy_scope(orion::bre::feel::RegexCache& cache)
{
    constexpr std::size_t payload_entries = 2000;
    constexpr std::size_t payload_entry_size = 64;
    constexpr std::size_t allocation_budget = 4096;

    nlohmann::json scope = nlohmann::json::object();
    scope["payload"] = nlohmann::json::array();
    for (std::size_t i = 0; i < payload_entries; ++i)
    {
        scope["payload"].push_back(std::string(payload_entry_size, 'p'));
    }
    const nlohmann::json list = nlohmann::json::array({10, 20});
    const orion::bre::ASTNode selector(orion::bre::ASTNodeType::LITERAL_NUMBER, "2");
    orion::bre::EvaluationContext context(cache);
    context.unresolved_names_are_null = true;

    allocated_bytes = 0;
    const nlohmann::json result = orion::bre::apply_list_selector(list, selector, scope, context);
    const std::size_t bytes = allocated_bytes;
    if (result != 20 || bytes > allocation_budget)
    {
        std::fprintf(stderr, "Index selector copied the scope: result %s, %zu bytes allocated\n",
                     result.dump().c_str(), bytes);
        return false;
    }
    return true;
}
}

int main()
{
    orion::bre::feel::RegexCache cache;
    const orion::bre::EvaluationContext context(cache);
    const nlohmann::json input = nlohmann::json::object();
    const orion::bre::ASTNode variable(orion::bre::ASTNodeType::VARIABLE, std::string(256, 'x'));
    const std::string expected_message = "Undefined variable: '" + variable.value + "'";

    if (!verify_missing_variable_allocation_sweep(variable, input, context, expected_message)) return 1;
    if (!verify_filter_allocation_failure(cache, input)) return 1;
    if (!verify_index_selector_does_not_copy_scope(cache)) return 1;
    return 0;
}