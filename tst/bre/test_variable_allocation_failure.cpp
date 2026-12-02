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
}

void* operator new(std::size_t size)
{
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

int main()
{
    orion::bre::feel::RegexCache cache;
    const orion::bre::EvaluationContext context(cache);
    const nlohmann::json input = nlohmann::json::object();
    const orion::bre::ASTNode variable(orion::bre::ASTNodeType::VARIABLE, std::string(256, 'x'));
    const std::string expected_message = "Undefined variable: '" + variable.value + "'";

    bool sweep_completed = false;
    for (int offset = 0; offset < 100; ++offset)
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
        if (!failure_injected)
        {
            if (!expected_error)
            {
                std::fputs("Unexpected missing-variable diagnostic\n", stderr);
                return 1;
            }
            sweep_completed = true;
            break;
        }
        if (!propagated)
        {
            std::fprintf(stderr, "Missing-variable allocation failure swallowed at offset %d\n", offset);
            return 1;
        }
    }
    if (!sweep_completed)
    {
        std::fputs("Allocation sweep did not complete\n", stderr);
        return 1;
    }

    orion::bre::BusinessKnowledgeModel bkm;
    bkm.name = "predicate";
    bkm.expression_text = variable.value;
    bkm.expression_ast = std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::VARIABLE, variable.value);
    const std::map<std::string, const orion::bre::BusinessKnowledgeModel*, std::less<>> bkms{{bkm.name, &bkm}};
    orion::bre::EvaluationContext filter_context(cache);
    filter_context.bkm_map = &bkms;
    orion::bre::ASTNode predicate(orion::bre::ASTNodeType::BINARY_OP, "=");
    predicate.children.push_back(std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::FUNCTION_CALL, bkm.name));
    predicate.children.push_back(std::make_unique<orion::bre::ASTNode>(orion::bre::ASTNodeType::LITERAL_NUMBER, "true"));
    const nlohmann::json list = nlohmann::json::array({1, 2});

    bool filter_propagated = false;
    failure_injected = false;
    failure_size_threshold = 256;
    try
    {
        static_cast<void>(orion::bre::apply_list_selector(list, predicate, input, filter_context));
    }
    catch (const std::bad_alloc&)
    {
        filter_propagated = true;
    }
    catch (const std::exception&)
    {
    }
    failure_size_threshold = 0;
    if (!failure_injected || !filter_propagated)
    {
        std::fputs("BKM filter allocation failure did not propagate\n", stderr);
        return 1;
    }
    return 0;
}