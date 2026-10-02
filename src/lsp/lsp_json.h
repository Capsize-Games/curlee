// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal JSON reader/writer for the LSP server, split out of lsp.cpp.
// Definitions live in lsp_json.cpp.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace curlee::lsp::json_detail
{

struct Json
{
    using Object = std::unordered_map<std::string, Json>;
    using Array = std::vector<Json>;

    std::variant<std::nullptr_t, bool, double, std::string, Object, Array>
        value;

    [[nodiscard]] bool is_null() const;
    [[nodiscard]] bool is_bool() const;
    [[nodiscard]] bool is_number() const;
    [[nodiscard]] bool is_string() const;
    [[nodiscard]] bool is_object() const;
    [[nodiscard]] bool is_array() const;

    [[nodiscard]] const Object* as_object() const;
    [[nodiscard]] const Array* as_array() const;
    [[nodiscard]] const std::string* as_string() const;
    [[nodiscard]] const double* as_number() const;
};

struct JsonParser
{
    std::string_view input;
    std::size_t pos = 0;

    [[nodiscard]] bool eof() const;

    void skip_ws();
    bool consume(char expected);

    std::optional<Json> parse_value();
    std::optional<Json> parse_string();
    std::optional<Json> parse_number();
    std::optional<Json> parse_array();
    std::optional<Json> parse_object();

  private:
    std::optional<Json> parse_keyword(char first);
    std::optional<Json> parse_token(std::string_view token, Json value);

    // Number scanning: integer, fractional and exponent parts.
    void scan_digits();
    void scan_fraction();
    void scan_exponent();
};

std::string json_escape(std::string_view input);

std::string json_serialize(const Json& value);

std::optional<Json> parse_json(std::string_view input);

std::optional<std::string> json_get_string(const Json::Object& obj,
                                           const std::string& key);

std::optional<double> json_get_number(const Json::Object& obj,
                                      const std::string& key);

std::optional<Json> json_get_object(const Json::Object& obj,
                                    const std::string& key);

std::optional<Json> json_get_array(const Json::Object& obj,
                                   const std::string& key);

} // namespace curlee::lsp::json_detail
