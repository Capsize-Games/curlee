// SPDX-License-Identifier: Apache-2.0
//
// Track D (hosted-exe IO phase-2): CLI-level tests for
// `curlee build --target hosted-c`.
//
// Happy path per IO builtin (emitted C contains the runtime call and
// the baked `int main`), sad path per builtin (missing capability at
// build time), bad path (hostile builtins, bad flags), plus unit
// tests for the hosted runtime's pure helpers.
#include <curlee/cli/cli.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "cli_harness.h"

static fs::path fresh_dir(const std::string& tag)
{
    const auto dir = temp_path("curlee_hosted_io_" + tag + "_" +
                               std::to_string(std::chrono::steady_clock::now()
                                                  .time_since_epoch()
                                                  .count()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    return dir;
}

// Runs: curlee build --target hosted-c [--cap c]... [--seed s] -o -
// <src>. Uses the `--cap=`/`--seed=` spellings when eq_forms holds.
static int build_hosted(const fs::path& src,
                        const std::vector<std::string>& caps,
                        const std::optional<std::uint64_t>& seed,
                        bool eq_forms, std::string& out, std::string& err)
{
    std::vector<std::string> argv = {"curlee", "build", "--target",
                                     "hosted-c"};
    for (const auto& c : caps)
    {
        if (eq_forms)
        {
            argv.push_back("--cap=" + c);
        }
        else
        {
            argv.push_back("--cap");
            argv.push_back(c);
        }
    }
    if (seed.has_value())
    {
        if (eq_forms)
        {
            argv.push_back("--seed=" + std::to_string(*seed));
        }
        else
        {
            argv.push_back("--seed");
            argv.push_back(std::to_string(*seed));
        }
    }
    argv.push_back("-o");
    argv.push_back("-");
    argv.push_back(src.string());
    return run_cli_capture(argv, out, err);
}

static void expect_hosted_ok(const fs::path& dir, const std::string& name,
                             const std::string& src,
                             const std::vector<std::string>& caps,
                             const std::optional<std::uint64_t>& seed,
                             const std::vector<std::string>& needles,
                             bool eq_forms = false)
{
    write_text_file(dir / name, src);
    std::string out;
    std::string err;
    const int rc = build_hosted(dir / name, caps, seed, eq_forms, out, err);
    if (rc != 0)
    {
        fail("expected hosted build to succeed for " + name + ":\n" + err);
    }
    expect_contains(out, "int main(void)", "hosted main wrapper");
    for (const auto& needle : needles)
    {
        expect_contains(out, needle, "hosted C for " + name);
    }
}

static void expect_hosted_fail(const fs::path& dir, const std::string& name,
                               const std::string& src,
                               const std::vector<std::string>& caps,
                               const std::optional<std::uint64_t>& seed,
                               const std::vector<std::string>& needles)
{
    write_text_file(dir / name, src);
    std::string out;
    std::string err;
    const int rc = build_hosted(dir / name, caps, seed, false, out, err);
    if (rc == 0)
    {
        fail("expected hosted build to fail for " + name + ":\n" + out);
    }
    if (out.find("curlee_") != std::string::npos)
    {
        fail("expected no C output for failing build " + name);
    }
    for (const auto& needle : needles)
    {
        expect_contains(err, needle, "hosted diagnostic for " + name);
    }
}

static void check_print_all()
{
    const fs::path dir = fresh_dir("print");
    expect_hosted_ok(dir, "main.curlee",
                     "fn main(out: cap io.stdout) -> Unit {\n"
                     "  print(40 + 2);\n"
                     "  print(1 == 1);\n"
                     "  print(\"hi\");\n"
                     "  return;\n"
                     "}\n",
                     {"io.stdout"}, std::nullopt,
                     {"curlee_print_int((40 + 2))",
                      "curlee_print_bool((1 == 1))",
                      "curlee_print_str(",
                      "curlee_hosted_init(\"io.stdout\", 0, 0ULL)"});
}

static void check_strings()
{
    const fs::path dir = fresh_dir("strings");
    expect_hosted_ok(
        dir, "main.curlee",
        "struct Greet { text: String; n: Int; }\n"
        "fn shout(g: Greet, out: cap io.stdout) -> String {\n"
        "  print(g.text);\n"
        "  return g.text + \"!\";\n"
        "}\n"
        "fn main(out: cap io.stdout) -> Unit {\n"
        "  let g: Greet = Greet { text: \"hey\", n: 3 };\n"
        "  print(shout(g, out));\n"
        "  return;\n"
        "}\n",
        {"io.stdout"}, std::nullopt,
        {"curlee_str text;", "curlee_str_concat(",
         "curlee_shout(curlee_Greet g)",
         "curlee_str_from_cstr(\"hey\")"});
}

static void check_read_line()
{
    const fs::path dir = fresh_dir("readline");
    expect_hosted_ok(dir, "main.curlee",
                     "fn main(input: cap io.stdin, out: cap io.stdout) "
                     "-> Unit {\n"
                     "  let line: String = __read_line(input);\n"
                     "  print(line);\n"
                     "  return;\n"
                     "}\n",
                     {"io.stdin", "io.stdout"}, std::nullopt,
                     {"curlee_str line = curlee_read_line();"});
}

static void check_fs()
{
    const fs::path dir = fresh_dir("fs");
    expect_hosted_ok(
        dir, "main.curlee",
        "fn main(r: cap fs.read, w: cap fs.write, out: cap io.stdout) "
        "-> Unit {\n"
        "  __fs_write_text(\"data.txt\", \"payload-123\", w);\n"
        "  let back: String = __fs_read_text(\"data.txt\", r);\n"
        "  print(back);\n"
        "  return;\n"
        "}\n",
        {"fs.read", "fs.write", "io.stdout"}, std::nullopt,
        {"curlee_fs_write_text(", "curlee_fs_read_text("});
}

static void check_tty()
{
    const fs::path dir = fresh_dir("tty");
    expect_hosted_ok(dir, "main.curlee",
                     "fn main(t: cap io.tty, out: cap io.stdout) -> Unit {\n"
                     "  __tty_clear(t);\n"
                     "  __tty_write_at(2, 5, \"hi\", t);\n"
                     "  __tty_flush(t);\n"
                     "  return;\n"
                     "}\n",
                     {"io.tty", "io.stdout"}, std::nullopt,
                     {"curlee_tty_clear()", "curlee_tty_write_at(2, 5,",
                      "curlee_tty_flush()"});
}

static void check_rng()
{
    const fs::path dir = fresh_dir("rng");
    expect_hosted_ok(dir, "main.curlee",
                     "fn main(rng: cap rng.seeded, out: cap io.stdout) "
                     "-> Int {\n"
                     "  print(__rng_next_int(1000000, rng));\n"
                     "  return 1;\n"
                     "}\n",
                     {"rng.seeded", "io.stdout"}, 7,
                     {"curlee_rng_next_int(1000000)",
                      "curlee_hosted_init(\"io.stdout rng.seeded\", 1, 7ULL)",
                      "int64_t curlee_exit_code = curlee_main();"},
                     /*eq_forms=*/true);
}

static void check_shared_and_statics()
{
    const fs::path dir = fresh_dir("shared");
    expect_hosted_ok(
        dir, "main.curlee",
        "static k: Int = 3;\n"
        "fn main(out: cap io.stdout) -> Int {\n"
        "  let q: [Int; 2] = [10, 20];\n"
        "  print(len(q) + k);\n"
        "  return len(q);\n"
        "}\n",
        {"io.stdout"}, std::nullopt,
        {"static int64_t k = 3;", "int64_t q[2] = {10, 20};",
         "int64_t curlee_exit_code = curlee_main();"});
}

static void check_bare_main()
{
    const fs::path dir = fresh_dir("bare");
    expect_hosted_ok(dir, "main.curlee",
                     "fn main() -> Unit {\n"
                     "  return;\n"
                     "}\n",
                     {}, std::nullopt,
                     {"curlee_hosted_init(\"\", 0, 0ULL)",
                      "curlee_main();\n    return 0;"});
}

static void check_missing_cap()
{
    const fs::path dir = fresh_dir("missingcap");
    expect_hosted_fail(
        dir, "main.curlee",
        "fn main(r: cap fs.read, w: cap fs.write, out: cap io.stdout) "
        "-> Unit {\n"
        "  __fs_write_text(\"data.txt\", \"x\", w);\n"
        "  let back: String = __fs_read_text(\"data.txt\", r);\n"
        "  print(back);\n"
        "  return;\n"
        "}\n",
        {"fs.write", "io.stdout"}, std::nullopt,
        {"capability not granted: fs.read",
         "grant it with: curlee build --target hosted-c --cap fs.read"});
}

static void check_missing_seed()
{
    const fs::path dir = fresh_dir("missingseed");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main(rng: cap rng.seeded, out: cap io.stdout) "
                       "-> Int {\n"
                       "  print(__rng_next_int(1000000, rng));\n"
                       "  return 1;\n"
                       "}\n",
                       {"rng.seeded", "io.stdout"}, std::nullopt,
                       {"missing RNG seed; pass --seed <n>"});
}

static void check_invalid_cap()
{
    const fs::path dir = fresh_dir("invalidcap");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main(out: cap io.stdout) -> Unit {\n"
                       "  print(1);\n"
                       "  return;\n"
                       "}\n",
                       {"io.stdout", "bad\"cap"}, std::nullopt,
                       {"invalid capability name in hosted build: 'bad\"cap"
                        "'"});
}

static void check_bad_main_return()
{
    const fs::path dir = fresh_dir("badmain");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main() -> Bool {\n"
                       "  return true;\n"
                       "}\n",
                       {}, std::nullopt,
                       {"'main' must return Int or Unit in hosted target"});
}

static void check_rejects_port()
{
    const fs::path dir = fresh_dir("port");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main(pm: cap phys.mem) -> Int {\n"
                       "  unsafe {\n"
                       "    let v: U8 = port_inb(0x3FD);\n"
                       "    return 1;\n"
                       "  }\n"
                       "}\n",
                       {"phys.mem"}, std::nullopt,
                       {"phys.mem is freestanding-only"});
}

static void check_rejects_phys()
{
    const fs::path dir = fresh_dir("phys");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main(pm: cap phys.mem) -> Int {\n"
                       "  unsafe {\n"
                       "    let v: U8 = phys_read_u8(512);\n"
                       "    return 1;\n"
                       "  }\n"
                       "}\n",
                       {"phys.mem"}, std::nullopt,
                       {"phys.mem is freestanding-only"});
}

static void check_rejects_phys_write()
{
    const fs::path dir = fresh_dir("physw");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main(pm: cap phys.mem) -> Int {\n"
                       "  unsafe {\n"
                       "    phys_write_u8(512, 7);\n"
                       "    return 1;\n"
                       "  }\n"
                       "}\n",
                       {"phys.mem"}, std::nullopt,
                       {"phys.mem is freestanding-only"});
}

static void check_rejects_vec()
{
    const fs::path dir = fresh_dir("vec");
    expect_hosted_fail(dir, "main.curlee",
                       "fn main() -> Int {\n"
                       "  let v: Vec = __vec_new_int(4);\n"
                       "  return 1;\n"
                       "}\n",
                       {}, std::nullopt,
                       {"builtin __vec_new_int is not supported in hosted "
                        "target"});
}

static void check_link_rejected()
{
    const fs::path dir = fresh_dir("link");
    write_text_file(dir / "main.curlee",
                    "fn main() -> Int {\n  return 1;\n}\n");
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "hosted-c",
                                    "--link", "-o", "k.elf",
                                    (dir / "main.curlee").string()},
                                   out, err);
    if (rc != 2)
    {
        fail("expected usage exit for hosted --link");
    }
    expect_contains(err, "does not support --link", "stderr");
}

static void check_arch_rejected()
{
    const fs::path dir = fresh_dir("arch");
    write_text_file(dir / "main.curlee",
                    "fn main() -> Int {\n  return 1;\n}\n");
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "hosted-c",
                                    "--arch", "i386", "-o", "-",
                                    (dir / "main.curlee").string()},
                                   out, err);
    if (rc != 2)
    {
        fail("expected usage exit for hosted i386");
    }
    expect_contains(err, "--arch is only supported", "stderr");
}

static void check_bad_flag_values()
{
    const fs::path dir = fresh_dir("flags");
    write_text_file(dir / "main.curlee",
                    "fn main() -> Int {\n  return 1;\n}\n");
    const std::string entry = (dir / "main.curlee").string();
    const struct
    {
        std::vector<std::string> argv;
        const char* needle;
    } cases[] = {
        {{"curlee", "build", "--cap"}, "expected capability name after --cap"},
        {{"curlee", "build", "--cap=", entry},
         "expected capability name after --cap="},
        {{"curlee", "build", "--seed"}, "expected integer after --seed"},
        {{"curlee", "build", "--seed=", entry},
         "expected non-negative integer for --seed="},
        {{"curlee", "build", "--seed=xyz", entry},
         "expected non-negative integer for --seed="},
        {{"curlee", "build", "--target", "hosted-c", "--arch"},
         "expected arch after --arch"},
        {{"curlee", "build", "--target", "hosted-c", "--arch=", entry},
         "expected arch after --arch="},
    };
    for (const auto& c : cases)
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(c.argv, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for: " + c.argv.back());
        }
        expect_contains(err, c.needle, "stderr");
    }
}

static void check_freestanding_rejects_bake_flags()
{
    // `--cap`/`--seed` bake the hosted capability allowlist and seed: the
    // freestanding target has neither, so it rejects them (no silent
    // ignoring). `--cap` is validated first when both are given.
    const fs::path dir = fresh_dir("fsflags");
    write_text_file(dir / "main.curlee",
                    "fn main() -> Int {\n  return 1;\n}\n");
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--cap",
                                        "io.stdout", "--seed", "7", "-o",
                                        "-",
                                        (dir / "main.curlee").string()},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for --cap with freestanding-c:\n" + err);
        }
        expect_contains(err, "--cap is only supported", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--seed", "7",
                                        "-o", "-",
                                        (dir / "main.curlee").string()},
                                       out, err);
        if (rc != 2)
        {
            fail(std::string("expected usage exit for --seed with ") +
                 "freestanding-c:\n" + err);
        }
        expect_contains(err, "--seed is only supported", "stderr");
    }
}

static void check_freestanding_string_literal()
{
    const fs::path dir = fresh_dir("fslocal");
    write_text_file(dir / "main.curlee",
                    "fn main(out: cap io.stdout) -> Unit {\n"
                    "  print(\"x\");\n"
                    "  return;\n"
                    "}\n");
    std::string out;
    std::string err;
    const int rc =
        run_cli_capture({"curlee", "build", "-o", "-",
                         (dir / "main.curlee").string()},
                        out, err);
    if (rc == 0)
    {
        fail("expected freestanding build to reject hosted builtins");
    }
    expect_contains(err,
                    "builtin print is not supported in freestanding target",
                    "stderr");
}


int main()
{
    check_print_all();
    check_strings();
    check_read_line();
    check_fs();
    check_tty();
    check_rng();
    check_shared_and_statics();
    check_bare_main();
    check_missing_cap();
    check_missing_seed();
    check_invalid_cap();
    check_bad_main_return();
    check_rejects_port();
    check_rejects_phys();
    check_rejects_phys_write();
    check_rejects_vec();
    check_link_rejected();
    check_arch_rejected();
    check_bad_flag_values();
    check_freestanding_rejects_bake_flags();
    check_freestanding_string_literal();
    std::cout << "hosted IO tests passed\n";
    return 0;
}
