// SPDX-License-Identifier: Apache-2.0
// Physical range frames (issue #341): `modifies phys[START..END]` parsing,
// the address/width helpers, and the declared/effective/violation sets.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>

#include "../src/verification/effect_recorder.h"
#include "../src/verification/static_effects_detail.h"

namespace det = curlee::verification::detail;
namespace P = curlee::parser;
using curlee::verification::BodyEffects;
using curlee::verification::FrameViolation;
using curlee::verification::PhysFrame;
using curlee::verification::PhysRange;
using curlee::verification::PhysWriteSite;
using curlee::verification::StaticNames;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect(bool cond, const char* what)
{
    if (!cond)
    {
        fail(what);
    }
}

using TokenVec = std::vector<curlee::lexer::Token>;

static TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokenVec>(std::move(lexed));
}

static P::Program parse_ok(const std::string& src, const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = P::parse(toks);
    if (!std::holds_alternative<P::Program>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::move(std::get<P::Program>(parsed));
}

static bool parse_fails_with(const std::string& src, const std::string& needle)
{
    const TokenVec toks = lex_ok(src, "the program under test");
    const auto parsed = P::parse(toks);
    const auto* diags =
        std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
    if (diags == nullptr)
    {
        return false;
    }
    for (const auto& d : *diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

static const P::ModifiesPhysRange* sole_range(const P::Function& f)
{
    if (!f.modifies.has_value() || f.modifies->size() != 1)
    {
        return nullptr;
    }
    return std::get_if<P::ModifiesPhysRange>(&(*f.modifies)[0]);
}

// `phys[START..END]` and `phys[START..BASE+LEN]` parse to half-open ranges
// and round-trip through the dumper; a bare `phys` stays a static name.
static void check_parse_phys_ranges()
{
    // The source outlives the program: the AST views into it.
    const std::string src =
        "static s: Int = 0;\n"
        "fn f() -> Unit [ modifies s, phys[0x1000..0x1100]; ] {\n"
        "  s = 1;\n"
        "}\n"
        "fn g() -> Unit [ modifies phys[0x3000..0x3000+64]; ] {\n"
        "}\n"
        "fn h() -> Unit [ modifies phys[4096..4160]; ] {\n"
        "}\n"
        "fn u() -> Unit [ modifies phys[0X10..0X20]; ] {\n"
        "}\n"
        "fn main() -> Unit {\n"
        "}\n";
    const auto prog = parse_ok(src, "phys ranges");
    expect(prog.functions[0].modifies.has_value() &&
               prog.functions[0].modifies->size() == 2,
           "mixed entries");
    expect(std::get_if<P::ModifiesName>(&(*prog.functions[0].modifies)[0]) !=
               nullptr,
           "first entry is a name");
    const auto* range =
        std::get_if<P::ModifiesPhysRange>(&(*prog.functions[0].modifies)[1]);
    expect(range != nullptr, "second entry is a range");
    expect(range->start == 0x1000 && range->end == 0x1100, "hex bounds");
    expect(range->start_lexeme == "0x1000" && range->end_lexeme == "0x1100" &&
               range->len_lexeme.empty(),
           "hex lexemes kept");
    const auto* len_range = sole_range(prog.functions[1]);
    expect(len_range != nullptr, "len-form entry is a range");
    expect(len_range->start == 0x3000 && len_range->end == 0x3040,
           "+LEN end is exclusive");
    expect(len_range->end_lexeme == "0x3000" && len_range->len_lexeme == "64",
           "+LEN lexemes kept");
    const auto* dec_range = sole_range(prog.functions[2]);
    expect(dec_range != nullptr && dec_range->start == 4096 &&
               dec_range->end == 4160,
           "decimal bounds");
    const auto* upper_range = sole_range(prog.functions[3]);
    expect(upper_range != nullptr && upper_range->start == 0x10 &&
               upper_range->end == 0x20,
           "uppercase hex bounds");
    const std::string dumped = P::dump(prog);
    if (dumped.find("modifies s, phys[0x1000..0x1100];") == std::string::npos)
    {
        fail("dump missing the mixed clause");
    }
    if (dumped.find("modifies phys[0x3000..0x3000+64];") == std::string::npos)
    {
        fail("dump missing the +LEN clause");
    }
    if (dumped.find("modifies phys[4096..4160];") == std::string::npos)
    {
        fail("dump missing the decimal clause");
    }
}

// Malformed ranges fail precisely.
static void check_parse_phys_range_errors()
{
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[0x1000..]; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected an address literal in 'phys[..]' range"))
    {
        fail("expected a missing end to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[..0x1100]; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected an address literal in 'phys[..]' range"))
    {
        fail("expected a missing start to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[here..0x1100]; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected an address literal in 'phys[..]' range"))
    {
        fail("expected a non-literal bound to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[0x1000 0x1100]; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected '..' in 'phys[..]' range"))
    {
        fail("expected a missing '..' to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[0x1000..0x1100; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ']' to end 'phys[..]' range"))
    {
        fail("expected a missing ']' to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys[0x1000..0x1100+]; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected an address literal in 'phys[..]' range"))
    {
        fail("expected a missing length to fail");
    }
    if (!parse_fails_with(
            "fn f() -> Unit [ modifies phys[99999999999999999999999999..0x1100]; ] {\n"
            "}\n"
            "fn main() -> Unit {\n"
            "}\n",
            "physical range bound is out of range"))
    {
        fail("expected an overflowing bound to fail");
    }
    if (!parse_fails_with(
            "fn f() -> Unit [ modifies phys[0xFFFFFFFFFFFFFFFF..0xFFFFFFFFFFFFFFFF+1]; ] {\n"
            "}\n"
            "fn main() -> Unit {\n"
            "}\n",
            "physical range wraps around the address space"))
    {
        fail("expected a wrapping length to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies phys; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected a static name in 'modifies'"))
    {
        fail("expected a bare 'phys' keyword to fail as a name");
    }
}

// The lexeme/width helpers: every spelling parses, garbage does not, and
// every width has its arm.
static void check_address_and_width_helpers()
{
    using curlee::verification::parse_phys_address_lexeme;
    using curlee::verification::phys_element_width;
    using curlee::verification::runtime_phys_write_width;
    const auto dec = parse_phys_address_lexeme("4096");
    expect(dec.has_value() && *dec == 4096, "decimal bound");
    const auto hex = parse_phys_address_lexeme("0xFD00_0000");
    expect(hex.has_value() && *hex == 0xFD000000, "hex bound with separator");
    const auto upper = parse_phys_address_lexeme("0X10");
    expect(upper.has_value() && *upper == 16, "uppercase hex");
    const auto leading_zero = parse_phys_address_lexeme("0_123");
    expect(leading_zero.has_value() && *leading_zero == 123,
           "leading zero stays decimal");
    expect(!parse_phys_address_lexeme("").has_value(), "empty bound");
    expect(!parse_phys_address_lexeme("12z").has_value(), "trailing junk");
    expect(!parse_phys_address_lexeme("0x").has_value(), "bare hex marker");
    expect(!parse_phys_address_lexeme("99999999999999999999999999").has_value(),
           "overflowing bound");
    expect(phys_element_width("U8") == 1, "U8 width");
    expect(phys_element_width("U16") == 2, "U16 width");
    expect(phys_element_width("U32") == 4, "U32 width");
    expect(phys_element_width("U64") == 8, "U64 width");
    expect(runtime_phys_write_width("phys_write_u8") == 1, "u8 width");
    expect(runtime_phys_write_width("phys_write_u16") == 2, "u16 width");
    expect(runtime_phys_write_width("phys_write_u32") == 4, "u32 width");
    expect(runtime_phys_write_width("phys_write_u64") == 8, "u64 width");
}

// Coverage is per listed range, half-open, with no silent wrap.
static void check_range_covers()
{
    using curlee::verification::phys_range_covers;
    const PhysRange range{.start = 0x1000, .end = 0x1100};
    expect(phys_range_covers(range, 0x1000, 1), "covers start");
    expect(phys_range_covers(range, 0x10FC, 4), "covers exact end");
    expect(!phys_range_covers(range, 0x0FFF, 1), "below start");
    expect(!phys_range_covers(range, 0x1100, 1), "at end");
    expect(!phys_range_covers(range, 0x10FF, 2), "spills past end");
    const PhysRange empty{.start = 0x2000, .end = 0x2000};
    expect(!phys_range_covers(empty, 0x2000, 1), "empty covers nothing");
    const PhysRange top{.start = 0xFFFFFFFFFFFFFFFEULL,
                        .end = 0xFFFFFFFFFFFFFFFFULL};
    expect(phys_range_covers(top, 0xFFFFFFFFFFFFFFFEULL, 1), "covers top");
    expect(!phys_range_covers(top, 0xFFFFFFFFFFFFFFFFULL, 1),
           "wrap is not covered");
}

static P::Function make_fn(const char* name, bool is_extern = false)
{
    P::Function f;
    f.name = name;
    f.is_extern = is_extern;
    return f;
}

static P::ModifiesPhysRange range_entry(std::uint64_t start, std::uint64_t end)
{
    return P::ModifiesPhysRange{.start = start, .end = end};
}

static void add_clause(P::Function& f, std::uint64_t start, std::uint64_t end)
{
    f.modifies = std::vector<P::ModifiesEntry>{range_entry(start, end)};
}

// Declared frames collect ranges; effective frames union them over calls;
// an `extern fn` without a clause may write anywhere.
static void check_declared_and_effective()
{
    P::Program prog;
    P::Function framed = make_fn("framed");
    framed.modifies = std::vector<P::ModifiesEntry>{
        P::ModifiesName{.name = "s"}, range_entry(0x1000, 0x1100)};
    P::Function named = make_fn("named");
    named.modifies =
        std::vector<P::ModifiesEntry>{P::ModifiesName{.name = "s"}};
    P::Function plain = make_fn("plain");
    P::Function ext = make_fn("ext", true);
    prog.functions.push_back(std::move(framed));
    prog.functions.push_back(std::move(named));
    prog.functions.push_back(std::move(plain));
    prog.functions.push_back(std::move(ext));

    const det::PhysSets declared = det::declared_phys_frames(prog);
    expect(declared.contains("framed") && declared.contains("named") &&
               !declared.contains("plain") && !declared.contains("ext") &&
               !declared.contains("nope"),
           "declared has a frame per clause");
    expect(declared.at("named").ranges.empty(), "name-only clause is empty");
    expect(declared.at("framed").ranges.size() == 1 &&
               declared.at("framed").ranges[0].start == 0x1000 &&
               !declared.at("framed").unknown,
           "declared keeps ranges only");

    det::Bodies bodies;
    BodyEffects plain_body;
    plain_body.phys_writes.push_back(
        PhysWriteSite{.addr = 0x1040, .width = 4});
    plain_body.callees.insert("ext");
    plain_body.call_sites.push_back({"ext", curlee::source::Span{1, 2}});
    bodies.emplace("plain", std::move(plain_body));
    BodyEffects framed_body;
    framed_body.callees.insert("plain");
    framed_body.callees.insert("framed");
    framed_body.call_sites.push_back({"plain", curlee::source::Span{3, 4}});
    framed_body.call_sites.push_back({"framed", curlee::source::Span{5, 6}});
    bodies.emplace("framed", std::move(framed_body));
    bodies.emplace("ext", BodyEffects{});

    const det::PhysSets effective =
        det::effective_phys_writes(prog, bodies, declared);
    expect(effective.at("framed").ranges.size() == 1 &&
               !effective.at("framed").unknown,
           "a declared frame wins over callees");
    expect(effective.at("plain").unknown, "unknown propagates from extern");
    bool found = false;
    for (const auto& r : effective.at("plain").ranges)
    {
        found = found || (r.start == 0x1040 && r.end == 0x1044);
    }
    expect(found, "direct writes propagate");
    // A clause-free function with no recorded body writes nothing.
    P::Function nobody = make_fn("nobody");
    prog.functions.push_back(std::move(nobody));
    const det::PhysSets effective2 =
        det::effective_phys_writes(prog, bodies, declared);
    expect(effective2.at("nobody").ranges.empty() &&
               !effective2.at("nobody").unknown,
           "missing body writes nothing");
}

// A recursive and diamond-shaped call graph reaches a fixed point without
// duplicating ranges.
static void check_fixed_point()
{
    P::Program prog;
    P::Function rec = make_fn("rec");
    P::Function left = make_fn("left");
    P::Function top = make_fn("top");
    P::Function ghost = make_fn("ghost");
    P::Function duo = make_fn("duo");
    P::Function ext1 = make_fn("ext1", true);
    P::Function ext2 = make_fn("ext2", true);
    prog.functions.push_back(std::move(rec));
    prog.functions.push_back(std::move(left));
    prog.functions.push_back(std::move(top));
    prog.functions.push_back(std::move(ghost));
    prog.functions.push_back(std::move(duo));
    prog.functions.push_back(std::move(ext1));
    prog.functions.push_back(std::move(ext2));

    det::Bodies bodies;
    BodyEffects rec_body;
    rec_body.phys_writes.push_back(PhysWriteSite{.addr = 0x10, .width = 1});
    rec_body.callees.insert("rec");
    rec_body.call_sites.push_back({"rec", curlee::source::Span{1, 2}});
    bodies.emplace("rec", std::move(rec_body));
    BodyEffects left_body;
    left_body.phys_writes.push_back(PhysWriteSite{.addr = 0x20, .width = 2});
    bodies.emplace("left", std::move(left_body));
    BodyEffects ghost_body;
    ghost_body.phys_writes.push_back(PhysWriteSite{.addr = 0x30, .width = 1});
    ghost_body.callees.insert("left");
    ghost_body.callees.insert("nope");
    ghost_body.call_sites.push_back({"left", curlee::source::Span{3, 4}});
    ghost_body.call_sites.push_back({"nope", curlee::source::Span{5, 6}});
    bodies.emplace("ghost", std::move(ghost_body));
    BodyEffects top_body;
    top_body.phys_writes.push_back(PhysWriteSite{.addr = 0x20, .width = 1});
    top_body.callees.insert("ghost");
    top_body.callees.insert("left");
    top_body.call_sites.push_back({"ghost", curlee::source::Span{7, 8}});
    top_body.call_sites.push_back({"left", curlee::source::Span{9, 10}});
    bodies.emplace("top", std::move(top_body));
    BodyEffects duo_body;
    duo_body.callees.insert("ext1");
    duo_body.callees.insert("ext2");
    duo_body.call_sites.push_back({"ext1", curlee::source::Span{11, 12}});
    duo_body.call_sites.push_back({"ext2", curlee::source::Span{13, 14}});
    bodies.emplace("duo", std::move(duo_body));
    bodies.emplace("ext1", BodyEffects{});
    bodies.emplace("ext2", BodyEffects{});

    const det::PhysSets declared = det::declared_phys_frames(prog);
    const det::PhysSets effective =
        det::effective_phys_writes(prog, bodies, declared);
    expect(effective.at("rec").ranges.size() == 1, "recursion terminates");
    expect(effective.at("ghost").ranges.size() == 2, "ghost unions both");
    expect(effective.at("top").ranges.size() == 3, "diamond unions ranges");
    expect(!effective.at("top").unknown, "unknown calls are skipped");
    expect(effective.at("duo").unknown && effective.at("duo").ranges.empty(),
           "two unknowns stay unknown");
}

// Frame violations: direct writes, unknown writes, and callee effects must
// each fit a listed range; extern functions and clause-free functions are
// never checked. Diagnostics sort by callee name for stability.
static void check_phys_violations()
{
    P::Program prog;
    P::Function writer = make_fn("writer");
    add_clause(writer, 0x1000, 0x1100);
    P::Function caller = make_fn("caller");
    caller.modifies = std::vector<P::ModifiesEntry>{range_entry(0, 8)};
    P::Function ext = make_fn("ext", true);
    P::Function extc = make_fn("extc", true);
    add_clause(extc, 0x1000, 0x1100);
    P::Function free = make_fn("free");
    prog.functions.push_back(std::move(writer));
    prog.functions.push_back(std::move(caller));
    prog.functions.push_back(std::move(ext));
    prog.functions.push_back(std::move(extc));
    prog.functions.push_back(std::move(free));

    det::Bodies bodies;
    BodyEffects writer_body;
    writer_body.phys_writes.push_back(PhysWriteSite{.addr = 0x1040,
                                                    .width = 4,
                                                    .at = {1, 2}});
    writer_body.phys_writes.push_back(PhysWriteSite{.addr = 0x2000,
                                                    .width = 1,
                                                    .at = {3, 4}});
    writer_body.phys_unknown_sites.push_back(curlee::source::Span{5, 6});
    writer_body.callees.insert("writer");
    writer_body.call_sites.push_back({"writer", curlee::source::Span{7, 8}});
    bodies.emplace("writer", std::move(writer_body));
    BodyEffects caller_body;
    caller_body.callees.insert("writer");
    caller_body.callees.insert("builtin");
    caller_body.callees.insert("ext");
    caller_body.call_sites.push_back({"writer", curlee::source::Span{9, 10}});
    caller_body.call_sites.push_back(
        {"builtin", curlee::source::Span{11, 12}});
    caller_body.call_sites.push_back({"ext", curlee::source::Span{13, 14}});
    caller_body.call_sites.push_back(
        {"writer", curlee::source::Span{15, 16}});
    bodies.emplace("caller", std::move(caller_body));
    bodies.emplace("ext", BodyEffects{});
    bodies.emplace("free", BodyEffects{});

    const det::PhysSets declared = det::declared_phys_frames(prog);
    const det::PhysSets effective =
        det::effective_phys_writes(prog, bodies, declared);
    expect(effective.at("ext").unknown, "clause-free extern is unknown");
    const std::vector<FrameViolation> out =
        det::phys_frame_violations(prog, bodies, declared, effective);
    // writer: one uncovered direct write, one unknown write; its covered
    // write and its covered self-call stay silent. caller: the writer range
    // does not fit [0..8); the clause-free extern is unknown; the builtin
    // (no effect entry) and the repeated writer call stay silent.
    expect(out.size() == 4, "violation count");
    expect(out[0].function == "writer" && out[0].is_phys &&
               out[0].range_start == 0x2000 && out[0].range_end == 0x2001 &&
               out[0].callee.empty() && out[0].span.start == 3,
           "direct violation");
    expect(out[1].function == "writer" && out[1].range_unknown &&
               out[1].callee.empty() && out[1].span.start == 5,
           "unknown violation");
    expect(out[2].callee == "writer" && !out[2].range_unknown &&
               out[2].range_start == 0x1000 && out[2].range_end == 0x1100 &&
               out[2].span.start == 9,
           "callee range violation");
    expect(out[3].callee == "ext" && out[3].range_unknown &&
               out[3].span.start == 13,
           "extern unknown");
}

// The body walker resolves literal handles and `let`-bound handles to
// constant ranges; anything else is an unknown write.
static void check_walker_phys_writes()
{
    // The source outlives the program: the AST views into it.
    const std::string src =
        "fn w(base: Int) -> Unit {\n"
        "  unsafe {\n"
        "    phys_write_u8(0x1000, 1);\n"
        "    phys_write_u16(base, 2);\n"
        "    phys_write_u32(0xFFFFFFFFFFFFFFFF, 3);\n"
        "    phys_write_u64(99999999999999999999999999, 4);\n"
        "    let h: Phys<U16> = phys<U16>(0x2000);\n"
        "    h.write(5);\n"
        "    h = phys<U16>(0x2010);\n"
        "    h.write(6);\n"
        "    phys<U32>(0x3000).write(8);\n"
        "    phys<U8>(99999999999999999999999999).write(9);\n"
        "    let q: Int = 1;\n"
        "    let r: Phys<U8> = phys<U8>(99999999999999999999999999);\n"
        "    r.write(7);\n"
        "  }\n"
        "  return;\n"
        "}\n"
        "fn main() -> Unit {\n"
        "}\n";
    const auto prog = parse_ok(src, "walker phys");
    const BodyEffects eff =
        curlee::verification::walk_body_effects({}, prog.functions[0]);
    expect(eff.phys_writes.size() == 3, "three constant writes");
    expect(eff.phys_writes[0].addr == 0x1000 && eff.phys_writes[0].width == 1,
           "literal runtime write");
    expect(eff.phys_writes[1].addr == 0x2000 && eff.phys_writes[1].width == 2,
           "let-bound handle write");
    expect(eff.phys_writes[2].addr == 0x3000 && eff.phys_writes[2].width == 4,
           "direct handle write");
    // base, top-of-space, overflowing, rebound-handle, and bad-literal
    // writes are all unknown.
    expect(eff.phys_unknown_sites.size() == 6, "six unknown writes");
}

// Defensive nulls in hand-built nodes fail closed instead of crashing.
static void check_null_phys_nodes()
{
    P::Function f = make_fn("w");
    P::Expr typed;
    typed.node = P::PhysWriteExpr{.base = nullptr, .value = nullptr};
    P::Expr runtime;
    runtime.node = P::RuntimePhysWriteExpr{
        .op = "phys_write_u8", .addr = nullptr, .value = nullptr};
    P::Expr read;
    read.node = P::PhysReadExpr{.base = nullptr};
    P::Expr runtime_read;
    runtime_read.node = P::RuntimePhysReadExpr{.op = "phys_read_u8",
                                               .addr = nullptr};
    P::Stmt first;
    first.node = P::ExprStmt{.expr = std::move(typed)};
    P::Stmt second;
    second.node = P::ExprStmt{.expr = std::move(runtime)};
    P::Stmt third;
    third.node = P::ExprStmt{.expr = std::move(read)};
    P::Stmt fourth;
    fourth.node = P::ExprStmt{.expr = std::move(runtime_read)};
    f.body.stmts.push_back(std::move(first));
    f.body.stmts.push_back(std::move(second));
    f.body.stmts.push_back(std::move(third));
    f.body.stmts.push_back(std::move(fourth));
    const BodyEffects eff = curlee::verification::walk_body_effects({}, f);
    expect(eff.phys_writes.empty() && eff.phys_unknown_sites.size() == 2,
           "null phys nodes are unknown");
}

// A recorder without handle state treats every named handle as unknown,
// while a primed one resolves its entries.
static void check_recorder_handles()
{
    P::Function f = make_fn("w");
    const StaticNames statics;
    det::EffectRecorder bare(statics, f);
    det::EffectRecorder primed(statics, f);
    const std::unordered_map<std::string_view,
                             std::pair<std::uint64_t, std::uint64_t>>
        handles{{"h", {0x3000, 4}}};
    primed.set_phys_handles(&handles);

    P::Expr named;
    named.node = P::PhysWriteExpr{
        .base = std::make_unique<P::Expr>(P::Expr{
            .node = P::NameExpr{.name = "h"}}),
        .value = std::make_unique<P::Expr>(P::Expr{
            .node = P::IntExpr{.lexeme = "1"}})};
    bare.expr(named);
    const BodyEffects bare_eff = bare.take();
    expect(bare_eff.phys_writes.empty() &&
               bare_eff.phys_unknown_sites.size() == 1,
           "no handle state is unknown");

    P::Expr other;
    other.node = P::PhysWriteExpr{
        .base = std::make_unique<P::Expr>(P::Expr{
            .node = P::NameExpr{.name = "q"}}),
        .value = std::make_unique<P::Expr>(P::Expr{
            .node = P::IntExpr{.lexeme = "1"}})};
    primed.expr(other);
    P::Expr hit;
    hit.node = P::PhysWriteExpr{
        .base = std::make_unique<P::Expr>(P::Expr{
            .node = P::NameExpr{.name = "h"}}),
        .value = std::make_unique<P::Expr>(P::Expr{
            .node = P::IntExpr{.lexeme = "1"}})};
    primed.expr(hit);
    // A grouped base is neither a literal nor a name: unknown.
    P::Expr grouped;
    grouped.node = P::PhysWriteExpr{
        .base = std::make_unique<P::Expr>(P::Expr{
            .node = P::GroupExpr{.inner = std::make_unique<P::Expr>(P::Expr{
                                     .node = P::NameExpr{.name = "h"}})}}),
        .value = std::make_unique<P::Expr>(P::Expr{
            .node = P::IntExpr{.lexeme = "1"}})};
    primed.expr(grouped);
    const BodyEffects primed_eff = primed.take();
    expect(primed_eff.phys_writes.size() == 1 &&
               primed_eff.phys_writes[0].addr == 0x3000 &&
               primed_eff.phys_writes[0].width == 4,
           "primed handle resolves");
    expect(primed_eff.phys_unknown_sites.size() == 2,
           "missing and grouped handles are unknown");
}

static void check_phys_writes_of()
{
    const P::Program prog;
    const auto effects = curlee::verification::compute_static_effects(prog);
    expect(effects.phys_writes.empty(), "empty program has no phys writes");
    const PhysFrame& missing = effects.phys_writes_of("nope");
    expect(missing.ranges.empty() && !missing.unknown, "unknown name");
    // The source outlives the program: the AST views into it.
    const std::string writer_src =
        "fn w() -> Unit {\n"
        "  unsafe {\n"
        "    phys_write_u8(0x1000, 1);\n"
        "  }\n"
        "  return;\n"
        "}\n"
        "fn main() -> Unit {\n"
        "}\n";
    const auto writer = parse_ok(writer_src, "writes_of program");
    const auto writer_effects =
        curlee::verification::compute_static_effects(writer);
    const PhysFrame& found = writer_effects.phys_writes_of("w");
    expect(found.ranges.size() == 1 && found.ranges[0].start == 0x1000 &&
               found.ranges[0].end == 0x1001 && !found.unknown,
           "known name resolves");
}

int main()
{
    check_parse_phys_ranges();
    check_parse_phys_range_errors();
    check_address_and_width_helpers();
    check_range_covers();
    check_declared_and_effective();
    check_fixed_point();
    check_phys_violations();
    check_walker_phys_writes();
    check_null_phys_nodes();
    check_recorder_handles();
    check_phys_writes_of();
    std::cout << "OK\n";
    return 0;
}
