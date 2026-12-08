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

#include <orion/bre/feel/regex_cache.hpp>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#include <mutex>

namespace orion::bre::feel {

    // CompiledRegex implementation
    //
    // PCRE2 is used for runtime/dynamic regex patterns in FEEL matches() function.
    // Key advantages over CTRE dynamic mode:
    // - JIT compilation to native machine code (~20% faster than std::regex)
    // - LRU caching prevents recompilation of frequently used patterns
    // - Better resource management for compiled code (explicit RAII handles)
    // - Full Perl-compatible syntax and robust Unicode support
    //
    // For compile-time/fixed patterns, see CTRE usage in:
    // - src/bre/feel/unary.cpp (comparison operators, range patterns)
    // - src/bre/feel/types.cpp (date/time parsing)
    // - src/bre/bkm_manager.cpp (BKM function call parsing)
    
    CompiledRegex::CompiledRegex(pcre2_real_code_8* code)
        : code_(code)
        , match_data_(nullptr)
    {
    }

    CompiledRegex::CompiledRegex(CompiledRegex&& other) noexcept
        : code_(other.code_)
        , match_data_(other.match_data_)
    {
        other.code_ = nullptr;
        other.match_data_ = nullptr;
    }

    CompiledRegex& CompiledRegex::operator=(CompiledRegex&& other) noexcept
    {
        if (this != &other) {
            if (code_) {
                pcre2_code_free(code_);
            }
            if (match_data_) {
                pcre2_match_data_free(match_data_);
            }
            
            code_ = other.code_;
            match_data_ = other.match_data_;
            
            other.code_ = nullptr;
            other.match_data_ = nullptr;
        }
        return *this;
    }

    CompiledRegex::~CompiledRegex()
    {
        if (code_) {
            pcre2_code_free(code_);
        }
        if (match_data_) {
            pcre2_match_data_free(match_data_);
        }
    }

    std::optional<CompiledRegex> CompiledRegex::compile(std::string_view pattern, std::string_view flags)
    {
        int error_code = 0;
        PCRE2_SIZE error_offset = 0;

        // Parse PCRE2 flags from DMN flags string
        uint32_t pcre2_options = 0;
        for (char flag : flags) {
            switch (flag) {
                case 'i': pcre2_options |= PCRE2_CASELESS; break;
                case 'm': pcre2_options |= PCRE2_MULTILINE; break;
                case 's': pcre2_options |= PCRE2_DOTALL; break;
                case 'x': pcre2_options |= PCRE2_EXTENDED; break;
                default:
                    // Invalid flag - return null per DMN spec
                    return std::nullopt;
            }
        }

        // XPath 2.0 regex semantics (which DMN inherits) treat both CR and LF as
        // line terminators, so '.' must not match either unless the 's' flag is
        // given. PCRE2's default convention only excludes LF. The newline
        // convention is part of the compile context, not the options bitmask.
        pcre2_compile_context* compile_context = pcre2_compile_context_create(nullptr);
        if (compile_context) {
            pcre2_set_newline(compile_context, PCRE2_NEWLINE_ANYCRLF);
        }

        pcre2_code* code = pcre2_compile(
            reinterpret_cast<PCRE2_SPTR>(pattern.data()),
            pattern.size(),
            pcre2_options,
            &error_code,
            &error_offset,
            compile_context
        );

        if (compile_context) {
            pcre2_compile_context_free(compile_context);
        }

        if (!code) {
            // Compilation failed - invalid pattern
            return std::nullopt;
        }

        return CompiledRegex(code);
    }

    bool CompiledRegex::matches(std::string_view input) const
    {
        if (!code_) {
            return false;
        }

        // Lazy initialize match_data
        if (!match_data_) {
            match_data_ = pcre2_match_data_create_from_pattern(code_, nullptr);
            if (!match_data_) {
                return false;
            }
        }

        int rc = pcre2_match(
            code_,
            reinterpret_cast<PCRE2_SPTR>(input.data()),
            input.size(),
            0, // start offset
            0, // XPath/DMN spec: partial match (substring search) - see W3C XPath fn:matches
            match_data_,
            nullptr // use default match context
        );

        // rc >= 0 means match found (rc is number of capturing groups + 1)
        // Per XPath spec: "returns true if input or SOME SUBSTRING matches"
        // DMN 1.5 Section 10.3.4.3 delegates to XQuery/XPath semantics
        return rc >= 0;
    }

    std::optional<std::string> CompiledRegex::replace_all(std::string_view input,
                                                          std::string_view replacement) const
    {
        if (!code_) {
            return std::nullopt;
        }

        // Start with a generous buffer; grow once if PCRE2 reports it is too small.
        std::string output;
        PCRE2_SIZE output_length = input.size() + replacement.size() + 64;
        output.resize(output_length);

        // GLOBAL: replace every occurrence, as DMN's replace() requires.
        // UNSET_EMPTY: a reference to a group that did not participate in the
        // match expands to the empty string rather than failing, which is the
        // XPath fn:replace behaviour (e.g. replace("abcd", "(ab)|(a)", "[1=$1][2=$2]")).
        const uint32_t options = PCRE2_SUBSTITUTE_GLOBAL | PCRE2_SUBSTITUTE_UNSET_EMPTY;

        int rc = pcre2_substitute(
            code_,
            reinterpret_cast<PCRE2_SPTR>(input.data()),
            input.size(),
            0,       // start offset
            options,
            nullptr, // match data (allocated internally)
            nullptr, // default match context
            reinterpret_cast<PCRE2_SPTR>(replacement.data()),
            replacement.size(),
            reinterpret_cast<PCRE2_UCHAR*>(output.data()),
            &output_length
        );

        if (rc == PCRE2_ERROR_NOMEMORY) {
            // output_length now holds the required size (including the terminator)
            output.resize(output_length);
            rc = pcre2_substitute(
                code_,
                reinterpret_cast<PCRE2_SPTR>(input.data()),
                input.size(),
                0,
                options,
                nullptr,
                nullptr,
                reinterpret_cast<PCRE2_SPTR>(replacement.data()),
                replacement.size(),
                reinterpret_cast<PCRE2_UCHAR*>(output.data()),
                &output_length
            );
        }

        if (rc < 0) {
            return std::nullopt;
        }

        output.resize(output_length);
        return output;
    }

    // RegexCache implementation
    
    RegexCache::RegexCache(size_t max_size)
        : max_size_(max_size)
    {
    }

    bool RegexCache::touch_if_cached(const std::string& key)
    {
        {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            const auto it = cache_.find(key);
            if (it == cache_.end()) {
                return false;
            }
            if (it->second.second == access_order_.begin()) {
                return true; // Already the most recently used entry
            }
        }

        // LRU order is only a heuristic: under contention keep the current order instead of
        // serializing every cache hit behind an exclusive lock.
        std::unique_lock<std::shared_mutex> lock(mutex_, std::try_to_lock);
        if (lock.owns_lock()) {
            if (const auto it = cache_.find(key); it != cache_.end()) {
                access_order_.splice(access_order_.begin(), access_order_, it->second.second);
            }
        }
        return true;
    }

    void RegexCache::insert_if_absent(const std::string& key, CompiledRegex copy)
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        if (cache_.contains(key)) {
            return; // Another thread cached it between our lookup and now
        }
        if (cache_.size() >= max_size_) {
            evict_lru();
        }

        access_order_.push_front(key);
        try {
            cache_.emplace(key, std::make_pair(std::move(copy), access_order_.begin()));
        } catch (...) {
            access_order_.pop_front();
            throw;
        }
    }

    std::optional<CompiledRegex> RegexCache::get_or_compile(std::string_view pattern, std::string_view flags)
    {
        // Create cache key from pattern + flags (flags affect compilation)
        std::string pattern_key(pattern);
        pattern_key += "\0"; // Null separator
        pattern_key += flags;

        // CompiledRegex is move-only, so the cache cannot hand out its stored copy:
        // every caller receives its own freshly compiled regex
        auto compiled = CompiledRegex::compile(pattern, flags);
        if (!compiled) {
            // Invalid pattern or invalid flags
            return std::nullopt;
        }

        if (!touch_if_cached(pattern_key)) {
            // Compile the cache's copy outside the lock
            if (auto copy = CompiledRegex::compile(pattern, flags)) {
                insert_if_absent(pattern_key, std::move(*copy));
            }
        }
        return compiled;
    }

    void RegexCache::evict_lru()
    {
        // Assumes mutex is already held
        if (access_order_.empty()) {
            return;
        }
        
        // Remove least recently used (back of list)
        std::string lru_key = access_order_.back();
        access_order_.pop_back();
        cache_.erase(lru_key);
    }

    void RegexCache::clear()
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        cache_.clear();
        access_order_.clear();
    }

    size_t RegexCache::size() const
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return cache_.size();
    }

    // Instance method for warming up regex cache
    void RegexCache::warmup()
    {
        // Warm up PCRE2 with realistic patterns that exercise common features
        // This reduces first-use latency and initializes PCRE2 internal structures
        
        // Pattern exercises:
        // - Character classes: [0-9], [A-Za-z]
        // - Quantifiers: {2,4}, +, *
        // - Anchors: ^, $, \b
        // - Alternation: |
        // - Escape sequences: \d, \w, \s
        const char* warmup_patterns[] = {
            "[0-9]{2,4}",           // Digits with quantifier
            "^[A-Za-z]+$",          // Letters with anchors
            "\\d+\\.\\d+",            // Floating point numbers
            "\\b\\w+\\b",            // Word boundaries
            "(true|false|null)",   // Alternation with groups
        };
        
        const char* warmup_inputs[] = {
            "123",
            "abc",
            "3.14",
            "word",
            "true",
        };
        
        // Compile and match each pattern to initialize PCRE2
        for (size_t i = 0; i < 5; ++i) {
            auto pattern = CompiledRegex::compile(warmup_patterns[i]);
            if (pattern) {
                [[maybe_unused]] bool result = pattern->matches(warmup_inputs[i]);
            }
        }
        
        // Also add one pattern to this cache instance
        [[maybe_unused]] auto cached = get_or_compile("[0-9]+");
    }

} // namespace orion::bre::feel
