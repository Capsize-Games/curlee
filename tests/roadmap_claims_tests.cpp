// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("failed to open file: " + path.string());
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const char* what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        std::cerr << "FAIL: missing " << what << " (expected: '"
                  << needle << "')\n";
        std::exit(1);
    }
}

static void expect_not_contains(const std::string& haystack,
                                const std::string& needle, const char* what)
{
    if (haystack.find(needle) != std::string::npos)
    {
        std::cerr << "FAIL: contains stale " << what << " (unexpected: '"
                  << needle << "')\n";
        std::exit(1);
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_roadmap_claims_tests "
                     "<path-to-verification-roadmap.md>\n";
        return 2;
    }

    const std::filesystem::path roadmap_path = argv[1];
    const std::string roadmap = slurp(roadmap_path);

    // Issue #243 decision anchors. The roadmap must record the selected
    // use case, the deferred candidate, the ordered backlog, and the
    // normative scope-rules page.
    expect_contains(roadmap, "issues/243", "issue 243 decision anchor");
    expect_contains(roadmap, "Selected use case", "use-case selection");
    expect_contains(roadmap, "JOE OS", "selected kernel/driver target");
    expect_contains(roadmap, "verified agent actions", "deferred candidate");
    expect_contains(roadmap, "Verification-Scope.md", "scope rules link");
    expect_contains(roadmap, "issues/317", "landed frame-clause backlog");
    expect_contains(roadmap, "issues/338", "landed overflow backlog");
    expect_contains(roadmap, "issues/265", "cross-module backlog anchor");
    expect_contains(roadmap, "issues/339", "deferred heap backlog anchor");
    expect_contains(roadmap, "issues/345", "deferred isolation backlog");

    // Issue #294: issues #263/#264/#265/#312 have landed, so the roadmap
    // must not present them as open or future work.
    expect_not_contains(roadmap, "Their open status", "landed-issues open-status caveat");
    expect_not_contains(roadmap, "remain separate work recorded in",
                         "landed-issues separate-work phrasing");

    std::cout << "OK\n";
    return 0;
}
