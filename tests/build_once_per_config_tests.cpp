// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Guards GitHub issue #334 (build once per configuration): the LSP JSON
// layer and the shared frontend subset must be compiled once per
// configuration in object libraries, not once per executable. Fuzz targets
// keep their own sources because they need sanitizer flags.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("cannot open " + path.string());
    }
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

static void expect_has(const std::string& body,
                       const std::string& needle,
                       const std::string& what)
{
    if (body.find(needle) == std::string::npos)
    {
        fail("expected " + what + " (missing: " + needle + ")");
    }
}

static int count_occurrences(const std::string& body,
                             const std::string& needle)
{
    int count = 0;
    std::string::size_type pos = 0;
    while ((pos = body.find(needle, pos)) != std::string::npos)
    {
        ++count;
        pos += needle.size();
    }
    return count;
}

static void expect_count(const std::string& body,
                         const std::string& needle,
                         int expected,
                         const std::string& what)
{
    const int found = count_occurrences(body, needle);
    if (found != expected)
    {
        fail(what + " (expected " + std::to_string(expected) +
             " occurrences of '" + needle + "', found " +
             std::to_string(found) + ")");
    }
}

static std::string block_for(const std::string& body,
                             const std::string& target)
{
    const std::string marker = "add_executable(" + target + "\n";
    const std::string::size_type start = body.find(marker);
    if (start == std::string::npos)
    {
        fail("missing add_executable block for " + target);
    }
    const std::string::size_type end = body.find("\n)", start);
    if (end == std::string::npos)
    {
        fail("unterminated add_executable block for " + target);
    }
    return body.substr(start, end - start);
}

static void expect_block_has(const std::string& block,
                             const std::string& target,
                             const std::string& needle,
                             const std::string& what)
{
    if (block.find(needle) == std::string::npos)
    {
        fail(target + " must carry " + what + " (missing: " + needle +
             ")");
    }
}

static void expect_block_absent(const std::string& block,
                                const std::string& target,
                                const std::string& needle,
                                const std::string& what)
{
    if (block.find(needle) != std::string::npos)
    {
        fail(target + " must not list " + what + " (found: " + needle +
             ")");
    }
}

static void check_json_target(const std::string& body,
                              const std::string& target)
{
    const std::string block = block_for(body, target);
    expect_block_has(block, target, "${CURLEE_LSP_JSON_OBJECTS}",
                      "JSON objects");
    expect_block_absent(block, target, "${CURLEE_LSP_JSON_SOURCES}",
                         "direct JSON sources");
    expect_block_absent(block, target, "src/lsp/lsp_json",
                         "literal JSON source");
    expect_has(body, "curlee_add_build_info(" + target,
               target + " build info");
}

static void check_frontend_target(const std::string& body,
                                  const std::string& target)
{
    const std::string block = block_for(body, target);
    expect_block_has(block, target, "${CURLEE_LSP_FRONTEND_OBJECTS}",
                      "frontend objects");
    expect_block_absent(block, target, "${CURLEE_LSP_FRONTEND_SOURCES}",
                         "direct frontend list");
}

static void check_compiler_only_target(const std::string& body,
                                       const std::string& target)
{
    const std::string block = block_for(body, target);
    expect_block_absent(block, target, "${CURLEE_LSP_FRONTEND_OBJECTS}",
                         "frontend objects");
    expect_block_has(block, target, "${CURLEE_COMPILER_SOURCES}",
                      "compiler objects");
}

static void check_object_libraries(const std::string& body)
{
    expect_has(body, "add_library(curlee_lsp_json_objects OBJECT",
               "JSON object library");
    expect_has(body, "add_library(curlee_lsp_frontend_objects OBJECT",
               "frontend object library");
    expect_has(body, "set(CURLEE_LSP_FRONTEND_SOURCES",
               "frontend source list");
    expect_has(body, "set(CURLEE_LSP_JSON_OBJECTS",
               "JSON objects alias");
    expect_has(body, "set(CURLEE_LSP_FRONTEND_OBJECTS",
               "frontend objects alias");
    expect_count(body, "${CURLEE_LSP_JSON_SOURCES}", 1,
                 "direct JSON source uses");
    expect_count(body, "${CURLEE_LSP_FRONTEND_SOURCES}", 1,
                 "direct frontend source uses");
}

static void check_all_json_targets(const std::string& body)
{
    const std::vector<std::string> targets = {
        "curlee_lsp",
        "curlee_lsp_internal_tests",
        "curlee_lsp_internal_added_tests",
        "curlee_lsp_gap_tests",
        "curlee_lsp_internal_cov2_tests",
        "curlee_lsp_internal_cov3_tests",
        "curlee_coverage_r9_tests",
        "curlee_coverage_r10_lsp_tests",
    };
    for (const auto& target : targets)
    {
        check_json_target(body, target);
    }
}

static void check_all_frontend_targets(const std::string& body)
{
    const std::vector<std::string> targets = {
        "curlee_lsp",
        "curlee_lsp_internal_tests",
        "curlee_lsp_internal_added_tests",
        "curlee_lsp_internal_cov2_tests",
        "curlee_lsp_internal_cov3_tests",
    };
    for (const auto& target : targets)
    {
        check_frontend_target(body, target);
    }
}

static void check_all_compiler_only_targets(const std::string& body)
{
    const std::vector<std::string> targets = {
        "curlee_lsp_gap_tests",
        "curlee_coverage_r9_tests",
        "curlee_coverage_r10_lsp_tests",
    };
    for (const auto& target : targets)
    {
        check_compiler_only_target(body, target);
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: build_once_per_config_tests <source-dir>\n";
        return 2;
    }
    const std::string body = slurp(fs::path(argv[1]) / "CMakeLists.txt");
    check_object_libraries(body);
    check_all_json_targets(body);
    check_all_frontend_targets(body);
    check_all_compiler_only_targets(body);
    std::cout << "OK\n";
    return 0;
}
