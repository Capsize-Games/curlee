// SPDX-License-Identifier: Apache-2.0
//
// Trust manifest (issue #381): `check`/`run`/`build` list every
// assumed/unproven item on stdout; `--deny-unproven` fails affected
// commands; `--strict-overflow-all` fails on unprovable overflow; and a
// forged bundle cannot hide unproven accesses (bundle manifest hash
// covers the proof, the deny gate fails closed without source).
#include <curlee/bundle/bundle.h>
#include <curlee/cli/cli.h>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/value.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

static CapturedRun run_cli_capture(const std::vector<std::string>& args_in)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = args_in;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    CapturedRun result;
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" +
             haystack + "\n---");
    }
}

static void expect_not_contains(const std::string& haystack,
                                const std::string& needle,
                                const std::string& what)
{
    if (haystack.find(needle) != std::string::npos)
    {
        fail("expected " + what + " NOT to contain '" + needle + "'\n---\n" +
             haystack + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " +
             ec.message());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }

    f << contents;
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("failed to open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_trust_manifest_" + name + "_" + std::to_string(pid));
}

static curlee::vm::Chunk make_return_int_chunk(std::int64_t v)
{
    using namespace curlee::vm;
    Chunk chunk;
    const curlee::source::Span span{.start = 0, .end = 0};
    chunk.emit_constant(Value::int_v(v), span);
    chunk.emit(OpCode::Return, span);
    return chunk;
}

// A loop without an invariant block: `check` accepts it (single-pass
// entry-state check), but the write is not proven sound for every
// iteration, so the manifest lists one unproven access. The bound
// matches the array length, so `run` and the VM still succeed.
static const char* kUnguardedLoop =
    "fn main() -> Int {\n"
    "  let q: [Int; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  while (i < 8) { q[i] = 1; i = i + 1; }\n"
    "  return 0;\n"
    "}\n";

// The same loop with a correct invariant: proven sound, so no manifest
// row and no denial.
static const char* kInvariantLoop =
    "fn main() -> Int {\n"
    "  let q: [Int; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  while (i < 8)\n"
    "    [ invariant i >= 0 && i <= 8;\n"
    "      decreases 8 - i; ]\n"
    "  {\n"
    "    q[i] = 1;\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return 0;\n"
    "}\n";

static const char* kExternFns =
    "extern fn boot_setup() -> Unit\n"
    "  [ requires true; ensures true; ];\n"
    "extern fn putc(c: Int) -> Unit;\n"
    "\n"
    "fn main() -> Unit {\n"
    "  boot_setup();\n"
    "  putc(65);\n"
    "  return;\n"
    "}\n";

static const char* kExternStatic =
    "extern static boot_ptr: Int = 0;\n"
    "fn main() -> Int {\n"
    "  return boot_ptr;\n"
    "}\n";

static const char* kGlobalStatic =
    "static counter: Int = 0;\n"
    "fn main() -> Int {\n"
    "  counter = counter + 1;\n"
    "  return counter;\n"
    "}\n";

// Every opaque introduction kind: an opaque U8 parameter, an
// addr_of-derived Int, and a port read. `check` passes (nothing here
// needs a proof), and the manifest lists all three.
static const char* kOpaques =
    "fn helper(x: U8) -> U8 {\n"
    "  return x;\n"
    "}\n"
    "fn main(pm: cap phys.mem) -> Int {\n"
    "  unsafe {\n"
    "    let q: [U8; 16] = [0; 16];\n"
    "    let addr: Int = addr_of(q);\n"
    "    q[0] = 7;\n"
    "    let w: U8 = helper(q[0]);\n"
    "    let v: U8 = port_inb(0x3F8);\n"
    "    return 0;\n"
    "  }\n"
    "}\n";

// Unbounded addition: accepted by the default gate, reported by the
// project overflow modes.
static const char* kUnboundedAdd =
    "fn add(a: Int, b: Int) -> Int { return a + b; }\n"
    "fn main() -> Int { return add(1, 2); }\n";

static const char* kCleanMain = "fn main() -> Int { return 7; }\n";

// A narrowing store the verifier cannot prove for every iteration:
// the U8 array write of the loop counter is unproven in range, and
// the index is unproven in bounds.
static const char* kNarrowLoop =
    "fn main() -> Int {\n"
    "  let q: [U8; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  while (i < 8) { q[i] = i; i = i + 1; }\n"
    "  return 0;\n"
    "}\n";

int main()
{
    // Happy: `check` lists every extern boundary, including contracts.
    {
        const fs::path dir = test_dir("extern");
        write_file(dir / "t.curlee", kExternFns);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for extern program:\n" + checked.err);
        }
        expect_contains(checked.out, "curlee trust manifest:", "stdout");
        expect_contains(checked.out, "extern fn boot_setup", "stdout");
        expect_contains(checked.out, "extern fn putc", "stdout");
        expect_contains(checked.out, "carries assumed contracts", "stdout");
        // The pre-existing Notes still render on stderr.
        expect_contains(checked.err, "extern boundary", "stderr");
    }

    // Happy: a previously silent trusted boundary (`extern static`
    // carries no verifier Note) appears in the manifest.
    {
        const fs::path dir = test_dir("externstatic");
        write_file(dir / "t.curlee", kExternStatic);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for extern static:\n" + checked.err);
        }
        expect_contains(checked.out, "extern static boot_ptr", "stdout");
    }

    // Happy: `check` lists the unproven access but still passes.
    {
        const fs::path dir = test_dir("unproven");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for unguarded loop:\n" + checked.err);
        }
        expect_contains(checked.out, "unproven-access @", "stdout");
    }

    // Happy: a narrowing store is listed next to the unproven access.
    {
        const fs::path dir = test_dir("narrow");
        write_file(dir / "t.curlee", kNarrowLoop);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for narrowing loop:\n" + checked.err);
        }
        expect_contains(checked.out, "unproven-access @", "stdout");
        expect_contains(checked.out, "unproven-narrowing-store @", "stdout");

        const auto denied = run_cli_capture(
            {"curlee", "check", "--deny-unproven",
             (dir / "t.curlee").string()});
        if (denied.rc != 1)
        {
            fail("expected --deny-unproven to fail for narrowing loop");
        }
        expect_contains(denied.err, "denied by --deny-unproven", "stderr");
    }

    // Happy: a proven loop emits no manifest at all.
    {
        const fs::path dir = test_dir("proven");
        write_file(dir / "t.curlee", kInvariantLoop);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for invariant loop:\n" + checked.err);
        }
        expect_not_contains(checked.out, "curlee trust manifest:", "stdout");
    }

    // Happy: every opaque introduction kind is listed.
    {
        const fs::path dir = test_dir("opaques");
        write_file(dir / "t.curlee", kOpaques);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for opaque program:\n" + checked.err);
        }
        expect_contains(checked.out, "opaque param x @", "stdout");
        expect_contains(checked.out, "opaque addr-of addr @", "stdout");
        expect_contains(checked.out, "opaque port-read v @", "stdout");
    }

    // Happy: a module-level scalar static is an opaque value.
    {
        const fs::path dir = test_dir("global");
        write_file(dir / "t.curlee", kGlobalStatic);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for global state:\n" + checked.err);
        }
        expect_contains(checked.out, "opaque global counter @", "stdout");
    }

    // Happy: `run` prints the manifest before executing.
    {
        const fs::path dir = test_dir("run");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto ran =
            run_cli_capture({"curlee", "run", (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run to pass for safe unguarded loop:\n" + ran.err);
        }
        expect_contains(ran.out, "unproven-access @", "stdout");
        expect_contains(ran.out, "curlee run: result 0", "stdout");
        if (ran.out.find("unproven-access @") >
            ran.out.find("curlee run: result 0"))
        {
            fail("expected the manifest to precede program output:\n" + ran.out);
        }
    }

    // Happy: `build` prints the manifest, then writes the output.
    {
        const fs::path dir = test_dir("build");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", (dir / "t.c").string(),
             (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to pass for unguarded loop:\n" + built.err);
        }
        expect_contains(built.out, "unproven-access @", "stdout");
        expect_contains(built.out, "curlee build: wrote ", "stdout");
    }

    // `-o -` streams raw C: the manifest stays out of stdout so the
    // output remains compilable.
    {
        const fs::path dir = test_dir("stdout");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build -o - to pass:\n" + built.err);
        }
        expect_not_contains(built.out, "curlee trust manifest:", "stdout");
    }

    // Bad flag values are usage errors on every command.
    for (const char* command : {"check", "run", "build"})
    {
        const fs::path dir = test_dir(std::string("badflag") + command);
        write_file(dir / "t.curlee", kCleanMain);

        std::vector<std::string> args = {"curlee", command,
                                         "--strict-overflow=bogus"};
        if (std::string(command) == "build")
        {
            args.push_back("-o");
            args.push_back((dir / "t.c").string());
        }
        args.push_back((dir / "t.curlee").string());

        const auto bad = run_cli_capture(args);
        if (bad.rc != 2)
        {
            fail(std::string("expected ") + command +
                 " --strict-overflow=bogus to be a usage error");
        }
        expect_contains(bad.err, "expected warn or error", "stderr");
    }

    // Sad: `--deny-unproven` fails `check`, `run` and `build` on the
    // same unproven program, and passes the proven one.
    for (const char* command : {"check", "run", "build"})
    {
        const fs::path dir = test_dir(std::string("deny") + command);
        write_file(dir / "t.curlee", kUnguardedLoop);

        std::vector<std::string> args = {"curlee", command};
        if (std::string(command) == "build")
        {
            args.push_back("-o");
            args.push_back((dir / "t.c").string());
        }
        args.push_back((dir / "t.curlee").string());
        // Insert --deny-unproven right after the command name.
        args.insert(args.begin() + 2, "--deny-unproven");

        const auto denied = run_cli_capture(args);
        if (denied.rc != 1)
        {
            fail(std::string("expected ") + command +
                 " --deny-unproven to fail");
        }
        expect_contains(denied.err, "denied by --deny-unproven", "stderr");

        write_file(dir / "ok.curlee", kInvariantLoop);
        std::vector<std::string> ok_args = {"curlee", command, "--deny-unproven"};
        if (std::string(command) == "build")
        {
            ok_args.push_back("-o");
            ok_args.push_back((dir / "ok.c").string());
        }
        ok_args.push_back((dir / "ok.curlee").string());

        const auto allowed = run_cli_capture(ok_args);
        if (allowed.rc != 0)
        {
            fail(std::string("expected ") + command +
                 " --deny-unproven to pass for the proven loop:\n" +
                 allowed.err);
        }
    }

    // Sad: `--strict-overflow-all` fails like `--strict-overflow=error`.
    for (const char* command : {"check", "run", "build"})
    {
        const fs::path dir = test_dir(std::string("soall") + command);
        write_file(dir / "t.curlee", kUnboundedAdd);

        std::vector<std::string> args = {"curlee", command,
                                         "--strict-overflow-all"};
        if (std::string(command) == "build")
        {
            args.push_back("-o");
            args.push_back((dir / "t.c").string());
        }
        args.push_back((dir / "t.curlee").string());

        const auto failed = run_cli_capture(args);
        if (failed.rc != 1)
        {
            fail(std::string("expected ") + command +
                 " --strict-overflow-all to fail");
        }
        expect_contains(failed.err, "relies on unbounded arithmetic",
                        "stderr");

        const auto warned = run_cli_capture(
            {"curlee", "check", "--strict-overflow=warn",
             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected --strict-overflow=warn to pass:\n" + warned.err);
        }
        expect_contains(warned.out, "overflow mode=warn", "stdout");
        expect_contains(warned.out, "overflow-reliance @", "stdout");
    }

    // Happy: a bundle built from an unproven program carries the proof;
    // `run --bundle` prints it and still executes (the VM traps a real
    // out-of-bounds access at runtime).
    {
        const fs::path dir = test_dir("bundle");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto built = run_cli_capture(
            {"curlee", "bundle", "build", (dir / "t.curlee").string(),
             (dir / "t.bundle").string()});
        if (built.rc != 0)
        {
            fail("expected bundle build to pass:\n" + built.err);
        }

        const auto info = run_cli_capture(
            {"curlee", "bundle", "info", (dir / "t.bundle").string()});
        if (info.rc != 0)
        {
            fail("expected bundle info to pass:\n" + info.err);
        }
        expect_contains(info.out, "proof: present", "stdout");

        const auto ran = run_cli_capture(
            {"curlee", "run", "--bundle", (dir / "t.bundle").string(),
             (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run --bundle to pass:\n" + ran.err);
        }
        expect_contains(ran.out, "unproven-access @", "stdout");
        expect_contains(ran.out, "curlee run: result 0", "stdout");
    }

    // Happy: a bundle built from a program with opaque globals carries
    // those rows; `run --bundle` lists them from the embedded proof.
    {
        const fs::path dir = test_dir("bundleopaque");
        write_file(dir / "t.curlee", kGlobalStatic);

        if (run_cli_capture({"curlee", "bundle", "build",
                             (dir / "t.curlee").string(),
                             (dir / "t.bundle").string()})
                .rc != 0)
        {
            fail("expected opaque bundle build to pass");
        }

        const auto ran = run_cli_capture(
            {"curlee", "run", "--bundle", (dir / "t.bundle").string(),
             (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run --bundle to pass:\n" + ran.err);
        }
        expect_contains(ran.out, "opaque global counter @", "stdout");
    }

    // Sad: `run --bundle --deny-unproven` enforces the embedded proof,
    // and passes a bundle whose proof is clean.
    {
        const fs::path dir = test_dir("bundledeny");
        write_file(dir / "dirty.curlee", kUnguardedLoop);
        write_file(dir / "clean.curlee", kCleanMain);

        if (run_cli_capture({"curlee", "bundle", "build",
                             (dir / "dirty.curlee").string(),
                             (dir / "dirty.bundle").string()})
                .rc != 0)
        {
            fail("expected dirty bundle build to pass");
        }
        if (run_cli_capture({"curlee", "bundle", "build",
                             (dir / "clean.curlee").string(),
                             (dir / "clean.bundle").string()})
                .rc != 0)
        {
            fail("expected clean bundle build to pass");
        }

        const auto denied = run_cli_capture(
            {"curlee", "run", "--deny-unproven", "--bundle",
             (dir / "dirty.bundle").string(),
             (dir / "dirty.curlee").string()});
        if (denied.rc != 1)
        {
            fail("expected run --bundle --deny-unproven to fail for the "
                 "unproven bundle");
        }
        expect_contains(denied.err, "unproven array access", "stderr");

        const auto allowed = run_cli_capture(
            {"curlee", "run", "--deny-unproven", "--bundle",
             (dir / "clean.bundle").string(),
             (dir / "clean.curlee").string()});
        if (allowed.rc != 0)
        {
            fail("expected run --bundle --deny-unproven to pass for the "
                 "clean bundle:\n" +
                 allowed.err);
        }
        expect_contains(allowed.out, "curlee run: result 7", "stdout");
    }

    // Sad: a bundle with no trust metadata fails closed under
    // `--deny-unproven` (it cannot prove the absence of unproven
    // accesses), but still runs without the flag.
    {
        const fs::path dir = test_dir("noproof");
        write_file(dir / "t.curlee", kCleanMain);
        const fs::path bundle_path = dir / "noproof.bundle";

        curlee::bundle::Bundle bundle;
        bundle.manifest.capabilities = {};
        bundle.manifest.imports = {};
        bundle.bytecode =
            curlee::vm::encode_chunk(make_return_int_chunk(7));
        const auto write_err =
            curlee::bundle::write_bundle(bundle_path.string(), bundle);
        if (!write_err.message.empty())
        {
            fail("expected bundle write to succeed: " + write_err.message);
        }

        const auto denied = run_cli_capture(
            {"curlee", "run", "--deny-unproven", "--bundle",
             bundle_path.string(), (dir / "t.curlee").string()});
        if (denied.rc != 1)
        {
            fail("expected --deny-unproven to fail for a proof-less bundle");
        }
        expect_contains(denied.err, "no trust manifest", "stderr");

        const auto ran = run_cli_capture(
            {"curlee", "run", "--bundle", bundle_path.string(),
             (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run --bundle to pass without the flag:\n" + ran.err);
        }
    }

    // Sad: a bundle with a garbled proof fails closed under
    // `--deny-unproven`.
    {
        const fs::path dir = test_dir("badproof");
        write_file(dir / "t.curlee", kCleanMain);
        const fs::path bundle_path = dir / "badproof.bundle";

        curlee::bundle::Bundle bundle;
        bundle.manifest.capabilities = {};
        bundle.manifest.imports = {};
        bundle.manifest.proof = "garbage";
        bundle.bytecode =
            curlee::vm::encode_chunk(make_return_int_chunk(7));
        const auto write_err =
            curlee::bundle::write_bundle(bundle_path.string(), bundle);
        if (!write_err.message.empty())
        {
            fail("expected bundle write to succeed: " + write_err.message);
        }

        const auto denied = run_cli_capture(
            {"curlee", "run", "--deny-unproven", "--bundle",
             bundle_path.string(), (dir / "t.curlee").string()});
        if (denied.rc != 1)
        {
            fail("expected --deny-unproven to fail for a garbled proof");
        }
        expect_contains(denied.err, "malformed", "stderr");
    }

    // Bad: forging the proof of a genuine bundle (rewriting it to claim
    // zero unproven accesses) invalidates the manifest hash, so the
    // forged chunk is rejected at load instead of hiding the accesses.
    {
        const fs::path dir = test_dir("forgeproof");
        write_file(dir / "t.curlee", kUnguardedLoop);
        const fs::path bundle_path = dir / "t.bundle";

        if (run_cli_capture({"curlee", "bundle", "build",
                             (dir / "t.curlee").string(), bundle_path.string()})
                .rc != 0)
        {
            fail("expected bundle build to pass");
        }

        std::string contents = slurp(bundle_path);
        const auto proof_pos = contents.find("\nproof=");
        if (proof_pos == std::string::npos)
        {
            fail("expected bundle to contain a proof line");
        }
        const auto proof_end = contents.find('\n', proof_pos + 1);
        if (proof_end == std::string::npos)
        {
            fail("expected bundle proof line to end");
        }
        contents.replace(proof_pos + 1, proof_end - proof_pos - 1,
                         "proof=trust/v1;extern=;access=;narrow=;overflow=off;"
                         "reliance=;opaque=;");
        write_file(bundle_path, contents);

        const auto verified = run_cli_capture(
            {"curlee", "bundle", "verify", bundle_path.string()});
        if (verified.rc == 0)
        {
            fail("expected bundle verify to fail for forged proof");
        }
        expect_contains(verified.err, "manifest hash mismatch", "stderr");

        const auto ran = run_cli_capture(
            {"curlee", "run", "--deny-unproven", "--bundle",
             bundle_path.string(), (dir / "t.curlee").string()});
        if (ran.rc == 0)
        {
            fail("expected run --bundle to fail for forged proof");
        }
        expect_contains(ran.err, "manifest hash mismatch", "stderr");
    }

    // Bad: forging the bytecode of a genuine bundle is rejected the same
    // way (the bytecode hash covers the chunk).
    {
        const fs::path dir = test_dir("forgebyte");
        write_file(dir / "t.curlee", kCleanMain);
        const fs::path bundle_path = dir / "t.bundle";

        if (run_cli_capture({"curlee", "bundle", "build",
                             (dir / "t.curlee").string(), bundle_path.string()})
                .rc != 0)
        {
            fail("expected bundle build to pass");
        }

        std::string contents = slurp(bundle_path);
        const auto code_pos = contents.find("\nbytecode=");
        if (code_pos == std::string::npos)
        {
            fail("expected bundle to contain a bytecode line");
        }
        const std::string key = "\nbytecode=";
        const auto first = code_pos + key.size();
        if (first >= contents.size())
        {
            fail("expected bundle to contain bytecode payload");
        }
        contents[first] = (contents[first] == 'A' ? 'B' : 'A');
        write_file(bundle_path, contents);

        const auto verified = run_cli_capture(
            {"curlee", "bundle", "verify", bundle_path.string()});
        if (verified.rc == 0)
        {
            fail("expected bundle verify to fail for forged bytecode");
        }
        expect_contains(verified.err, "bytecode hash mismatch", "stderr");
    }

    return 0;
}


