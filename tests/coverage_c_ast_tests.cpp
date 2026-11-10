// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Worker C rank 14: include/curlee/parser/ast.h builtin-name predicates.
#include <cstdlib>
#include <curlee/parser/ast.h>
#include <iostream>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}
using curlee::parser::is_addr_of_builtin_name;
using curlee::parser::is_port_io_builtin_name;
using curlee::parser::is_runtime_phys_read_builtin_name;
using curlee::parser::is_runtime_phys_write_builtin_name;

static void check_port_io()
{
    for (const char* n : {"port_inb", "port_outb", "port_inw",
                          "port_outw", "port_inl", "port_outl"})
        expect(is_port_io_builtin_name(n), n);
    for (const char* n : {"", "port_in", "port_inb2", "phys_read_u8",
                          "addr_of", "PORT_INB", "port_outx"})
        expect(!is_port_io_builtin_name(n), n);
}

static void check_phys_read()
{
    for (const char* n : {"phys_read_u8", "phys_read_u16",
                          "phys_read_u32", "phys_read_u64"})
        expect(is_runtime_phys_read_builtin_name(n), n);
    for (const char* n : {"", "phys_read", "phys_read_u7",
                          "phys_write_u8", "phys_read_u8x", "phys_read_i8"})
        expect(!is_runtime_phys_read_builtin_name(n), n);
}

static void check_phys_write()
{
    for (const char* n : {"phys_write_u8", "phys_write_u16",
                          "phys_write_u32", "phys_write_u64"})
        expect(is_runtime_phys_write_builtin_name(n), n);
    for (const char* n : {"", "phys_write", "phys_write_u7",
                          "phys_read_u8", "phys_write_u8x"})
        expect(!is_runtime_phys_write_builtin_name(n), n);
}

static void check_addr_of_and_cross()
{
    expect(is_addr_of_builtin_name("addr_of"), "addr_of true");
    for (const char* n : {"", "addr", "addr_ofx", "addr_Of", "port_inb"})
        expect(!is_addr_of_builtin_name(n), n);
    // Cross-checks: a name recognised by one predicate is not
    // recognised by the others (single source of truth, no overlap).
    expect(!is_port_io_builtin_name("addr_of"), "cross port/addr");
    expect(!is_runtime_phys_read_builtin_name("port_inb"), "cross read");
    expect(!is_runtime_phys_write_builtin_name("phys_read_u8"),
           "cross write");
    expect(!is_addr_of_builtin_name("phys_write_u8"), "cross addr/write");
}

int main()
{
    check_port_io();
    check_phys_read();
    check_phys_write();
    check_addr_of_and_cross();
    std::cout << "OK\n";
    return 0;
}
