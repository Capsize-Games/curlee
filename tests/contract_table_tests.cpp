// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/verification/contract_table.h>
#include <iostream>
#include <string>

namespace
{

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

curlee::verification::ContractInterface make_iface(
    curlee::types::TypeKind result = curlee::types::TypeKind::Int)
{
    curlee::verification::ContractInterface iface;
    iface.decl = nullptr;
    iface.params = {curlee::types::TypeKind::Int};
    iface.result = result;
    return iface;
}

} // namespace

int main()
{
    using curlee::verification::ContractTable;

    // Fully-qualified keys join the module path and the function name.
    if (ContractTable::qualified_key("m.mod", "get") != "m.mod.get")
    {
        fail("expected qualified key m.mod.get");
    }

    ContractTable table;
    if (!table.empty() || table.size() != 0)
    {
        fail("expected a fresh table to be empty");
    }

    // Unqualified registration behaves like the verifier's merged view.
    const auto first = table.emplace("get", make_iface());
    if (!first.second || !table.contains("get") || table.size() != 1)
    {
        fail("expected emplace to publish get");
    }

    // Qualified registration attributes the interface to its module.
    const auto qualified =
        table.emplace(ContractTable::qualified_key("m.mod", "get"), make_iface());
    if (!qualified.second || table.size() != 2)
    {
        fail("expected emplace to publish m.mod.get");
    }
    if (table.lookup_qualified("m.mod", "get") == nullptr)
    {
        fail("expected qualified lookup to find m.mod.get");
    }
    if (table.lookup_qualified("m.mod", "put") != nullptr)
    {
        fail("expected qualified lookup to miss unknown entries");
    }
    if (table.lookup("get") == nullptr || table.lookup("missing") != nullptr)
    {
        fail("expected plain lookup to hit get and miss missing");
    }

    // Duplicate publishes keep the first interface (duplicates are rejected
    // upstream, by the resolver).
    const auto again = table.emplace("get", make_iface(curlee::types::TypeKind::Bool));
    if (again.second)
    {
        fail("expected duplicate emplace to report failure");
    }
    if (table.lookup("get")->result != curlee::types::TypeKind::Int)
    {
        fail("expected duplicate emplace to keep the first interface");
    }

    // Iteration is deterministic (ordered by key).
    table.emplace("apple", make_iface());
    if (table.begin()->first != "apple")
    {
        fail("expected ordered iteration to start with apple");
    }
    if (table.find("get") == table.end() || table.find("zz") != table.end())
    {
        fail("expected find to hit get and miss zz");
    }

    // The const view exposes the same ordered lookup.
    const ContractTable& frozen = table;
    if (frozen.begin()->first != "apple" || frozen.find("get") == frozen.end())
    {
        fail("expected const view to iterate and find");
    }

    std::cout << "OK\n";
    return 0;
}
