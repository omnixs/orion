#include <orion/bre/ast_node.hpp>
#include <orion/bre/business_knowledge_model.hpp>
#include <orion/bre/feel/lexer.hpp>
#include <orion/bre/feel/parser.hpp>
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

// Scope-copy guards. Absolute byte budgets depend on the STL and build type, so each guard compares
// the allocations of a large scope against the same work on a tiny scope, or against the cost of one
// deliberate copy of the large scope.
template <typename Fn>
std::size_t bytes_allocated_by(Fn&& fn)
{
    allocated_bytes = 0;
    fn();
    return allocated_bytes;
}

nlohmann::json make_scope_with_payload(std::size_t payload_entries)
{
    constexpr std::size_t payload_entry_size = 64; // longer than any small-string buffer
    nlohmann::json scope = nlohmann::json::object();
    scope["payload"] = nlohmann::json::array();
    for (std::size_t i = 0; i < payload_entries; ++i)
    {
        scope["payload"].push_back(std::string(payload_entry_size, 'p'));
    }
    scope["outer"] = nlohmann::json::array();
    for (int i = 0; i < 10; ++i)
    {
        scope["outer"].push_back({{"ys", nlohmann::json::array({5})}});
    }
    return scope;
}

// An index selector must not copy the scope, also while an enclosing filter predicate is running
// (unresolved_names_are_null is set then).
bool verify_index_selector_does_not_copy_scope(orion::bre::feel::RegexCache& cache)
{
    constexpr std::size_t tolerance = 512;
    const nlohmann::json small_scope = make_scope_with_payload(1);
    const nlohmann::json large_scope = make_scope_with_payload(2000);
    const nlohmann::json list = nlohmann::json::array({10, 20});
    const orion::bre::ASTNode selector(orion::bre::ASTNodeType::LITERAL_NUMBER, "2");
    orion::bre::EvaluationContext context(cache);
    context.unresolved_names_are_null = true;

    nlohmann::json result;
    const auto select = [&](const nlohmann::json& scope) {
        result = orion::bre::apply_list_selector(list, selector, scope, context);
    };
    const std::size_t small_bytes = bytes_allocated_by([&] { select(small_scope); });
    const std::size_t large_bytes = bytes_allocated_by([&] { select(large_scope); });
    if (result != 20 || large_bytes > small_bytes + tolerance)
    {
        std::fprintf(stderr, "Index selector allocation depends on scope size: %zu bytes (small scope %zu)\n",
                     large_bytes, small_bytes);
        return false;
    }
    return true;
}

// The same through a real nested filter: `outer[ys[1] = 5]` evaluates an index selector inside the
// predicate of every outer item. The outer filter copies the scope once by design (until the planned
// scope overlay); a per-item scope copy would multiply that by the number of items.
bool verify_nested_index_selector_does_not_copy_scope_per_item(orion::bre::feel::RegexCache& cache)
{
    const nlohmann::json scope = make_scope_with_payload(2000);
    const std::string expression = "outer[ys[1] = 5]";
    orion::bre::feel::Lexer lexer;
    orion::bre::feel::Parser parser;
    const auto ast = parser.parse(lexer.tokenize(expression));
    const orion::bre::EvaluationContext context(cache);

    const std::size_t one_copy_bytes = bytes_allocated_by([&] { const nlohmann::json copy = scope; });
    nlohmann::json result;
    const std::size_t filter_bytes = bytes_allocated_by([&] { result = ast->evaluate(scope, context); });
    constexpr std::size_t allowed_copies = 3;
    if (!result.is_array() || result.size() != scope["outer"].size() || filter_bytes > allowed_copies * one_copy_bytes)
    {
        std::fprintf(stderr, "Nested index selector copied the scope per item: %zu bytes (one copy %zu)\n",
                     filter_bytes, one_copy_bytes);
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
    if (!verify_nested_index_selector_does_not_copy_scope_per_item(cache)) return 1;
    return 0;
}