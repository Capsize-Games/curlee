// SPDX-License-Identifier: Apache-2.0
// Worker C rank 12: src/verification/static_frames.cpp direct coverage.
#include <cstdlib>
#include <iostream>
#include <string>

#include "../src/verification/static_effects_detail.h"

namespace det = curlee::verification::detail;
using curlee::parser::Function;
using curlee::parser::ModifiesEntry;
using curlee::parser::ModifiesName;
using curlee::parser::ModifiesPhysRange;
using curlee::parser::Program;
using curlee::verification::BodyEffects;
using curlee::verification::StaticNames;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}

static Function make_fn(const char* name, bool is_extern = false)
{
    Function f;
    f.name = name;
    f.is_extern = is_extern;
    return f;
}

static void check_declared_frame()
{
    Function no_clause = make_fn("a");
    StaticNames statics{"x", "y"};
    expect(!det::declared_frame(no_clause, statics).has_value(),
           "no modifies gives nullopt");
    Function with = make_fn("b");
    with.modifies = std::vector<ModifiesEntry>{
        ModifiesName{.span = {}, .name = "x"},
        ModifiesName{.span = {}, .name = "nope"},
        ModifiesName{.span = {}, .name = "y"},
        ModifiesPhysRange{.span = {},
                           .start_lexeme = "0x1000",
                           .end_lexeme = "0x1100",
                           .len_lexeme = {},
                           .start = 0x1000,
                           .end = 0x1100}};
    auto frame = det::declared_frame(with, statics);
    expect(frame.has_value() && frame->size() == 2, "frame filters");
    expect(frame->contains("x") && frame->contains("y"), "frame contents");
    Function empty = make_fn("c");
    empty.modifies = std::vector<ModifiesEntry>{};
    auto empty_frame = det::declared_frame(empty, statics);
    expect(empty_frame.has_value() && empty_frame->empty(), "empty frame");
}

static det::Bodies bodies_for(std::string_view name, BodyEffects body)
{
    det::Bodies bodies;
    bodies.emplace(name, std::move(body));
    return bodies;
}

static void check_direct_violation()
{
    Program prog;
    prog.functions.push_back(make_fn("f"));
    BodyEffects body;
    body.direct.insert("x");
    body.write_sites.emplace("x", curlee::source::Span{3, 5});
    det::Sets declared;
    declared.emplace("f", StaticNames{});
    det::Sets writes;
    writes.emplace("f", StaticNames{"x"});
    auto out = det::frame_violations(prog, bodies_for("f", body),
                                     declared, writes);
    expect(out.size() == 1, "direct violation count");
    expect(out[0].function == "f" && out[0].static_name == "x",
           "direct violation names");
    expect(out[0].span.start == 3 && out[0].callee.empty(),
           "direct violation span/callee");
}

static void check_callee_violation_and_allowed()
{
    Program prog;
    prog.functions.push_back(make_fn("caller"));
    prog.functions.push_back(make_fn("allowed"));
    BodyEffects caller;
    caller.callees.insert("helper");
    caller.call_sites.push_back({"helper", curlee::source::Span{9, 11}});
    BodyEffects allowed;
    allowed.direct.insert("x");
    det::Bodies bodies;
    bodies.emplace("caller", caller);
    bodies.emplace("allowed", allowed);
    det::Sets declared;
    declared.emplace("caller", StaticNames{});
    declared.emplace("allowed", StaticNames{"x"});
    det::Sets writes;
    writes.emplace("helper", StaticNames{"x"});
    writes.emplace("allowed", StaticNames{"x"});
    auto out = det::frame_violations(prog, bodies, declared, writes);
    expect(out.size() == 1, "callee violation count");
    expect(out[0].function == "caller" && out[0].callee == "helper",
           "callee violation callee");
    expect(out[0].span.start == 9, "callee violation span");
}

static void check_skipped_functions()
{
    Program prog;
    prog.functions.push_back(make_fn("ext", true));
    prog.functions.push_back(make_fn("plain"));
    BodyEffects body;
    body.direct.insert("x");
    det::Bodies bodies;
    bodies.emplace("ext", body);
    bodies.emplace("plain", body);
    det::Sets declared;
    declared.emplace("ext", StaticNames{});
    // plain has no declared frame, so it is skipped entirely.
    det::Sets writes;
    auto out = det::frame_violations(prog, bodies, declared, writes);
    expect(out.empty(), "extern/no-frame skipped");
    Program empty_prog;
    auto none = det::frame_violations(empty_prog, det::Bodies{},
                                      det::Sets{}, det::Sets{});
    expect(none.empty(), "empty program");
}

int main()
{
    check_declared_frame();
    check_direct_violation();
    check_callee_violation_and_allowed();
    check_skipped_functions();
    std::cout << "OK\n";
    return 0;
}
