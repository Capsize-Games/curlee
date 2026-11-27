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
        std::cerr << "FAIL: missing " << what << " (expected to contain: '"
                  << needle << "')\n";
        std::exit(1);
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_repo_governance_tests <source-dir>\n";
        return 2;
    }

    const std::filesystem::path root = argv[1];

    // CODEOWNERS names the initial owner while transfer is undecided.
    const std::string owners = slurp(root / ".github/CODEOWNERS");
    expect_contains(owners, "*", "CODEOWNERS catch-all entry");
    expect_contains(owners, "@w4ffl35", "CODEOWNERS initial owner");

    // The canonical label set must carry the triage pipeline labels.
    const std::string labels = slurp(root / ".github/labels.yml");
    expect_contains(labels, "good first issue", "first-task label");
    expect_contains(labels, "status:ready", "ready-status label");
    expect_contains(labels, "area:", "area label family");
    expect_contains(labels, "governance-plan.md", "plan cross-reference");

    // The bounded-task form is the intake for the pipeline.
    const std::string form =
        slurp(root / ".github/ISSUE_TEMPLATE/bounded-task.yml");
    expect_contains(form, "Acceptance checks", "acceptance-checks field");

    // The plan records the open identity decision, the pipeline, the
    // label source, and the ninety-day measures from issue #248.
    const std::string plan = slurp(root / "docs/governance-plan.md");
    expect_contains(plan, "Capsize-Games/curlee",
                    "approved transfer destination");
    expect_contains(plan, "First contribution pipeline", "pipeline section");
    expect_contains(plan, "labels.yml", "canonical label source");
    expect_contains(plan, "Ninety-day measurement plan", "measures section");
    expect_contains(plan, "Contributors", "contributor measure");
    expect_contains(plan, "Real integration", "integration measure");
    expect_contains(plan, "PR throughput", "throughput measure");
    expect_contains(plan, "Onboarding", "onboarding measure");

    std::cout << "OK\n";
    return 0;
}
