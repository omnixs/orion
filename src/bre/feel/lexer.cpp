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

#include <orion/bre/feel/lexer.hpp>
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace orion::bre::feel {
    // Helper: Check if we're in a context where '-' should be unary (part of number)
    bool Lexer::is_unary_minus_context(const std::vector<Token>& tokens) const
    {
        if (tokens.empty()) {
            return true; // Start of expression
        }
        TokenType last_type = tokens.back().type;
        return (last_type == TokenType::OPERATOR ||
                last_type == TokenType::LPAREN ||
                last_type == TokenType::LBRACKET ||
                last_type == TokenType::COMMA);
    }

    // Helper: Check if current position starts a number token
    bool Lexer::starts_number_token(char current, const std::vector<Token>& tokens) const
    {
        // Regular digit
        if (std::isdigit(static_cast<unsigned char>(current))) {
            return true;
        }
        
        // Negative number: '-' followed by digit (e.g., -42)
        if (current == '-' && is_unary_minus_context(tokens) && 
            position_ + 1 < input_.length() && std::isdigit(static_cast<unsigned char>(input_[position_ + 1]))) {
            return true;
        }
        
        // Negative decimal: '-' followed by '.digit' (e.g., -.872)
        if (current == '-' && is_unary_minus_context(tokens) && 
            position_ + 2 < input_.length() && input_[position_ + 1] == '.' && 
            std::isdigit(static_cast<unsigned char>(input_[position_ + 2]))) {
            return true;
        }
        
        // Leading-dot decimal: '.' followed by digit (e.g., .872)
        if (current == '.' && position_ + 1 < input_.length() && 
            std::isdigit(static_cast<unsigned char>(input_[position_ + 1]))) {
            return true;
        }
        
        return false;
    }

    // Helper: Process single-character punctuation token
    void Lexer::process_punctuation(char current, std::vector<Token>& tokens)
    {
        auto prev_type = [&tokens]() -> TokenType {
            if (tokens.empty()) return TokenType::END_OF_INPUT;
            return tokens.back().type;
        };

        auto next_non_space = [this](size_t pos) -> char {
            size_t i = pos;
            while (i < input_.size() && std::isspace(static_cast<unsigned char>(input_[i])))
            {
                ++i;
            }
            if (i >= input_.size()) return '\0';
            return input_[i];
        };

        TokenType type;
        switch (current) {
            case '(': type = TokenType::LPAREN; break;
            case ')': type = TokenType::RPAREN; break;
            case '[':
            {
                type = TokenType::LBRACKET;
                const TokenType pt = prev_type();
                const bool prev_is_value =
                    pt == TokenType::NUMBER || pt == TokenType::IDENTIFIER || pt == TokenType::STRING ||
                    pt == TokenType::RPAREN || pt == TokenType::RBRACKET;
                const char nn = next_non_space(position_ + 1);
                const bool next_starts_postfix = (nn == '.' || nn == ',' || nn == ')' || nn == '}' || nn == '\0');
                // FEEL alias for open upper-exclusive bound: [a..b[
                if (prev_is_value && next_starts_postfix)
                {
                    type = TokenType::RPAREN;
                }
                break;
            }
            case ']':
            {
                type = TokenType::RBRACKET;
                const TokenType pt = prev_type();
                const bool prev_allows_open_range =
                    pt == TokenType::END_OF_INPUT || pt == TokenType::LPAREN || pt == TokenType::LBRACE ||
                    pt == TokenType::COMMA || pt == TokenType::COLON || pt == TokenType::OPERATOR ||
                    pt == TokenType::KEYWORD;
                const char nn = next_non_space(position_ + 1);
                const bool next_starts_value =
                    std::isalnum(static_cast<unsigned char>(nn)) || nn == '_' || nn == '"';
                // FEEL alias for open lower-exclusive bound: ]a..b]
                if (prev_allows_open_range && next_starts_value)
                {
                    // Of the token kinds allowed before the alias, only these keywords can end an operand.
                    const bool prev_is_value_keyword = pt == TokenType::KEYWORD &&
                        (tokens.back().text == "null" || tokens.back().text == "true" || tokens.back().text == "false");
                    if (!prev_is_value_keyword)
                    {
                        type = TokenType::LPAREN;
                    }
                }
                break;
            }
            case '{': type = TokenType::LBRACE; break;
            case '}': type = TokenType::RBRACE; break;
            case ',': type = TokenType::COMMA; break;
            case ':': type = TokenType::COLON; break;
            case '.':
                // Check for '..' (range operator)
                if (position_ + 1 < input_.size() && input_[position_ + 1] == '.') {
                    tokens.emplace_back(TokenType::DOTDOT, input_.substr(position_, 2), position_);
                    advance();
                    advance();
                    return;
                }
                type = TokenType::DOT;
                break;
            default: return; // Not punctuation
        }
        tokens.emplace_back(type, input_.substr(position_, 1), position_);
        advance();
    }

    std::vector<Token> Lexer::tokenize(std::string_view expression)
    {
        input_ = expression;
        position_ = 0;
        std::vector<Token> tokens;
        // Operator-dense expressions such as "1 + 7 * 2 - 3" average under
        // three characters per token, so a 4-chars-per-token guess regrows the
        // vector repeatedly on exactly the short expressions that are common.
        // Long expressions (large boxed contexts) average 7-8.5 characters per token, so
        // the short-expression guess would over-reserve them by ~2.5x; beyond ~370
        // characters the reserve grows at size / 6 instead (headroom over the measured
        // density, so the vector does not regrow; denser text regrows geometrically).
        tokens.reserve(std::min(expression.size() / 3 + 3, expression.size() / 6 + 64));

        while (position_ < input_.length())
        {
            skip_whitespace();
            
            if (position_ >= input_.length()) {
                break;
            }

            // Skip comments
            if (peek() == '/' && position_ + 1 < input_.length())
            {
                if (input_[position_ + 1] == '/')
                {
                    // Line comment: skip to end of line
                    while (position_ < input_.length() && input_[position_] != '\n')
                        position_++;
                    continue;
                }
                if (input_[position_ + 1] == '*')
                {
                    // Block comment: skip to */
                    position_ += 2;
                    while (position_ + 1 < input_.length() && !(input_[position_] == '*' && input_[position_ + 1] == '/'))
                        position_++;
                    if (position_ + 1 < input_.length()) position_ += 2; // skip */
                    continue;
                }
            }

            char current = peek();

            // Numbers (including negative and leading-dot decimals)
            if (starts_number_token(current, tokens))
            {
                tokens.push_back(tokenize_number());
            }
            // Strings
            else if (current == '"')
            {
                tokens.push_back(tokenize_string());
            }
            // Identifiers and keywords
            else if (std::isalpha(static_cast<unsigned char>(current)) || current == '_')
            {
                tokens.push_back(tokenize_identifier());
            }
            // Single-character punctuation
            else if (current == '(' || current == ')' || current == '[' || current == ']' ||
                     current == '{' || current == '}' || current == ',' || current == ':' || current == '.')
            {
                process_punctuation(current, tokens);
            }
            // Operators
            else if (current == '+' || current == '-' || current == '*' || current == '/' ||
                     current == '<' || current == '>' || current == '=' || current == '!')
            {
                tokens.push_back(tokenize_operator());
            }
            // At-literals: @"..." → parse as string value (temporal/duration literal)
            else if (current == '@' && position_ + 1 < input_.length() && input_[position_ + 1] == '"')
            {
                position_++; // skip '@'
                tokens.push_back(tokenize_string());
            }
            else
            {
                // Unknown character
                throw std::runtime_error(std::string("Unexpected character at position ") + 
                                         std::to_string(position_) + ": '" + current + "'");
            }
        }

        // Always end with END_OF_INPUT
        tokens.emplace_back(TokenType::END_OF_INPUT, std::string_view{}, position_);
        return tokens;
    }

    bool Lexer::is_keyword(std::string_view text) const
    {
        return text == "true" || text == "false" || text == "null" ||
               text == "and" || text == "or" || text == "not" ||
               text == "if" || text == "then" || text == "else" ||
               text == "in" || text == "for" || text == "some" || text == "every" ||
               text == "return" || text == "between" || text == "instance" || text == "of" ||
               text == "satisfies";
    }

    char Lexer::peek() const
    {
        if (position_ >= input_.length()) {
            return '\0';
        }
        return input_[position_];
    }

    char Lexer::advance()
    {
        if (position_ >= input_.length()) {
            return '\0';
        }
        return input_[position_++];
    }

    void Lexer::skip_whitespace()
    {
        while (position_ < input_.length() && std::isspace(static_cast<unsigned char>(input_[position_])))
        {
            position_++;
        }
    }

    Token Lexer::tokenize_number()
    {
        size_t start = position_;

        // Handle negative sign
        if (peek() == '-')
        {
            advance();
        }

        // Integer part (optional for leading-dot decimals like .872)
        while (std::isdigit(static_cast<unsigned char>(peek())))
        {
            advance();
        }

        // Decimal part - but NOT if it's a range operator (..)
        if (peek() == '.' && (position_ + 1 >= input_.length() || input_[position_ + 1] != '.'))
        {
            advance();
            while (std::isdigit(static_cast<unsigned char>(peek())))
            {
                advance();
            }
        }

        // Scientific notation (e.g., 1e-5, 2.5E+10)
        if (peek() == 'e' || peek() == 'E')
        {
            advance();
            if (peek() == '+' || peek() == '-')
            {
                advance();
            }
            while (std::isdigit(static_cast<unsigned char>(peek())))
            {
                advance();
            }
        }

        return Token(TokenType::NUMBER, input_.substr(start, position_ - start), start);
    }

    Token Lexer::tokenize_string()
    {
        size_t start = position_;

        // Opening quote
        if (peek() != '"')
        {
            throw std::runtime_error("Expected opening quote for string literal");
        }
        advance();

        // String content (with escape sequence support)
        while (peek() != '"' && peek() != '\0')
        {
            if (peek() == '\\')
            {
                advance(); // Skip backslash
                if (peek() != '\0')
                {
                    advance(); // Skip escaped character
                }
            }
            else
            {
                advance();
            }
        }

        // Closing quote
        if (peek() != '"')
        {
            throw std::runtime_error("Unterminated string literal");
        }
        advance();

        return Token(TokenType::STRING, input_.substr(start, position_ - start), start);
    }

    // Helper: Check if next character is an operator or punctuation
    bool Lexer::is_operator_or_punctuation(char chr) const
    {
        return chr == '+' || chr == '-' || chr == '*' || chr == '/' ||
               chr == '<' || chr == '>' || chr == '=' || chr == '!' ||
               chr == '(' || chr == ')' || chr == '[' || chr == ']' ||
               chr == ',' || chr == '.';
    }

    // Helper: Skip whitespace from given position and return first non-space position
    size_t Lexer::skip_whitespace_from(size_t pos) const
    {
        while (pos < input_.length() && std::isspace(static_cast<unsigned char>(input_[pos])))
        {
            pos++;
        }
        return pos;
    }

    // Helper: Extract next word starting from position
    std::string_view Lexer::extract_next_word(size_t pos) const
    {
        size_t start = pos;
        while (pos < input_.length() && 
               (std::isalnum(static_cast<unsigned char>(input_[pos])) || input_[pos] == '_'))
        {
            pos++;
        }
        return input_.substr(start, pos - start);
    }

    // Helper: Check if we should stop at current space
    bool Lexer::should_stop_at_space(std::string_view current_text) const
    {
        // Stop if current text is already a keyword
        if (is_keyword(current_text))
        {
            return true;
        }

        // Look ahead past whitespace
        size_t lookahead = skip_whitespace_from(position_ + 1);
        
        if (lookahead >= input_.length())
        {
            return true; // End of input
        }

        // Stop if next character is an operator or punctuation
        if (is_operator_or_punctuation(input_[lookahead]))
        {
            return true;
        }

        // Stop if next word is a keyword
        std::string_view next_word = extract_next_word(lookahead);
        if (!next_word.empty() && is_keyword(next_word))
        {
            return true;
        }

        return false; // Continue including spaces
    }

    // Helper: Trim trailing whitespace — returns adjusted end position
    size_t Lexer::trim_trailing_position(size_t start, size_t end) const
    {
        while (end > start && std::isspace(static_cast<unsigned char>(input_[end - 1])))
        {
            end--;
        }
        return end;
    }

    // Main tokenizer: Handle identifiers with potential spaces
    Token Lexer::tokenize_identifier()
    {
        size_t start = position_;

        // First character (letter or underscore)
        advance();

        // Subsequent characters (letters, digits, underscores, hyphens, spaces)
        // FEEL allows spaces in identifiers (e.g., "Full Name", "Monthly Salary")
        while (true)
        {
            const char ch = peek();

            const bool is_regular_ident_char =
                std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == ' ';

            // FEEL names may embed '-' (DMN 1.5 §10.3.1.2 additional name symbols). Only absorb it
            // when the next character starts a name segment; '-' before a digit stays subtraction
            // so unspaced arithmetic such as "Age-1" keeps working.
            bool is_hyphenated_segment = false;
            if (ch == '-')
            {
                const size_t next_pos = position_ + 1;
                if (next_pos < input_.length())
                {
                    const char next = input_[next_pos];
                    if (std::isalpha(static_cast<unsigned char>(next)) || next == '_')
                    {
                        is_hyphenated_segment = true;
                    }
                }
            }

            if (!is_regular_ident_char && !is_hyphenated_segment)
            {
                break;
            }

            // Check if we should stop at this space
            if (ch == ' ' && should_stop_at_space(input_.substr(start, position_ - start)))
            {
                break;
            }
            advance();
        }

        // Trim trailing spaces from identifier
        size_t end = trim_trailing_position(start, position_);
        std::string_view text = input_.substr(start, end - start);

        // Check if it's a keyword
        TokenType type = is_keyword(text) ? TokenType::KEYWORD : TokenType::IDENTIFIER;
        return Token(type, text, start);
    }

    Token Lexer::tokenize_operator()
    {
        size_t start = position_;

        char current = advance();

        // Two-character operators
        if (current == '*' && peek() == '*')
        {
            // Exponentiation **
            advance();
        }
        else if (current == '<' && peek() == '=')
        {
            // Less than or equal <=
            advance();
        }
        else if (current == '>' && peek() == '=')
        {
            // Greater than or equal >=
            advance();
        }
        else if (current == '!' && peek() == '=')
        {
            // Not equal !=
            advance();
        }
        else if (current == '=' && peek() == '=')
        {
            // Alternative equality ==  (treat as =)
            advance();
        }

        return Token(TokenType::OPERATOR, input_.substr(start, position_ - start), start);
    }
} // namespace orion::bre
