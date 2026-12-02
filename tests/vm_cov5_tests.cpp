// SPDX-License-Identifier: Apache-2.0
// Coverage round 5 for vm.cpp VM::run (L259, 448 uncovered lines in
// /tmp/uncovered/vm.txt): error/guard arms per opcode. Each section
// cites the uncovered vm.cpp lines it drives. Lines not listed here
// are happy paths already covered by vm_cov4/vm_tests; remaining
// unreachable lines are explained in the commit/notes, not faked.
// Prologue L260,269,273-285,290-294; Constant L312; LoadLocal
// L328,330; StoreLocal L339,345-351; Add L360-373; Sub/Mul/Div/Mod
// L380-420,647-658; Neg/Not L442-448; Equal/NotEqual L457-470;
// Less..GreaterEqual L479-530; BitAnd/Or/Xor/Not L539-592;
// ShiftLeft/Right L601-638; Pop/Return L663-682; Jump L693-704;
// JumpIfFalse L720-734; Call/CallLong L742-750,793-807; Long jumps
// L757-789; Ret L813-815; Print L823-832; ReadLine L842-861;
// FsReadText L867-943; FsWriteText L951-1008; Tty* L1016-1100;
// RngNextInt L1109-1128; Vec* L1137-1378; Array* L1384-1550;
// Set* L1559-1594; PythonCall L1602-1674; MakeStruct L1680-1730;
// GetField L1740-1784; SetField L1797-1804; MakeEnum L1809-1853;
// EnumIs L1894-1899; EnumUnwrap L1906-1951; Float L1960-2054.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

static void fail(const std::string& m)
{
    std::cerr << "FAIL: " << m << "\n";
    std::exit(1);
}
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;
using Caps = vm::VM::Capabilities;

static vm::VmRunOptions python_opts()
{
    vm::VmRunOptions opts;
    opts.allow_python_call = true;
    return opts;
}
static vm::VmResult run_caps(const Chunk& c, Caps caps,
                             vm::VmRunOptions opts = {})
{
    vm::VM m;
    return m.run(c, 100000, caps, opts);
}
static void err(const Chunk& c, const char* want, const char* what,
                Caps caps = {}, vm::VmRunOptions opts = {})
{
    const auto r = run_caps(c, caps, opts);
    if (r.ok || r.error != want)
    {
        fail(std::string("err ") + what + ": got ok=" +
             (r.ok ? "1" : "0") + " '" + r.error + "' want '" + want + "'");
    }
}
static void err_any(const Chunk& c, const char* what, Caps caps = {},
                    vm::VmRunOptions opts = {})
{
    const auto r = run_caps(c, caps, opts);
    if (r.ok || r.error.empty())
    {
        fail(std::string("err_any ") + what);
    }
}
static void ok_int(const Chunk& c, long long want, const char* what,
                   Caps caps = {}, vm::VmRunOptions opts = {})
{
    const auto r = run_caps(c, caps, opts);
    if (!r.ok || r.value.int_value != want)
    {
        fail(std::string("ok_int ") + what + ": " + r.error);
    }
}
static Chunk bin(Value a, Value b, OpCode op)
{
    Chunk c;
    c.emit_constant(a);
    c.emit_constant(b);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static Chunk un(Value a, OpCode op)
{
    Chunk c;
    c.emit_constant(a);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static Chunk bare(OpCode op)
{
    Chunk c;
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static Chunk one(Value a, OpCode op)
{
    Chunk c;
    c.emit_constant(a);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
// Single operand then op with no second operand (underflow arms).
static Chunk under_bin(Value a, OpCode op) { return one(a, op); }

static void check_prologue_wrappers()
{
    // L260/L269: 4-arg run via run(chunk); L273-275 gfx missing cap.
    Chunk good;
    good.emit_constant(Value::int_v(42));
    good.emit(OpCode::Return);
    vm::VM m;
    if (!m.run(good).ok || !m.run(good, 100).ok ||
        !m.run(good, Caps{}).ok ||
        !m.run(good, Caps{}, vm::VmRunOptions{}).ok ||
        !m.run(good, 100, Caps{}).ok)
    {
        fail("wrapper overloads");
    }
    // Seeded wrappers L2018,2021-2039,2068-2083 (success + error).
    vm::VM s;
    const auto sr = s.run(good, 100, Caps{}, std::uint64_t{7});
    if (!sr.ok || sr.profile.rng_seed != 7)
    {
        fail("seeded wrapper");
    }
    vm::VM s2;
    Chunk bad;
    bad.emit(OpCode::Pop);
    const auto br = s2.run(bad, 100, Caps{}, std::uint64_t{7},
                           vm::VmRunOptions{});
    if (br.ok || br.profile.fuel_remaining != 100)
    {
        fail("seeded error profile L2081-2083");
    }
    vm::VM s3;
    const auto fr = s3.run(good, 1, Caps{}, std::uint64_t{1});
    if (fr.ok || fr.error != "out of fuel")
    {
        fail("seeded fuel profile");
    }
    // L273-275,279-284: gfx backend guards.
    vm::VmRunOptions gfx;
    gfx.use_window_graphics_backend = true;
    vm::VM g1;
    const auto gr = g1.run(good, 100, Caps{}, gfx);
    if (gr.ok || gr.error != "missing capability gfx.window")
    {
        fail("gfx missing cap L273");
    }
    (void)setenv("CURLEE_GFX_WINDOW_INIT_FAIL", "1", 1);
    vm::VM g2;
    const auto gr2 = g2.run(good, 100, Caps{"gfx.window"}, gfx);
    if (gr2.ok || gr2.error != "graphics backend init failed")
    {
        fail("gfx init fail L279-284");
    }
    (void)unsetenv("CURLEE_GFX_WINDOW_INIT_FAIL");
    (void)setenv("CURLEE_GFX_WINDOW_PRESENT_FAIL", "1", 1);
    vm::VM g3;
    const auto gr3 = g3.run(good, 100, Caps{"gfx.window"}, gfx);
    if (gr3.ok || gr3.error != "graphics backend present failed")
    {
        fail("gfx present fail L678-686");
    }
    (void)unsetenv("CURLEE_GFX_WINDOW_PRESENT_FAIL");
    // L290-292 out of fuel; L2059 no return.
    vm::VM f;
    if (f.run(good, 0).error != "out of fuel")
    {
        fail("fuel zero L290");
    }
    Chunk noret;
    noret.emit_constant(Value::int_v(1));
    err(noret, "no return", "no return");
    // array_length_result_for_size L205 + push/pop L218,211 via API.
    const auto al = vm::array_length_result_for_size(3, std::nullopt);
    if (!al.ok || al.value.int_value != 3)
    {
        fail("array_length helper");
    }
}

static void check_arith_guards()
{
    // Constant L312, LoadLocal L328/330, StoreLocal L339/345-351.
    Chunk co;
    co.emit(OpCode::Constant);
    co.emit_u16(9);
    co.emit(OpCode::Return);
    err(co, "constant index out of range", "const oor L312");
    Chunk lt;
    lt.emit(OpCode::LoadLocal);
    err(lt, "truncated local index", "loadlocal trunc");
    Chunk lo = one(Value::int_v(1), OpCode::Return);
    lo.code.clear();
    lo.spans.clear();
    lo.emit_local(OpCode::LoadLocal, 5);
    lo.emit(OpCode::Return);
    err(lo, "local index out of range", "loadlocal oor L328");
    Chunk st;
    st.emit(OpCode::StoreLocal);
    err(st, "truncated local index", "storelocal trunc L339");
    Chunk su;
    su.emit_local(OpCode::StoreLocal, 0);
    su.emit(OpCode::Return);
    err(su, "stack underflow", "storelocal underflow L345");
    Chunk so;
    so.emit_constant(Value::int_v(1));
    so.code.push_back(static_cast<std::uint8_t>(OpCode::StoreLocal));
    so.spans.emplace_back();
    so.emit_u16(9);
    so.emit(OpCode::Return);
    // max_locals grew via emit_local only; hand-built keeps 0 locals.
    err(so, "local index out of range", "storelocal oor L349");
    // Binary underflow + type mismatch for every int binop.
    const OpCode bins[] = {OpCode::Add, OpCode::Sub, OpCode::Mul,
                           OpCode::Div, OpCode::Mod, OpCode::Less,
                           OpCode::LessEqual, OpCode::Greater,
                           OpCode::GreaterEqual, OpCode::BitAnd,
                           OpCode::BitOr, OpCode::BitXor,
                           OpCode::ShiftLeft, OpCode::ShiftRight,
                           OpCode::Equal, OpCode::NotEqual};
    for (OpCode op : bins)
    {
        err_any(under_bin(Value::int_v(1), op), "binop underflow");
        err_any(bare(op), "binop empty underflow");
    }
    err(bin(Value::int_v(1), Value::bool_v(true), OpCode::Add),
        "add expects Int or String", "add mismatch L373");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Sub),
        "sub expects Int", "sub mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Mul),
        "mul expects Int", "mul mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Div),
        "div expects Int", "div mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Mod),
        "mod expects Int", "mod mismatch L652");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Less),
        "lt expects Int", "lt mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::LessEqual),
        "le expects Int", "le mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::Greater),
        "gt expects Int", "gt mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::GreaterEqual),
        "ge expects Int", "ge mismatch");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::BitAnd),
        "bitand expects Int", "bitand mismatch L545");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::BitOr),
        "bitor expects Int", "bitor mismatch L561");
    err(bin(Value::bool_v(true), Value::int_v(1), OpCode::BitXor),
        "bitxor expects Int", "bitxor mismatch L577");
    err(bin(Value::int_v(1), Value::bool_v(true), OpCode::ShiftLeft),
        "shl expects Int", "shl mismatch L607");
    err(bin(Value::int_v(1), Value::bool_v(true), OpCode::ShiftRight),
        "shr expects Int", "shr mismatch L631");
    err(bin(Value::int_v(1), Value::int_v(-1), OpCode::ShiftLeft),
        "shift amount out of range", "shl neg L611");
    err(bin(Value::int_v(1), Value::int_v(64), OpCode::ShiftRight),
        "shift amount out of range", "shr 64 L636");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::Div),
        "divide by zero", "div zero");
    // Unary guards L442-448,583-592.
    err_any(bare(OpCode::Neg), "neg underflow");
    err_any(bare(OpCode::Not), "not underflow");
    err_any(bare(OpCode::BitNot), "bitnot underflow");
    err(un(Value::bool_v(true), OpCode::BitNot), "bitnot expects Int",
        "bitnot bool L591");
    // Pop/Return L663-675.
    err(bare(OpCode::Pop), "stack underflow", "pop empty L665");
    Chunk mr;
    mr.emit(OpCode::Return);
    err(mr, "missing return", "missing return L675");
}

static void check_control_guards()
{
    Chunk jt;
    jt.emit(OpCode::Jump);
    err(jt, "truncated jump target", "jump trunc L695");
    Chunk jo;
    jo.emit(OpCode::Jump);
    jo.emit_u16(99);
    err(jo, "jump target out of range", "jump oor L703");
    Chunk jft;
    jft.emit_constant(Value::bool_v(true));
    jft.emit(OpCode::JumpIfFalse);
    err(jft, "truncated jump target", "jif trunc");
    err_any(bare(OpCode::JumpIfFalse), "jif trunc empty");
    Chunk jfu;
    jfu.emit(OpCode::JumpIfFalse);
    jfu.emit_u16(0);
    err(jfu, "stack underflow", "jif underflow L721");
    Chunk jfn;
    jfn.emit_constant(Value::int_v(1));
    jfn.emit(OpCode::JumpIfFalse);
    jfn.emit_u16(0);
    err(jfn, "jump-if-false expects Bool", "jif nonbool L725");
    Chunk jfo;
    jfo.emit_constant(Value::bool_v(false));
    jfo.emit(OpCode::JumpIfFalse);
    jfo.emit_u16(99);
    err(jfo, "jump target out of range", "jif oor L731");
    Chunk ct;
    ct.emit(OpCode::Call);
    err(ct, "truncated call target", "call trunc L741");
    Chunk co;
    co.emit(OpCode::Call);
    co.emit_u16(99);
    err(co, "call target out of range", "call oor L748");
    Chunk rt;
    rt.emit(OpCode::Ret);
    err(rt, "return with empty call stack", "ret empty L815");
    // Long forms L758-807.
    Chunk ljt;
    ljt.emit(OpCode::JumpLong);
    err(ljt, "truncated long jump target", "jumplong trunc L760");
    Chunk ljo;
    ljo.emit(OpCode::JumpLong);
    ljo.emit_u32(99);
    err(ljo, "jump target out of range", "jumplong oor L786");
    Chunk ljf;
    ljf.emit(OpCode::JumpIfFalseLong);
    ljf.emit_u32(0);
    err(ljf, "stack underflow", "jiflong underflow L774");
    Chunk ljfn;
    ljfn.emit_constant(Value::int_v(1));
    ljfn.emit(OpCode::JumpIfFalseLong);
    ljfn.emit_u32(0);
    err(ljfn, "jump-if-false expects Bool", "jiflong nonbool L778");
    Chunk ljfo;
    ljfo.emit_constant(Value::bool_v(false));
    ljfo.emit(OpCode::JumpIfFalseLong);
    ljfo.emit_u32(99);
    err(ljfo, "jump target out of range", "jiflong oor");
    Chunk lct;
    lct.emit(OpCode::CallLong);
    err(lct, "truncated long call target", "calllong trunc L796");
    Chunk lco;
    lco.emit(OpCode::CallLong);
    lco.emit_u32(99);
    err(lco, "call target out of range", "calllong oor L806");
    // JumpIfFalseLong not-taken happy (covers should_jump false).
    Chunk nt;
    nt.emit_constant(Value::bool_v(true));
    nt.emit(OpCode::JumpIfFalseLong);
    nt.emit_u32(99);
    nt.emit_constant(Value::int_v(42));
    nt.emit(OpCode::Return);
    ok_int(nt, 42, "jiflong not taken");
    // Print L823-832.
    err(one(Value::int_v(1), OpCode::Print),
        "missing capability io.stdout", "print nocap L826");
    Chunk pu;
    pu.emit(OpCode::Print);
    pu.emit(OpCode::Return);
    err(pu, "stack underflow", "print underflow L831",
        Caps{"io.stdout"});
}

static void check_io_guards()
{
    // ReadLine L842-861: missing cap, underflow, EOF, long line.
    err(bare(OpCode::ReadLine), "missing capability io.stdin",
        "readline nocap L841");
    Chunk ru;
    ru.emit(OpCode::ReadLine);
    ru.emit(OpCode::Return);
    err(ru, "stack underflow", "readline underflow L847",
        Caps{"io.stdin"});
    {
        std::istringstream in("hello\n");
        auto* old = std::cin.rdbuf(in.rdbuf());
        Chunk c;
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::ReadLine);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"io.stdin"});
        std::cin.rdbuf(old);
        if (!r.ok || r.value.string_value != "hello")
        {
            fail("readline happy");
        }
    }
    {
        std::istringstream in("");
        auto* old = std::cin.rdbuf(in.rdbuf());
        Chunk c;
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::ReadLine);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"io.stdin"});
        std::cin.rdbuf(old);
        if (!r.ok || !r.value.string_value.empty())
        {
            fail("readline eof L853");
        }
    }
    {
        std::istringstream in(std::string(5000, 'x') + "\n");
        auto* old = std::cin.rdbuf(in.rdbuf());
        Chunk c;
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::ReadLine);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"io.stdin"});
        std::cin.rdbuf(old);
        if (r.ok || r.error != "stdin line too long")
        {
            fail("readline long L860");
        }
    }
    // Rng L1109-1128.
    err(bin(Value::int_v(10), Value::unit_v(), OpCode::RngNextInt),
        "missing capability rng.seeded", "rng nocap L1108");
    err_any(bare(OpCode::RngNextInt), "rng underflow token",
            Caps{"rng.seeded"});
    Chunk r1;
    r1.emit_constant(Value::unit_v());
    r1.emit(OpCode::RngNextInt);
    err(r1, "stack underflow", "rng underflow bound L1119",
        Caps{"rng.seeded"});
    err(bin(Value::bool_v(true), Value::unit_v(), OpCode::RngNextInt),
        "rng max must be Int", "rng nonint L1123", Caps{"rng.seeded"});
    err(bin(Value::int_v(0), Value::unit_v(), OpCode::RngNextInt),
        "rng max must be > 0", "rng zero L1127", Caps{"rng.seeded"});
    err(bin(Value::int_v(-3), Value::unit_v(), OpCode::RngNextInt),
        "rng max must be > 0", "rng neg", Caps{"rng.seeded"});
    // Tty L1016-1100.
    err(bare(OpCode::TtyClear), "missing capability io.tty",
        "ttyclear nocap");
    err(bare(OpCode::TtyFlush), "missing capability io.tty",
        "ttyflush nocap");
    Chunk tc;
    tc.emit(OpCode::TtyClear);
    tc.emit(OpCode::Return);
    err(tc, "stack underflow", "ttyclear underflow L1023",
        Caps{"io.tty"});
    Chunk tf;
    tf.emit(OpCode::TtyFlush);
    tf.emit(OpCode::Return);
    err(tf, "stack underflow", "ttyflush underflow L1091",
        Caps{"io.tty"});
    Chunk tw;
    tw.emit(OpCode::TtyWriteAt);
    tw.emit(OpCode::Return);
    err(tw, "stack underflow", "ttywrite underflow L1040",
        Caps{"io.tty"});
    auto tty = [](Value row, Value col, Value text) {
        Chunk c;
        c.emit_constant(row);
        c.emit_constant(col);
        c.emit_constant(text);
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::TtyWriteAt);
        c.emit(OpCode::Return);
        return c;
    };
    err(tty(Value::bool_v(true), Value::int_v(0),
            Value::string_v("x")),
        "tty coordinates must be Int", "tty coord type L1060",
        Caps{"io.tty"});
    err(tty(Value::int_v(0), Value::int_v(0), Value::int_v(1)),
        "tty text must be String", "tty text type L1064",
        Caps{"io.tty"});
    err(tty(Value::int_v(-1), Value::int_v(0), Value::string_v("x")),
        "tty coordinates must be >= 0", "tty neg L1068",
        Caps{"io.tty"});
    err(tty(Value::int_v(1000), Value::int_v(0), Value::string_v("x")),
        "tty coordinates out of bounds (max 999)", "tty oor L1072",
        Caps{"io.tty"});
    { // Happy TtyClear+WriteAt+Flush (buffer flush writes to cout).
        Chunk c;
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::TtyClear);
        c.emit(OpCode::Pop);
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::string_v("hi"));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::TtyWriteAt);
        c.emit(OpCode::Pop);
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::TtyFlush);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"io.tty"});
        if (!r.ok)
        {
            fail(std::string("tty happy: ") + r.error);
        }
    }
    // PythonCall L1602-1674 (opt-in gate first, then capability).
    err(bare(OpCode::PythonCall), "python interop not enabled",
        "python no opt-in L1602");
    err(bare(OpCode::PythonCall), "python capability required",
        "python nocap L1603", Caps{}, python_opts());
    (void)setenv("CURLEE_PYTHON_RUNNER", "/nonexistent-vm-cov5", 1);
    err_any(bare(OpCode::PythonCall), "python runner fail L1658",
            Caps{"python.ffi"}, python_opts());
    (void)setenv("CURLEE_BWRAP", "/nonexistent-vm-cov5", 1);
    err_any(bare(OpCode::PythonCall), "python sandbox fail L1670",
            Caps{"python.ffi", "python.sandbox"}, python_opts());
    (void)unsetenv("CURLEE_BWRAP");
    (void)unsetenv("CURLEE_PYTHON_RUNNER");
}

static void check_fs_guards()
{
    namespace fs = std::filesystem;
    const auto tmp = fs::temp_directory_path() / "vm_cov5_fs";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const auto old_cwd = fs::current_path();
    fs::current_path(tmp);
    { std::ofstream("hello.txt") << "abc"; }
    fs::create_directory("adir");
    auto rd = [](Value path) {
        Chunk c;
        c.emit_constant(path);
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::FsReadText);
        c.emit(OpCode::Return);
        return c;
    };
    auto wr = [](Value p, Value content) {
        Chunk c;
        c.emit_constant(p);
        c.emit_constant(content);
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::FsWriteText);
        c.emit(OpCode::Return);
        return c;
    };
    err(rd(Value::string_v("hello.txt")), "missing capability fs.read",
        "fsread nocap L870");
    err(wr(Value::string_v("o.txt"), Value::string_v("x")),
        "missing capability fs.write", "fswrite nocap L952");
    Chunk fu;
    fu.emit(OpCode::FsReadText);
    fu.emit(OpCode::Return);
    err(fu, "stack underflow", "fsread underflow L876",
        Caps{"fs.read"});
    Chunk fu2;
    fu2.emit_constant(Value::unit_v());
    fu2.emit(OpCode::FsReadText);
    fu2.emit(OpCode::Return);
    err(fu2, "stack underflow", "fsread underflow2 L882",
        Caps{"fs.read"});
    err(rd(Value::int_v(1)), "fs path must be String",
        "fsread path type L886", Caps{"fs.read"});
    err(rd(Value::string_v("/abs/path")), "invalid fs path",
        "fsread invalid L890", Caps{"fs.read"});
    err(rd(Value::string_v("../escape")), "invalid fs path",
        "fsread dotdot", Caps{"fs.read"});
    err(rd(Value::string_v("missing.txt")), "fs file not found",
        "fsread missing L902", Caps{"fs.read"});
    err(rd(Value::string_v("adir")), "fs read failed",
        "fsread dir L906", Caps{"fs.read"});
    { // no owner-read permission
        std::ofstream("noperm.txt") << "x";
        fs::permissions("noperm.txt", fs::perms::none);
        err(rd(Value::string_v("noperm.txt")), "fs access denied",
            "fsread noperm L910", Caps{"fs.read"});
        fs::permissions("noperm.txt", fs::perms::owner_read);
    }
    {
        const auto r = run_caps(rd(Value::string_v("hello.txt")),
                                Caps{"fs.read"});
        if (!r.ok || r.value.string_value != "abc")
        {
            fail("fsread happy L945");
        }
    }
    Chunk wu;
    wu.emit(OpCode::FsWriteText);
    wu.emit(OpCode::Return);
    err(wu, "stack underflow", "fswrite underflow L958",
        Caps{"fs.write"});
    Chunk wu2;
    wu2.emit_constant(Value::unit_v());
    wu2.emit(OpCode::FsWriteText);
    wu2.emit(OpCode::Return);
    err(wu2, "stack underflow", "fswrite underflow2 L964",
        Caps{"fs.write"});
    Chunk wu3;
    wu3.emit_constant(Value::string_v("x"));
    wu3.emit_constant(Value::unit_v());
    wu3.emit(OpCode::FsWriteText);
    wu3.emit(OpCode::Return);
    err(wu3, "stack underflow", "fswrite underflow3 L969",
        Caps{"fs.write"});
    err(wr(Value::int_v(1), Value::string_v("x")),
        "fs path must be String", "fswrite path type L974",
        Caps{"fs.write"});
    err(wr(Value::string_v("o.txt"), Value::int_v(1)),
        "fs content must be String", "fswrite content L978",
        Caps{"fs.write"});
    err(wr(Value::string_v("/abs"), Value::string_v("x")),
        "invalid fs path", "fswrite invalid L982", Caps{"fs.write"});
    err(wr(Value::string_v("big.txt"),
           Value::string_v(std::string(1024 * 1024 + 1, 'x'))),
        "fs content too large", "fswrite large L986", Caps{"fs.write"});
    err(wr(Value::string_v("no_dir_xyz/o.txt"), Value::string_v("x")),
        "fs access denied", "fswrite nodir L999", Caps{"fs.write"});
    {
        const auto r = run_caps(
            wr(Value::string_v("out.txt"), Value::string_v("data")),
            Caps{"fs.write"});
        if (!r.ok)
        {
            fail(std::string("fswrite happy: ") + r.error);
        }
    }
    fs::current_path(old_cwd);
    fs::remove_all(tmp);
}

static Value null_vec()
{
    Value v;
    v.kind = vm::ValueKind::Vec;
    return v;
}
static Value null_arr()
{
    Value v;
    v.kind = vm::ValueKind::Array;
    return v;
}
static Value null_set()
{
    Value v;
    v.kind = vm::ValueKind::Set;
    return v;
}

static void check_collection_guards()
{
    // VecNew/Bool L1137-1276: underflow, non-Int, negative.
    for (OpCode op : {OpCode::VecNew, OpCode::VecNewBool})
    {
        err_any(bare(op), "vecnew underflow");
        err(one(Value::bool_v(true), op), "vec max length must be Int",
            "vecnew type");
        err(one(Value::int_v(-1), op), "vec max length must be >= 0",
            "vecnew neg");
    }
    // VecLen/Bool: underflow, non-Vec, null, wrong element kind.
    for (OpCode op : {OpCode::VecLen, OpCode::VecLenBool})
    {
        err_any(bare(op), "veclen underflow");
        err(one(Value::int_v(1), op), "vec value must be Vec",
            "veclen type");
        err(one(null_vec(), op), "vec value must be Vec", "veclen null");
    }
    err(one(Value::vec_v(2, vm::VecElementKind::Bool), OpCode::VecLen),
        "vec value must be Vec<Int>", "veclen kind");
    err(one(Value::vec_v(2, vm::VecElementKind::Int),
            OpCode::VecLenBool),
        "vec value must be Vec<Bool>", "veclenbool kind");
    // VecPush/Get/Set + Bool variants: underflow/type/kind/elem/bounds.
    auto push2 = [](Value v, Value e, OpCode op) {
        return bin(v, e, op);
    };
    err_any(bare(OpCode::VecPush), "vecpush underflow");
    err(push2(Value::int_v(1), Value::int_v(1), OpCode::VecPush),
        "vec value must be Vec", "vecpush type");
    err(push2(Value::vec_v(2, vm::VecElementKind::Bool),
              Value::int_v(1), OpCode::VecPush),
        "vec value must be Vec<Int>", "vecpush kind");
    err(push2(Value::vec_v(2), Value::bool_v(true), OpCode::VecPush),
        "vec element must be Int", "vecpush elem L1192");
    err(push2(Value::vec_v(0), Value::int_v(1), OpCode::VecPush),
        "vec capacity exceeded", "vecpush cap L1197");
    err(push2(Value::vec_v(2, vm::VecElementKind::Int),
              Value::bool_v(true), OpCode::VecPushBool),
        "vec value must be Vec<Bool>", "vecpushbool kind");
    err(push2(Value::vec_v(2, vm::VecElementKind::Bool),
              Value::int_v(1), OpCode::VecPushBool),
        "vec element must be Bool", "vecpushbool elem");
    err(push2(Value::vec_v(0, vm::VecElementKind::Bool),
              Value::bool_v(true), OpCode::VecPushBool),
        "vec capacity exceeded", "vecpushbool cap");
    // VecGet: empty vec index OOB; non-int index.
    err(bin(Value::vec_v(2), Value::int_v(0), OpCode::VecGet),
        "vec index out of bounds", "vecget oob L1222");
    err(bin(Value::vec_v(2), Value::bool_v(true), OpCode::VecGet),
        "vec index out of bounds", "vecget idx type");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::VecGet),
        "vec value must be Vec", "vecget type");
    err(bin(Value::vec_v(2, vm::VecElementKind::Bool),
            Value::int_v(0), OpCode::VecGetBool),
        "vec index out of bounds", "vecgetbool oob");
    // VecSet (3 operands): build manually.
    auto vecset = [](Value v, Value i, Value e, OpCode op) {
        Chunk c;
        c.emit_constant(v);
        c.emit_constant(i);
        c.emit_constant(e);
        c.emit(op);
        c.emit(OpCode::Return);
        return c;
    };
    err(vecset(Value::vec_v(2), Value::int_v(0), Value::bool_v(true),
               OpCode::VecSet),
        "vec element must be Int", "vecset elem L1247");
    err(vecset(Value::vec_v(2), Value::int_v(5), Value::int_v(1),
               OpCode::VecSet),
        "vec index out of bounds", "vecset oob L1252");
    err(vecset(Value::int_v(1), Value::int_v(0), Value::int_v(1),
               OpCode::VecSet),
        "vec value must be Vec", "vecset type");
    err(vecset(Value::vec_v(2, vm::VecElementKind::Bool),
               Value::int_v(0), Value::int_v(1), OpCode::VecSetBool),
        "vec element must be Bool", "vecsetbool elem L1371");
    err(vecset(Value::vec_v(2, vm::VecElementKind::Bool),
               Value::int_v(5), Value::bool_v(true), OpCode::VecSetBool),
        "vec index out of bounds", "vecsetbool oob L1376");
    err_any(bare(OpCode::VecPushBool), "vecpushbool underflow L1304");
    err_any(bare(OpCode::VecSet), "vecset underflow");
    err_any(bare(OpCode::VecGet), "vecget underflow");
    err_any(bare(OpCode::VecSetBool), "vecsetbool underflow");
    err_any(bare(OpCode::VecGetBool), "vecgetbool underflow");
    // ArrayNew L1384-1421.
    Chunk at;
    at.emit(OpCode::ArrayNew);
    err(at, "truncated array element type index", "arraynew trunc");
    Chunk ao;
    ao.emit_constant(Value::int_v(0));
    ao.emit_constant(Value::int_v(1));
    ao.emit(OpCode::ArrayNew);
    ao.emit_u16(99);
    err(ao, "array element type index out of range", "arraynew oor");
    auto arrnew = [](Value rep, Value cnt, const char* elem) {
        Chunk c;
        const auto e = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v(elem)));
        c.emit_constant(rep);
        c.emit_constant(cnt);
        c.emit(OpCode::ArrayNew);
        c.emit_u16(e);
        c.emit(OpCode::Return);
        return c;
    };
    err(arrnew(Value::int_v(0), Value::bool_v(true), "Int"),
        "array length must be Int", "arraynew len type L1411");
    err(arrnew(Value::int_v(0), Value::int_v(-1), "Int"),
        "array length must be >= 0", "arraynew neg L1415");
    err(arrnew(Value::bool_v(true), Value::int_v(2), "Int"),
        "array element must be Int or Struct", "arraynew elem L1420");
    Chunk au;
    au.add_constant(Value::string_v("Int"));
    au.emit(OpCode::ArrayNew);
    au.emit_u16(0);
    err(au, "stack underflow", "arraynew underflow L1407");
    // ArrayFromPacked L1429-1467.
    Chunk pt;
    pt.emit(OpCode::ArrayFromPacked);
    err(pt, "truncated packed array operands", "packed trunc L1432");
    auto packed = [](Value t, Value d) {
        Chunk c;
        const auto ti = static_cast<std::uint16_t>(c.add_constant(t));
        const auto di = static_cast<std::uint16_t>(c.add_constant(d));
        c.emit(OpCode::ArrayFromPacked);
        c.emit_u16(ti);
        c.emit_u16(di);
        c.emit(OpCode::Return);
        return c;
    };
    err(packed(Value::int_v(1), Value::string_v("12345678")),
        "packed array element type index out of range", "packed type");
    err(packed(Value::string_v("Int"), Value::int_v(1)),
        "packed array data index out of range", "packed data L1448");
    err(packed(Value::string_v("Int"), Value::string_v("abc")),
        "packed array data has invalid length", "packed len L1454");
    {
        std::string bytes(8, '\0');
        const std::int64_t v = 42;
        std::memcpy(bytes.data(), &v, 8);
        Chunk c = packed(Value::string_v("Int"),
                         Value::string_v(bytes));
        c.code.pop_back();
        c.spans.pop_back();
        c.emit_constant(Value::int_v(0));
        c.emit(OpCode::ArrayGet);
        c.emit(OpCode::Return);
        // packed chunk already ends with Return; rebuild instead:
        Chunk d;
        const auto ti = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("Int")));
        const auto di = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v(bytes)));
        d.emit(OpCode::ArrayFromPacked);
        d.emit_u16(ti);
        d.emit_u16(di);
        d.emit_constant(Value::int_v(0));
        d.emit(OpCode::ArrayGet);
        d.emit(OpCode::Return);
        ok_int(d, 42, "packed happy L1472");
        (void)c;
    }
    // ArrayLen/Get/Set L1477-1550.
    err_any(bare(OpCode::ArrayLen), "arraylen underflow");
    err(one(Value::int_v(1), OpCode::ArrayLen),
        "array value must be Array", "arraylen type L1487");
    err(one(null_arr(), OpCode::ArrayLen), "array value must be Array",
        "arraylen null");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::ArrayGet),
        "array value must be Array", "arrayget type L1511");
    err(bin(Value::array_v("Int", {Value::int_v(1)}),
            Value::int_v(5), OpCode::ArrayGet),
        "array index out of bounds", "arrayget oob L1516");
    err_any(bare(OpCode::ArrayGet), "arrayget underflow");
    auto arrset = [](Value a, Value i, Value v) {
        Chunk c;
        c.emit_constant(a);
        c.emit_constant(i);
        c.emit_constant(v);
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        return c;
    };
    err(arrset(Value::int_v(1), Value::int_v(0), Value::int_v(1)),
        "array value must be Array", "arrayset type L1533");
    err(arrset(Value::array_v("Int", {Value::int_v(1)}),
               Value::int_v(0), Value::bool_v(true)),
        "array element must be Int or Struct", "arrayset elem L1538");
    err(arrset(Value::array_v("Int", {Value::int_v(1)}),
               Value::int_v(9), Value::int_v(1)),
        "array index out of bounds", "arrayset oob L1543");
    err(arrset(Value::array_v("U8", {Value::int_v(1)}),
               Value::int_v(0), Value::int_v(300)),
        "narrowing store out of range", "arrayset narrow L1549");
    err(arrset(Value::array_v("U8", {Value::int_v(1)}),
               Value::int_v(0), Value::int_v(-1)),
        "narrowing store out of range", "arrayset narrow neg U8 L75");
    err(arrset(Value::array_v("U16", {Value::int_v(1)}),
               Value::int_v(0), Value::int_v(70000)),
        "narrowing store out of range", "arrayset narrow U16 L79");
    err(arrset(Value::array_v("U32", {Value::int_v(1)}),
               Value::int_v(0), Value::int_v(-1)),
        "narrowing store out of range", "arrayset narrow U32");
    err(arrset(Value::array_v("U64", {Value::int_v(1)}),
               Value::int_v(0), Value::int_v(-1)),
        "narrowing store out of range", "arrayset narrow U64 L84");
    err_any(bare(OpCode::ArraySet), "arrayset underflow");
    // SetHas/Insert L1559-1594.
    err_any(bare(OpCode::SetHasInt), "sethas underflow");
    err_any(bare(OpCode::SetInsertInt), "setinsert underflow");
    err(bin(Value::int_v(1), Value::int_v(1), OpCode::SetHasInt),
        "set value must be Set", "sethas type L1568");
    err(bin(Value::set_v(), Value::bool_v(true), OpCode::SetHasInt),
        "set value must be Int", "sethas elem L1572");
    err(bin(null_set(), Value::int_v(1), OpCode::SetHasInt),
        "set value must be Set", "sethas null");
    err(bin(Value::int_v(1), Value::int_v(1), OpCode::SetInsertInt),
        "set value must be Set", "setinsert type L1588");
    err(bin(Value::set_v(), Value::bool_v(true), OpCode::SetInsertInt),
        "set value must be Int", "setinsert elem L1592");
}

static void check_struct_enum_float_guards()
{
    auto name_op = [](OpCode op, std::uint16_t idx) {
        Chunk c;
        c.emit(op);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        return c;
    };
    // MakeStruct truncations/invalid names/underflow L1680-1730.
    Chunk ms0;
    ms0.emit(OpCode::MakeStruct);
    err(ms0, "invalid struct constructor name", "makestruct trunc");
    err(name_op(OpCode::MakeStruct, 99),
        "invalid struct constructor name", "makestruct badname L1692");
    {
        Chunk c;
        const auto sn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("S")));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(sn);
        err(c, "truncated struct constructor field count",
            "makestruct trunc count L1697");
        Chunk d;
        const auto s2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("S")));
        d.emit(OpCode::MakeStruct);
        d.emit_u16(s2);
        d.emit_u16(1);
        err(d, "truncated struct constructor field names",
            "makestruct trunc fields L1709");
        Chunk e;
        const auto s3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("S")));
        e.emit(OpCode::MakeStruct);
        e.emit_u16(s3);
        e.emit_u16(1);
        e.emit_u16(99);
        err(e, "invalid struct constructor field name",
            "makestruct badfield L1717");
        Chunk f;
        const auto s4 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("S")));
        const auto fx = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("x")));
        f.emit(OpCode::MakeStruct);
        f.emit_u16(s4);
        f.emit_u16(1);
        f.emit_u16(fx);
        f.emit(OpCode::Return);
        err(f, "stack underflow", "makestruct underflow L1729");
    }
    // GetField L1740-1784.
    Chunk gf0;
    gf0.emit(OpCode::GetField);
    err(gf0, "invalid struct field name", "getfield trunc");
    err(name_op(OpCode::GetField, 99), "invalid struct field name",
        "getfield badname L1751");
    {
        Chunk c;
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        c.emit(OpCode::Return);
        err(c, "stack underflow", "getfield underflow L1757");
        Chunk d;
        const auto f2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("x")));
        d.emit_constant(Value::int_v(1));
        d.emit(OpCode::GetField);
        d.emit_u16(f2);
        d.emit(OpCode::Return);
        err(d, "member access expects Struct", "getfield nonstruct");
        Chunk e;
        const auto f3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("y")));
        e.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        e.emit(OpCode::GetField);
        e.emit_u16(f3);
        e.emit(OpCode::Return);
        err(e, "unknown struct field", "getfield unknown L1783");
        Chunk n;
        Value sv = Value::struct_v("S", {{"x", Value::int_v(1)}});
        sv.struct_fields[0].second = nullptr;
        const auto f4 = static_cast<std::uint16_t>(
            n.add_constant(Value::string_v("x")));
        n.emit_constant(sv);
        n.emit(OpCode::GetField);
        n.emit_u16(f4);
        n.emit(OpCode::Return);
        err(n, "invalid struct field value", "getfield null L1774");
    }
    // SetField L1797-1804 (via read_field_name_operand).
    Chunk sf0;
    sf0.emit(OpCode::SetField);
    err(sf0, "invalid struct field name", "setfield trunc");
    {
        Chunk c;
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit(OpCode::SetField);
        c.emit_u16(fx);
        c.emit(OpCode::Return);
        err(c, "stack underflow", "setfield underflow L1798");
        Chunk d;
        const auto f2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("x")));
        d.emit_constant(Value::int_v(1));
        d.emit_constant(Value::int_v(2));
        d.emit(OpCode::SetField);
        d.emit_u16(f2);
        d.emit(OpCode::Return);
        err(d, "member access expects Struct", "setfield nonstruct");
        Chunk e;
        const auto f3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("y")));
        e.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        e.emit_constant(Value::int_v(2));
        e.emit(OpCode::SetField);
        e.emit_u16(f3);
        e.emit(OpCode::Return);
        err(e, "unknown struct field", "setfield unknown L1803");
    }
    // MakeEnum L1809-1853.
    Chunk me0;
    me0.emit(OpCode::MakeEnum);
    err(me0, "invalid enum constructor enum name", "makeenum trunc");
    err(name_op(OpCode::MakeEnum, 99),
        "invalid enum constructor enum name", "makeenum badenum");
    {
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        c.emit(OpCode::MakeEnum);
        c.emit_u16(en);
        err(c, "invalid enum constructor variant name",
            "makeenum trunc variant L1825");
        Chunk d;
        const auto e2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("E")));
        d.emit(OpCode::MakeEnum);
        d.emit_u16(e2);
        d.emit_u16(99);
        err(d, "invalid enum constructor variant name",
            "makeenum badvariant L1834");
        Chunk e;
        const auto e3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("E")));
        const auto v3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("A")));
        e.emit(OpCode::MakeEnum);
        e.emit_u16(e3);
        e.emit_u16(v3);
        err(e, "truncated enum constructor", "makeenum trunc L1839");
        Chunk f;
        const auto e4 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("E")));
        const auto v4 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("A")));
        f.emit(OpCode::MakeEnum);
        f.emit_u16(e4);
        f.emit_u16(v4);
        f.code.push_back(1);
        f.spans.emplace_back();
        f.emit(OpCode::Return);
        err(f, "stack underflow", "makeenum underflow L1849");
    }
    // EnumIs/Unwrap name guards + mismatch/payload L1894-1951.
    for (OpCode op : {OpCode::EnumIs, OpCode::EnumUnwrap})
    {
        Chunk t;
        t.emit(op);
        err_any(t, "enum trunc name");
        err_any(name_op(op, 99), "enum bad name");
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        c.emit(op);
        c.emit_u16(en);
        err_any(c, "enum trunc variant");
        Chunk d;
        const auto e2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("E")));
        d.emit(op);
        d.emit_u16(e2);
        d.emit_u16(99);
        err_any(d, "enum bad variant");
        Chunk u;
        const auto e3 = static_cast<std::uint16_t>(
            u.add_constant(Value::string_v("E")));
        const auto v3 = static_cast<std::uint16_t>(
            u.add_constant(Value::string_v("A")));
        u.emit(op);
        u.emit_u16(e3);
        u.emit_u16(v3);
        u.emit(OpCode::Return);
        err(u, "stack underflow", "enum underflow L1890/1937");
    }
    {
        // EnumIs on non-enum pushes false L1894-1896.
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::EnumIs);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, {});
        if (!r.ok || r.value.bool_value)
        {
            fail("enumis non-enum L1895");
        }
        Chunk u;
        const auto e2 = static_cast<std::uint16_t>(
            u.add_constant(Value::string_v("E")));
        const auto v2 = static_cast<std::uint16_t>(
            u.add_constant(Value::string_v("A")));
        u.emit_constant(Value::enum_v("E", "B", Value::int_v(1)));
        u.emit(OpCode::EnumUnwrap);
        u.emit_u16(e2);
        u.emit_u16(v2);
        u.emit(OpCode::Return);
        err(u, "enum unwrap variant mismatch", "unwrap mismatch");
        Chunk u2;
        const auto e3 = static_cast<std::uint16_t>(
            u2.add_constant(Value::string_v("E")));
        const auto v3 = static_cast<std::uint16_t>(
            u2.add_constant(Value::string_v("A")));
        u2.emit_constant(Value::enum_v("E", "A"));
        u2.emit(OpCode::EnumUnwrap);
        u2.emit_u16(e3);
        u2.emit_u16(v3);
        u2.emit(OpCode::Return);
        err(u2, "enum unwrap missing payload", "unwrap nopayload");
    }
    // Float guards L1960-2054.
    for (OpCode op : {OpCode::AddFloat, OpCode::SubFloat,
                      OpCode::MulFloat, OpCode::DivFloat})
    {
        err_any(bare(op), "float arith underflow L1965");
        err(bin(Value::int_v(1), Value::int_v(2), op),
            "float arithmetic expects two same-width operands",
            "float arith type L1971");
        err(bin(Value::f32_v(1.0F), Value::f64_v(2.0), op),
            "float arithmetic expects two same-width operands",
            "float arith mixed L1971");
    }
    for (OpCode op : {OpCode::EqualFloat, OpCode::NotEqualFloat,
                      OpCode::LessFloat, OpCode::LessEqualFloat,
                      OpCode::GreaterFloat, OpCode::GreaterEqualFloat})
    {
        err_any(bare(op), "float cmp underflow L2011");
        err(bin(Value::int_v(1), Value::int_v(2), op),
            "float comparison expects two same-width operands",
            "float cmp type L2017");
        err(bin(Value::f32_v(1.0F), Value::f64_v(2.0), op),
            "float comparison expects two same-width operands",
            "float cmp mixed");
    }
    err_any(bare(OpCode::NegFloat), "negfloat underflow L1985");
    err(un(Value::int_v(1), OpCode::NegFloat),
        "neg expects an F32 or F64 value", "negfloat type L1990");
    {
        const auto r = run_caps(
            un(Value::f32_v(2.5F), OpCode::NegFloat), {});
        if (!r.ok || r.value.float_value != -2.5)
        {
            fail("negfloat f32 L1994");
        }
    }
    err_any(bare(OpCode::ToF32), "tof32 underflow");
    err_any(bare(OpCode::ToF64), "tof64 underflow");
    err(un(Value::bool_v(true), OpCode::ToF64),
        "float conversion expects an Int, F32 or F64 value",
        "tof64 type L2050");
    err(un(Value::string_v("x"), OpCode::ToF32),
        "float conversion expects an Int, F32 or F64 value",
        "tof32 type");
    {
        const auto r = run_caps(un(Value::f64_v(2.5), OpCode::ToF32), {});
        if (!r.ok || r.value.kind != vm::ValueKind::F32)
        {
            fail("tof32 happy");
        }
    }
}

static void check_remaining_happy()
{
    // float_apply F32/F64 all ops L136-156; float cmp branches
    // L2026-2028; ToF64 widening L2053.
    for (OpCode op : {OpCode::AddFloat, OpCode::SubFloat,
                      OpCode::MulFloat, OpCode::DivFloat})
    {
        const auto r1 = run_caps(
            bin(Value::f32_v(6.0F), Value::f32_v(2.0F), op), {});
        const auto r2 = run_caps(
            bin(Value::f64_v(6.0), Value::f64_v(2.0), op), {});
        if (!r1.ok || !r2.ok)
        {
            fail("float_apply all widths");
        }
    }
    {
        const auto le = run_caps(bin(Value::f64_v(1.0),
                                     Value::f64_v(2.0),
                                     OpCode::LessEqualFloat), {});
        const auto ge = run_caps(bin(Value::f64_v(2.0),
                                     Value::f64_v(1.0),
                                     OpCode::GreaterFloat), {});
        const auto geq = run_caps(bin(Value::f64_v(2.0),
                                      Value::f64_v(2.0),
                                      OpCode::GreaterEqualFloat), {});
        if (!le.ok || !le.value.bool_value || !ge.ok ||
            !ge.value.bool_value || !geq.ok || !geq.value.bool_value)
        {
            fail("float cmp branches L2026-2028");
        }
        const auto w = run_caps(un(Value::f32_v(1.5F), OpCode::ToF64),
                                {});
        if (!w.ok || w.value.kind != vm::ValueKind::F64)
        {
            fail("tof64 widen L2053");
        }
    }
    // VecGet/Set wrong-kind (Bool vec via Int ops) L1217,1243;
    // VecLenBool/PushBool/GetBool/SetBool happy L1295-1381.
    err(bin(Value::vec_v(2, vm::VecElementKind::Bool),
            Value::int_v(0), OpCode::VecGet),
        "vec value must be Vec<Int>", "vecget kind L1217");
    {
        Chunk c;
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::VecNewBool);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::bool_v(false));
        c.emit(OpCode::VecPushBool);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::bool_v(true));
        c.emit(OpCode::VecSetBool);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit(OpCode::VecLenBool);
        c.emit(OpCode::Return);
        // VecLenBool returns 1; also exercise GetBool via second run.
        const auto r = run_caps(c, {});
        if (!r.ok || r.value.int_value != 1)
        {
            fail("veclenbool happy L1295");
        }
        Chunk g;
        g.emit_constant(Value::int_v(2));
        g.emit(OpCode::VecNewBool);
        g.emit_local(OpCode::StoreLocal, 0);
        g.emit_local(OpCode::LoadLocal, 0);
        g.emit_constant(Value::bool_v(true));
        g.emit(OpCode::VecPushBool);
        g.emit(OpCode::Pop);
        g.emit_local(OpCode::LoadLocal, 0);
        g.emit_constant(Value::int_v(0));
        g.emit(OpCode::VecGetBool);
        g.emit(OpCode::Return);
        const auto gr = run_caps(g, {});
        if (!gr.ok || !gr.value.bool_value)
        {
            fail("vecgetbool happy");
        }
    }
    err(bin(Value::vec_v(2), Value::int_v(0), OpCode::VecGetBool),
        "vec value must be Vec<Bool>", "vecgetbool kind L1341");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::VecGetBool),
        "vec value must be Vec", "vecgetbool type L1337");
    // TtyWriteAt partial underflows L1045,1050,1055.
    for (int n = 1; n <= 3; ++n)
    {
        Chunk c;
        for (int i = 0; i < n; ++i)
        {
            c.emit_constant(Value::int_v(0));
        }
        // token on top for n>=1 cases: emulate missing operands by
        // pushing token last when n==3 is text-missing variant.
        c.emit(OpCode::TtyWriteAt);
        c.emit(OpCode::Return);
        err_any(c, "ttywrite partial underflow", Caps{"io.tty"});
    }
    // Python success + error-message extraction L1663,1676-1677:
    // fake runner script prints protocol JSON.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "vm_cov5_py";
    fs::create_directories(dir);
    const auto script = dir / "runner.sh";
    {
        std::ofstream(script) << "#!/bin/sh\n"
                              << "cat >/dev/null\n"
                              << "echo '{\"ok\":true}'\n";
    }
    fs::permissions(script, fs::perms::owner_all);
    (void)setenv("CURLEE_PYTHON_RUNNER", script.c_str(), 1);
    {
        Chunk c;
        c.emit(OpCode::PythonCall);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"python.ffi"}, python_opts());
        if (!r.ok)
        {
            fail(std::string("python happy L1676: ") + r.error);
        }
    }
    {
        std::ofstream(script) << "#!/bin/sh\n"
                              << "cat >/dev/null\n"
                              << "echo '{\"ok\":false,\"error\":\"boom\"}'\n";
    }
    {
        std::ofstream(script) << "#!/bin/sh\n"
                              << "cat >/dev/null\n"
                              << "echo '{\"ok\":false,\"message\":\"boom\"}'\n";
    }
    err(bare(OpCode::PythonCall), "boom", "python error msg L1663",
        Caps{"python.ffi"}, python_opts());
    (void)unsetenv("CURLEE_PYTHON_RUNNER");
    fs::remove_all(dir);
}

static void check_last_lines()
{
    // L175: SetField operand naming a non-String constant.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(1)));
        c.emit(OpCode::SetField);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        err(c, "invalid struct field name", "setfield nonstring L175");
    }
    // L209: array_length_result_for_size overflow (no allocation).
    {
        const auto r = vm::array_length_result_for_size(
            static_cast<std::size_t>(-1), std::nullopt);
        if (r.ok || r.error != "array length exceeds Int range")
        {
            fail("array_length overflow L209");
        }
    }
    // L1034 TtyWriteAt missing cap; L1243 VecSet Bool-vec kind;
    // L1308 VecPushBool non-Vec; L1363/L1367 VecSetBool guards.
    err(bare(OpCode::TtyWriteAt), "missing capability io.tty",
        "ttywrite nocap L1034");
    {
        auto vecset = [](Value v, Value i, Value e, OpCode op) {
            Chunk c;
            c.emit_constant(v);
            c.emit_constant(i);
            c.emit_constant(e);
            c.emit(op);
            c.emit(OpCode::Return);
            return c;
        };
        err(vecset(Value::vec_v(2, vm::VecElementKind::Bool),
                   Value::int_v(0), Value::int_v(1), OpCode::VecSet),
            "vec value must be Vec<Int>", "vecset kind L1243");
        err(vecset(Value::int_v(1), Value::int_v(0),
                   Value::bool_v(true), OpCode::VecSetBool),
            "vec value must be Vec", "vecsetbool type L1363");
        err(vecset(Value::vec_v(2), Value::int_v(0),
                   Value::bool_v(true), OpCode::VecSetBool),
            "vec value must be Vec<Bool>", "vecsetbool kind L1367");
        err(bin(Value::int_v(1), Value::bool_v(true),
                OpCode::VecPushBool),
            "vec value must be Vec", "vecpushbool type L1308");
    }
    // Fs L898/L920/L994: no-search dir, sparse oversize, no-write dir.
    {
        namespace fs = std::filesystem;
        const auto tmp = fs::temp_directory_path() / "vm_cov5_fs2";
        fs::remove_all(tmp);
        fs::create_directories(tmp);
        const auto old = fs::current_path();
        fs::current_path(tmp);
        fs::create_directory("locked");
        { std::ofstream("locked/f.txt") << "x"; }
        fs::permissions("locked", fs::perms::none);
        auto rd = [](const char* p) {
            Chunk c;
            c.emit_constant(Value::string_v(p));
            c.emit_constant(Value::unit_v());
            c.emit(OpCode::FsReadText);
            c.emit(OpCode::Return);
            return c;
        };
        err_any(rd("locked/f.txt"), "fs exists ec L898",
                Caps{"fs.read"});
        fs::permissions("locked", fs::perms::owner_all);
        { std::ofstream("big.bin") << "x"; }
        fs::resize_file("big.bin", 1024 * 1024 + 1);
        err(rd("big.bin"), "fs file too large", "fs large L920",
            Caps{"fs.read"});
        fs::create_directory("nowrite");
        fs::permissions("nowrite", fs::perms::owner_read |
                                         fs::perms::owner_exec);
        Chunk w;
        w.emit_constant(Value::string_v("nowrite/o.txt"));
        w.emit_constant(Value::string_v("x"));
        w.emit_constant(Value::unit_v());
        w.emit(OpCode::FsWriteText);
        w.emit(OpCode::Return);
        err(w, "fs access denied", "fswrite parent noperm L994",
            Caps{"fs.write"});
        fs::permissions("nowrite", fs::perms::owner_all);
        fs::current_path(old);
        fs::remove_all(tmp);
    }
    // Python L1651 timeout (500ms), L1655 oversize, L1671 sandbox.
    {
        namespace fs = std::filesystem;
        const auto dir = fs::temp_directory_path() / "vm_cov5_py2";
        fs::create_directories(dir);
        const auto script = dir / "runner.sh";
        {
            std::ofstream(script) << "#!/bin/sh\nsleep 2\n";
        }
        fs::permissions(script, fs::perms::owner_all);
        (void)setenv("CURLEE_PYTHON_RUNNER", script.c_str(), 1);
        err(bare(OpCode::PythonCall), "python runner timed out",
            "python timeout L1651", Caps{"python.ffi"}, python_opts());
        {
            std::ofstream(script)
                << "#!/bin/sh\ncat >/dev/null\n"
                << "head -c 1100000 /dev/zero | tr '\\0' 'x'\n";
        }
        err(bare(OpCode::PythonCall), "python runner output too large",
            "python oversize L1655", Caps{"python.ffi"}, python_opts());
        const auto bw = dir / "bwrap.sh";
        {
            std::ofstream(bw) << "#!/bin/sh\necho garbage\n";
        }
        fs::permissions(bw, fs::perms::owner_all);
        (void)setenv("CURLEE_BWRAP", bw.c_str(), 1);
        err(bare(OpCode::PythonCall), "python sandbox failed",
            "python sandbox L1671",
            Caps{"python.ffi", "python.sandbox"}, python_opts());
        (void)unsetenv("CURLEE_BWRAP");
        (void)unsetenv("CURLEE_PYTHON_RUNNER");
        fs::remove_all(dir);
    }
}

int main()
{
    check_prologue_wrappers();
    check_arith_guards();
    check_control_guards();
    check_io_guards();
    check_fs_guards();
    check_collection_guards();
    check_struct_enum_float_guards();
    check_remaining_happy();
    check_last_lines();
    std::cout << "vm_cov5_tests: all passed\n";
    return 0;
}

