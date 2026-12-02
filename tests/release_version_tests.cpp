// SPDX-License-Identifier: Apache-2.0
// Release-version drift guard for issue #387: the newest CHANGELOG
// entry must match the CMake project version, so version drift like
// 1.10.1-vs-1.11.0 fails the suite instead of shipping silently.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace
{

int failures = 0;

void check(bool ok, const std::string& name)
{
    if (ok)
    {
        return;
    }
    ++failures;
    std::cerr << "FAIL: " << name << "\n";
}

bool is_digits(const std::string& s)
{
    if (s.empty())
    {
        return false;
    }
    for (char c : s)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
    }
    return true;
}

bool is_version_token(const std::string& s)
{
    std::istringstream parts(s);
    std::string part;
    int count = 0;
    while (std::getline(parts, part, '.'))
    {
        if (!is_digits(part))
        {
            return false;
        }
        ++count;
    }
    return count == 3;
}

std::string trim_left(const std::string& s)
{
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos)
    {
        return "";
    }
    return s.substr(first);
}

std::optional<std::string> parse_cmake_version(
    const std::string& text)
{
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        if (line.find("project(") == std::string::npos)
        {
            continue;
        }
        const auto vpos = line.find("VERSION");
        if (vpos == std::string::npos)
        {
            continue;
        }
        std::string rest = trim_left(line.substr(vpos + 7));
        const auto end = rest.find_first_of(" \t)");
        const std::string token = rest.substr(0, end);
        if (!is_version_token(token))
        {
            return std::nullopt;
        }
        return token;
    }
    return std::nullopt;
}

std::optional<std::string> parse_changelog_newest(
    const std::string& text)
{
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        if (line.rfind("## [", 0) != 0)
        {
            continue;
        }
        const auto end = line.find(']', 4);
        if (end == std::string::npos)
        {
            return std::nullopt;
        }
        const std::string token = line.substr(4, end - 4);
        if (!is_version_token(token))
        {
            return std::nullopt;
        }
        return token;
    }
    return std::nullopt;
}

std::optional<std::string> slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void happy_parses_release_versions()
{
    const std::string cmake =
        "cmake_minimum_required(VERSION 3.23)\n"
        "\n"
        "project(curlee VERSION 1.11.0 LANGUAGES C CXX)\n";
    check(parse_cmake_version(cmake) == "1.11.0",
          "happy cmake version parses");
    const std::string log =
        "# Changelog\n\n## [1.11.0] - 2026-12-01\n";
    check(parse_changelog_newest(log) == "1.11.0",
          "happy changelog newest parses");
}

void happy_ignores_leading_content()
{
    const std::string cmake =
        "# comment\nset(X 1)\n"
        "project(curlee VERSION 2.0.1 LANGUAGES C CXX)\n";
    check(parse_cmake_version(cmake) == "2.0.1",
          "happy cmake version after comments");
    const std::string log =
        "# Changelog\nintro\n\n## [1.10.1] - 2026-11-29\n"
        "\n## [1.10.0] - 2026-11-29\n";
    check(parse_changelog_newest(log) == "1.10.1",
          "happy changelog picks newest entry");
}

void sad_missing_versions()
{
    check(!parse_cmake_version("").has_value(),
          "sad empty cmake has no version");
    check(!parse_cmake_version("project(curlee LANGUAGES C CXX)\n")
              .has_value(),
          "sad cmake without VERSION has none");
    check(!parse_changelog_newest("").has_value(),
          "sad empty changelog has no version");
    check(!parse_changelog_newest("# Changelog\nno entries\n")
              .has_value(),
          "sad changelog without entries has none");
}

void bad_malformed_versions()
{
    check(!parse_cmake_version("project(curlee VERSION 1.11)\n")
              .has_value(),
          "bad two-part cmake version rejected");
    check(!parse_cmake_version("project(curlee VERSION 1.2.3.4)\n")
              .has_value(),
          "bad four-part cmake version rejected");
    check(!parse_cmake_version("project(curlee VERSION abc)\n")
              .has_value(),
          "bad non-numeric cmake version rejected");
    check(!parse_changelog_newest("## [unreleased]\n").has_value(),
          "bad unbracketed changelog entry rejected");
    check(!parse_changelog_newest("## [1.11]\n").has_value(),
          "bad two-part changelog entry rejected");
    check(!parse_changelog_newest("## [1.11.0\n").has_value(),
          "bad unterminated changelog entry rejected");
}

void drift_guard_matches_repo(const char* root_arg)
{
    const fs::path root(root_arg);
    const auto cmake_text = slurp(root / "CMakeLists.txt");
    const auto log_text = slurp(root / "CHANGELOG.md");
    check(cmake_text.has_value(), "repo CMakeLists.txt readable");
    check(log_text.has_value(), "repo CHANGELOG.md readable");
    if (!cmake_text.has_value() || !log_text.has_value())
    {
        return;
    }
    const auto cmake_version = parse_cmake_version(*cmake_text);
    const auto log_version = parse_changelog_newest(*log_text);
    check(cmake_version.has_value(), "repo cmake version parses");
    check(log_version.has_value(), "repo changelog newest parses");
    if (!cmake_version.has_value() || !log_version.has_value())
    {
        return;
    }
    if (cmake_version != log_version)
    {
        std::cerr << "version drift: CMakeLists=" << *cmake_version
                  << " CHANGELOG=" << *log_version << "\n";
    }
    check(cmake_version == log_version, "repo versions agree");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_release_version_tests <repo-root>\n";
        return 1;
    }
    happy_parses_release_versions();
    happy_ignores_leading_content();
    sad_missing_versions();
    bad_malformed_versions();
    drift_guard_matches_repo(argv[1]);
    if (failures != 0)
    {
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
