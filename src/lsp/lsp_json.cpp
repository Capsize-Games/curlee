// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "lsp_json.h"

#include <cctype>
#include <cstdlib>

namespace curlee::lsp::json_detail
{

namespace
{

// Object delimiters named once, so the parser below never spells a bare
// brace literal.
constexpr char kObjectOpen = '{';
constexpr char kObjectClose = '}';

// Decodes one JSON string escape. Returns false for an unknown escape.
bool append_escape(char esc, std::string& out)
{
    switch (esc)
    {
    case '"':
        out.push_back('"');
        return true;
    case '\\':
        out.push_back('\\');
        return true;
    case '/':
        out.push_back('/');
        return true;
    case 'b':
        out.push_back('\b');
        return true;
    case 'f':
        out.push_back('\f');
        return true;
    case 'n':
        out.push_back('\n');
        return true;
    case 'r':
        out.push_back('\r');
        return true;
    case 't':
        out.push_back('\t');
        return true;
    default:
        return false;
    }
}

} // namespace

bool Json::is_null() const
{
    return std::holds_alternative<std::nullptr_t>(value);
}

bool Json::is_bool() const
{
    return std::holds_alternative<bool>(value);
}

bool Json::is_number() const
{
    return std::holds_alternative<double>(value);
}

bool Json::is_string() const
{
    return std::holds_alternative<std::string>(value);
}

bool Json::is_object() const
{
    return std::holds_alternative<Object>(value);
}

bool Json::is_array() const
{
    return std::holds_alternative<Array>(value);
}

const Json::Object* Json::as_object() const
{
    return std::get_if<Object>(&value);
}

const Json::Array* Json::as_array() const
{
    return std::get_if<Array>(&value);
}

const std::string* Json::as_string() const
{
    return std::get_if<std::string>(&value);
}

const double* Json::as_number() const
{
    return std::get_if<double>(&value);
}

bool JsonParser::eof() const
{
    return pos >= input.size();
}

void JsonParser::skip_ws()
{
    while (!eof() && std::isspace(static_cast<unsigned char>(input[pos])))
    {
        ++pos;
    }
}

bool JsonParser::consume(char expected)
{
    skip_ws();
    if (eof() || input[pos] != expected)
    {
        return false;
    }
    ++pos;
    return true;
}

std::optional<Json> JsonParser::parse_value()
{
    skip_ws();
    if (eof())
    {
        return std::nullopt;
    }
    const char c = input[pos];
    if (c == 'n' || c == 't' || c == 'f')
    {
        return parse_keyword(c);
    }
    if (c == '"')
    {
        return parse_string();
    }
    if (c == kObjectOpen)
    {
        return parse_object();
    }
    if (c == '[')
    {
        return parse_array();
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c)))
    {
        return parse_number();
    }
    return std::nullopt;
}

std::optional<Json> JsonParser::parse_keyword(char first)
{
    if (first == 'n')
    {
        return parse_token("null", Json{std::nullptr_t{}});
    }
    if (first == 't')
    {
        return parse_token("true", Json{true});
    }
    return parse_token("false", Json{false});
}

std::optional<Json> JsonParser::parse_token(std::string_view token, Json value)
{
    if (input.substr(pos, token.size()) != token)
    {
        return std::nullopt;
    }
    pos += token.size();
    return value;
}

std::optional<Json> JsonParser::parse_string()
{
    if (!consume('"'))
    {
        return std::nullopt;
    }
    std::string out;
    while (!eof())
    {
        const char c = input[pos++];
        if (c == '"')
        {
            return Json{out};
        }
        if (c == '\\')
        {
            if (eof())
            {
                return std::nullopt;
            }
            if (!append_escape(input[pos++], out))
            {
                return std::nullopt;
            }
        }
        else
        {
            out.push_back(c);
        }
    }
    return std::nullopt;
}

void JsonParser::scan_digits()
{
    while (!eof() && std::isdigit(static_cast<unsigned char>(input[pos])))
    {
        ++pos;
    }
}

void JsonParser::scan_fraction()
{
    if (eof() || input[pos] != '.')
    {
        return;
    }
    ++pos;
    scan_digits();
}

void JsonParser::scan_exponent()
{
    if (eof() || (input[pos] != 'e' && input[pos] != 'E'))
    {
        return;
    }
    ++pos;
    if (!eof() && (input[pos] == '+' || input[pos] == '-'))
    {
        ++pos;
    }
    scan_digits();
}

std::optional<Json> JsonParser::parse_number()
{
    skip_ws();
    const std::size_t start = pos;
    if (input[pos] == '-')
    {
        ++pos;
    }
    scan_digits();
    scan_fraction();
    scan_exponent();
    const std::string num(input.substr(start, pos - start));
    char* end_ptr = nullptr;
    const double value = std::strtod(num.c_str(), &end_ptr);
    if (end_ptr == num.c_str())
    {
        return std::nullopt;
    }
    return Json{value};
}

std::optional<Json> JsonParser::parse_array()
{
    if (!consume('['))
    {
        return std::nullopt;
    }
    Json::Array items;
    skip_ws();
    if (consume(']'))
    {
        return Json{items};
    }
    while (true)
    {
        auto value = parse_value();
        if (!value.has_value())
        {
            return std::nullopt;
        }
        items.push_back(std::move(*value));
        skip_ws();
        if (consume(']'))
        {
            break;
        }
        if (!consume(','))
        {
            return std::nullopt;
        }
    }
    return Json{items};
}

std::optional<Json> JsonParser::parse_object()
{
    if (!consume(kObjectOpen))
    {
        return std::nullopt;
    }
    Json::Object obj;
    skip_ws();
    if (consume(kObjectClose))
    {
        return Json{obj};
    }
    while (true)
    {
        auto key_val = parse_string();
        if (!key_val.has_value())
        {
            return std::nullopt;
        }
        const auto key = *key_val->as_string();
        if (!consume(':'))
        {
            return std::nullopt;
        }
        auto val = parse_value();
        if (!val.has_value())
        {
            return std::nullopt;
        }
        obj.emplace(key, std::move(*val));
        skip_ws();
        if (consume(kObjectClose))
        {
            break;
        }
        if (!consume(','))
        {
            return std::nullopt;
        }
    }
    return Json{obj};
}

std::optional<Json> parse_json(std::string_view input)
{
    JsonParser parser{input};
    auto result = parser.parse_value();
    if (!result.has_value())
    {
        return std::nullopt;
    }
    parser.skip_ws();
    if (!parser.eof())
    {
        return std::nullopt;
    }
    return result;
}

std::optional<std::string> json_get_string(const Json::Object& obj,
                                           const std::string& key)
{
    const auto it = obj.find(key);
    if (it == obj.end() || !it->second.is_string())
    {
        return std::nullopt;
    }
    return *it->second.as_string();
}

std::optional<double> json_get_number(const Json::Object& obj,
                                      const std::string& key)
{
    const auto it = obj.find(key);
    if (it == obj.end() || !it->second.is_number())
    {
        return std::nullopt;
    }
    return *it->second.as_number();
}

std::optional<Json> json_get_object(const Json::Object& obj,
                                    const std::string& key)
{
    const auto it = obj.find(key);
    if (it == obj.end() || !it->second.is_object())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<Json> json_get_array(const Json::Object& obj,
                                   const std::string& key)
{
    const auto it = obj.find(key);
    if (it == obj.end() || !it->second.is_array())
    {
        return std::nullopt;
    }
    return it->second;
}

} // namespace curlee::lsp::json_detail
