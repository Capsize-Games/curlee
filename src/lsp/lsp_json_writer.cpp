// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "lsp_json.h"

#include <algorithm>
#include <cstddef>
#include <sstream>

namespace curlee::lsp::json_detail
{

namespace
{

std::string serialize_number(double value)
{
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

std::string serialize_array(const Json::Array& arr)
{
    std::string out = "[";
    for (std::size_t i = 0; i < arr.size(); ++i)
    {
        if (i > 0)
        {
            out += ',';
        }
        out += json_serialize(arr[i]);
    }
    out += "]";
    return out;
} // GCOVR_EXCL_LINE: non-code closing brace

std::string serialize_object(const Json::Object& obj)
{
    std::vector<std::string> keys;
    keys.reserve(obj.size());
    for (const auto& [key, _] : obj)
    {
        keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());

    std::string out = "{";
    bool first = true;
    for (const auto& key : keys)
    {
        if (!first)
        {
            out += ',';
        }
        first = false;
        out += "\"" + json_escape(key) + "\":" + json_serialize(obj.at(key));
    }
    out += "}";
    return out;
}

} // namespace

std::string json_escape(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input)
    {
        switch (c)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
} // GCOVR_EXCL_LINE

std::string json_serialize(const Json& value)
{
    if (value.is_null())
    {
        return "null";
    }
    if (value.is_bool())
    {
        return std::get<bool>(value.value) ? "true" : "false";
    }
    if (value.is_number())
    {
        return serialize_number(std::get<double>(value.value));
    }
    if (value.is_string())
    {
        return "\"" + json_escape(*value.as_string()) + "\"";
    }
    if (value.is_array())
    {
        return serialize_array(*value.as_array());
    }
    return serialize_object(*value.as_object());
} // GCOVR_EXCL_LINE

} // namespace curlee::lsp::json_detail
