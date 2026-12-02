// SPDX-License-Identifier: Apache-2.0
//
// `curlee build` option parsing and validation. Included after
// cli_impl.ipp in cli.cpp (same translation unit), so the usage printers,
// `cmd_build`, and the `curlee::cli_detail` helpers defined there are
// visible here without new includes.
namespace curlee::cli
{
namespace
{

// Parsed `curlee build` options. Defaults match the historical CLI:
// freestanding C to `out.c` for x86_64 at -O2.
struct BuildOptions
{
    std::string target = "freestanding-c";
    std::string output = "out.c";
    std::string arch = "x86_64";
    std::string opt_level = "2";
    bool to_stdout = false;
    bool link = false;
    bool output_explicit = false;
    bool arch_explicit = false;
    std::optional<std::filesystem::path> root;
    std::vector<std::string> positional;
    std::vector<curlee::parser::BuildDefine> defines;
    curlee::runtime::Capabilities build_caps;
    std::optional<std::uint64_t> build_seed;
    bool deny_unproven = false;
    curlee::verification::StrictOverflowMode strict_overflow_mode =
        curlee::verification::StrictOverflowMode::Off;
    std::vector<std::filesystem::path> stdlib_roots =
        detail::default_stdlib_roots();
};

// Reports a usage error and returns its exit code. Keeps every flag
// parser small; message text matches the historical CLI byte for byte.
int usage_error(const std::string& message)
{
    std::cerr << "error: " << message << "\n\n";
    print_usage(std::cerr);
    return kExitUsage;
}

// Per-flag parsers return 0 (not this flag), 1 (handled), or kExitUsage
// (already reported; the dispatcher returns it).
int parse_build_target(std::string_view a,
                       const std::vector<std::string_view>& args,
                       std::size_t& i, BuildOptions& opts)
{
    if (a == "--target")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected target after --target");
        }
        opts.target = std::string(args[i + 1]);
        i += 2;
        return 1;
    }
    if (a.starts_with("--target="))
    {
        const auto value = a.substr(std::string_view("--target=").size());
        if (value.empty())
        {
            return usage_error("expected target after --target=");
        }
        opts.target = std::string(value);
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_link(std::string_view a,
                     const std::vector<std::string_view>&,
                     std::size_t& i, BuildOptions& opts)
{
    // `--link` produces a bootable kernel ELF (verify -> codegen -> cc
    // -> assemble crt0.S -> ld -T linker.ld) instead of plain C.
    if (a == "--link")
    {
        opts.link = true;
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_arch(std::string_view a,
                     const std::vector<std::string_view>& args,
                     std::size_t& i, BuildOptions& opts)
{
    // `--arch` selects the kernel architecture for --link: x86_64
    // (default, 64-bit PVH/multiboot2) or i386 (fully 32-bit ELF,
    // auto-links the bundled libgcc32 helpers — issue #288).
    if (a == "--arch")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected arch after --arch");
        }
        opts.arch = std::string(args[i + 1]);
        opts.arch_explicit = true;
        i += 2;
        return 1;
    }
    if (a.starts_with("--arch="))
    {
        const auto value = a.substr(std::string_view("--arch=").size());
        if (value.empty())
        {
            return usage_error("expected arch after --arch=");
        }
        opts.arch = std::string(value);
        opts.arch_explicit = true;
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_opt_level(std::string_view a,
                          const std::vector<std::string_view>& args,
                          std::size_t& i, BuildOptions& opts)
{
    // `--opt-level <level>` selects the --link C optimization level
    // (issue #291): 0, 1, 2, 3, s, or z (default: 2).
    if (a == "--opt-level")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected level after --opt-level");
        }
        if (!is_valid_opt_level(args[i + 1]))
        {
            return usage_error(
                std::string("unsupported opt level: ") +
                std::string(args[i + 1]) +
                " (supported: 0, 1, 2, 3, s, z)");
        }
        opts.opt_level = std::string(args[i + 1]);
        i += 2;
        return 1;
    }
    if (a.starts_with("--opt-level="))
    {
        const auto value =
            a.substr(std::string_view("--opt-level=").size());
        if (value.empty())
        {
            return usage_error("expected level after --opt-level=");
        }
        if (!is_valid_opt_level(value))
        {
            return usage_error(
                std::string("unsupported opt level: ") +
                std::string(value) +
                " (supported: 0, 1, 2, 3, s, z)");
        }
        opts.opt_level = std::string(value);
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_opt_alias(std::string_view a,
                          const std::vector<std::string_view>&,
                          std::size_t& i, BuildOptions& opts)
{
    // `-O<level>` is a GCC-style alias (`curlee build --link -O2 ...`).
    if (a.starts_with("-O"))
    {
        const auto value = a.substr(std::string_view("-O").size());
        if (value.empty())
        {
            return usage_error("expected level after -O");
        }
        if (!is_valid_opt_level(value))
        {
            return usage_error(
                std::string("unsupported opt level: ") +
                std::string(value) +
                " (supported: 0, 1, 2, 3, s, z)");
        }
        opts.opt_level = std::string(value);
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_define(std::string_view a,
                       const std::vector<std::string_view>& args,
                       std::size_t& i, BuildOptions& opts)
{
    // `--define NAME=VALUE` injects a build-time integer constant
    // (issue #296). Repeatable; duplicates are errors.
    if (a == "--define")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected NAME=VALUE after --define");
        }
        const std::string msg =
            add_build_define(opts.defines, args[i + 1]);
        if (!msg.empty())
        {
            return usage_error(msg);
        }
        i += 2;
        return 1;
    }
    if (a.starts_with("--define="))
    {
        const auto value = a.substr(std::string_view("--define=").size());
        if (value.empty())
        {
            return usage_error("expected NAME=VALUE after --define=");
        }
        const std::string msg = add_build_define(opts.defines, value);
        if (!msg.empty())
        {
            return usage_error(msg);
        }
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_cap(std::string_view a,
                    const std::vector<std::string_view>& args,
                    std::size_t& i, BuildOptions& opts)
{
    // `--cap <capability>` bakes a hosted capability into the binary
    // (repeatable; `--capability` is an alias). Hosted targets only.
    if (a == "--cap" || a == "--capability")
    {
        if (i + 1 >= args.size())
        {
            return usage_error(
                std::string("expected capability name after ") +
                std::string(a));
        }
        opts.build_caps.insert(std::string(args[i + 1]));
        i += 2;
        return 1;
    }
    if (a.starts_with("--cap="))
    {
        const auto cap = a.substr(std::string_view("--cap=").size());
        if (cap.empty())
        {
            return usage_error(
                "expected capability name after --cap=");
        }
        opts.build_caps.insert(std::string(cap));
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_seed(std::string_view a,
                     const std::vector<std::string_view>& args,
                     std::size_t& i, BuildOptions& opts)
{
    // `--seed <n>` bakes the RNG seed into a hosted build that bakes
    // `rng.seeded` (mirrors the `run` gate: required then, ignored
    // otherwise). Hosted targets only.
    if (a == "--seed")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected integer after --seed");
        }
        const auto parsed = parse_u64(args[i + 1]);
        if (!parsed.has_value())
        {
            return usage_error(
                "expected non-negative integer for --seed");
        }
        opts.build_seed = *parsed;
        i += 2;
        return 1;
    }
    if (a.starts_with("--seed="))
    {
        const auto raw = a.substr(std::string_view("--seed=").size());
        const auto parsed = parse_u64(raw);
        if (!parsed.has_value())
        {
            return usage_error(
                "expected non-negative integer for --seed=");
        }
        opts.build_seed = *parsed;
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_output(std::string_view a,
                       const std::vector<std::string_view>& args,
                       std::size_t& i, BuildOptions& opts)
{
    if (a == "-o" || a == "--output")
    {
        if (i + 1 >= args.size())
        {
            return usage_error(
                std::string("expected path after ") + std::string(a));
        }
        opts.output = std::string(args[i + 1]);
        opts.to_stdout = (opts.output == "-");
        opts.output_explicit = true;
        i += 2;
        return 1;
    }
    if (a.starts_with("--output="))
    {
        const auto value = a.substr(std::string_view("--output=").size());
        if (value.empty())
        {
            return usage_error("expected path after --output=");
        }
        opts.output = std::string(value);
        opts.to_stdout = (opts.output == "-");
        opts.output_explicit = true;
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_root(std::string_view a,
                     const std::vector<std::string_view>& args,
                     std::size_t& i, BuildOptions& opts)
{
    if (a == "--root")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected path after --root");
        }
        opts.root = std::filesystem::path(std::string(args[i + 1]));
        i += 2;
        return 1;
    }
    if (a.starts_with("--root="))
    {
        const auto value = a.substr(std::string_view("--root=").size());
        if (value.empty())
        {
            return usage_error("expected path after --root=");
        }
        opts.root = std::filesystem::path(std::string(value));
        ++i;
        return 1;
    }
    return 0;
}

int parse_build_stdlib_root(std::string_view a,
                            const std::vector<std::string_view>& args,
                            std::size_t& i, BuildOptions& opts)
{
    if (a == "--stdlib-root")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected path after --stdlib-root");
        }
        opts.stdlib_roots.push_back(std::string(args[i + 1]));
        i += 2;
        return 1;
    }
    if (a.starts_with("--stdlib-root="))
    {
        const auto value =
            a.substr(std::string_view("--stdlib-root=").size());
        if (value.empty())
        {
            return usage_error("expected path after --stdlib-root=");
        }
        opts.stdlib_roots.push_back(std::string(value));
        ++i;
        return 1;
    }
    return 0;
}

// `--deny-unproven` (issue #381): fail the build when any array
// access or narrowing store is not proven sound for every loop
// iteration, instead of emitting runtime-guarded code.
int parse_build_deny_unproven(std::string_view a,
                              const std::vector<std::string_view>&,
                              std::size_t& i, BuildOptions& opts)
{
    if (a == "--deny-unproven")
    {
        opts.deny_unproven = true;
        ++i;
        return 1;
    }
    return 0;
}

// `--strict-overflow-all` (issue #381) is shorthand for
// `--strict-overflow=error`: every function is checked as if marked
// `strict_overflow`, and any unprovable operation fails the build.
int parse_build_strict_overflow(std::string_view a,
                                const std::vector<std::string_view>& args,
                                std::size_t& i, BuildOptions& opts)
{
    if (a == "--strict-overflow-all")
    {
        opts.strict_overflow_mode =
            curlee::verification::StrictOverflowMode::Error;
        ++i;
        return 1;
    }
    if (a.starts_with("--strict-overflow="))
    {
        const auto value =
            a.substr(std::string_view("--strict-overflow=").size());
        const std::string msg = parse_strict_overflow_mode(
            value, opts.strict_overflow_mode);
        if (!msg.empty())
        {
            return usage_error(msg);
        }
        ++i;
        return 1;
    }
    if (a == "--strict-overflow")
    {
        if (i + 1 >= args.size())
        {
            return usage_error("expected warn or error after --strict-overflow");
        }
        const std::string msg = parse_strict_overflow_mode(
            args[i + 1], opts.strict_overflow_mode);
        if (!msg.empty())
        {
            return usage_error(msg);
        }
        i += 2;
        return 1;
    }
    return 0;
}

using BuildFlagParser = int (*)(std::string_view,
                                const std::vector<std::string_view>&,
                                std::size_t&, BuildOptions&);

// Tries each per-flag parser in order. Returns 0 (no flag matched),
// 1 (handled; keep parsing), or kExitUsage (already reported).
int dispatch_build_flag(std::string_view a,
                        const std::vector<std::string_view>& args,
                        std::size_t& i, BuildOptions& opts)
{
    static const BuildFlagParser parsers[] = {
        parse_build_target, parse_build_link,
        parse_build_arch, parse_build_opt_level,
        parse_build_opt_alias, parse_build_define,
        parse_build_cap, parse_build_seed,
        parse_build_output, parse_build_root,
        parse_build_stdlib_root, parse_build_deny_unproven,
        parse_build_strict_overflow,
    };
    for (const auto parse : parsers)
    {
        const int rc = parse(a, args, i, opts);
        if (rc != 0)
        {
            return rc;
        }
    }
    return 0;
}

// Validates the target/arch/link combination. Hosted targets build
// native executables; only freestanding links a kernel ELF.
int validate_build_targets(const BuildOptions& opts)
{
    const bool is_hosted_c = (opts.target == "hosted-c");
    const bool is_hosted_exe = (opts.target == "hosted-exe");
    const bool is_hosted = is_hosted_c || is_hosted_exe;
    if (opts.target != "freestanding-c" && !is_hosted)
    {
        return usage_error(
            std::string("unsupported build target: ") + opts.target +
            " (supported: freestanding-c, hosted-c, hosted-exe)");
    }
    // `--arch` selects the kernel architecture for freestanding --link
    // only; hosted targets build native executables.
    if (is_hosted && opts.arch_explicit)
    {
        return usage_error(
            "--arch is only supported with --target freestanding-c");
    }
    // `--target hosted-c` emits C only; `--target hosted-exe` natively
    // compiles and links it (and so requires --link).
    if (is_hosted_c && opts.link)
    {
        return usage_error(
            "curlee build --target hosted-c does not support --link "
            "(use --target hosted-exe to build a native executable)");
    }
    if (is_hosted_exe && !opts.link)
    {
        return usage_error(
            "curlee build --target hosted-exe requires --link (-o <exe>)");
    }
    return kExitOk;
}

// Validates the bake flags and the remaining target-independent options.
int validate_build_grants(const BuildOptions& opts)
{
    const bool is_hosted = opts.target == "hosted-c" ||
                           opts.target == "hosted-exe";
    // `--cap` bakes hosted capabilities into the binary; the freestanding
    // target has no baked allowlist.
    if (!is_hosted && !opts.build_caps.empty())
    {
        return usage_error(
            "--cap is only supported with hosted build targets "
            "(--target hosted-c or --target hosted-exe)");
    }
    // `--seed` bakes the RNG seed for a hosted build that bakes
    // `rng.seeded`; the freestanding target has no hosted runtime.
    if (!is_hosted && opts.build_seed.has_value())
    {
        return usage_error(
            "--seed is only supported with hosted build targets "
            "(--target hosted-c or --target hosted-exe)");
    }
    if (opts.arch != "x86_64" && opts.arch != "i386")
    {
        return usage_error(
            std::string("unsupported build arch: ") + opts.arch +
            " (supported: x86_64, i386)");
    }
    // `--link` needs an explicit output path so the user cannot
    // accidentally overwrite a default `out.c` with a linked artifact.
    if (opts.link && !opts.output_explicit)
    {
        return usage_error(
            "curlee build --link requires an output file "
            "(-o <kernel.elf>)");
    }
    return kExitOk;
}

int run_build_command(const std::vector<std::string_view>& args,
                      DiagOutputFormat diag_format)
{
    BuildOptions opts;
    for (std::size_t i = 0; i < args.size();)
    {
        const std::string_view a = args[i];
        // `curlee build --help` prints the build usage and exits 0.
        if (a == "--help" || a == "-h")
        {
            print_build_usage(std::cout);
            return kExitOk;
        }
        // `--` ends option parsing so a file named like an option
        // (or `-`) can be built.
        if (a == "--")
        {
            for (++i; i < args.size(); ++i)
            {
                opts.positional.push_back(std::string(args[i]));
            }
            break;
        }
        const int rc = dispatch_build_flag(a, args, i, opts);
        if (rc != 0)
        {
            if (rc != 1)
            {
                return rc;
            }
            continue;
        }
        if (a.starts_with('-'))
        {
            return usage_error(
                std::string("unknown option: ") + std::string(a));
        }
        opts.positional.push_back(std::string(a));
        ++i;
    }
    if (opts.positional.size() != 1)
    {
        return usage_error(
            "expected curlee build [--target freestanding-c] "
            "[-o out] <entry.curlee>");
    }
    if (const int rc = validate_build_targets(opts); rc != kExitOk)
    {
        return rc;
    }
    if (const int rc = validate_build_grants(opts); rc != kExitOk)
    {
        return rc;
    }
    auto entry_path =
        cli_detail::rooted_entry_path(opts.root, opts.positional[0]);
    return cmd_build(entry_path, opts.output, opts.stdlib_roots,
                     opts.to_stdout, opts.link, opts.arch, diag_format,
                     opts.defines, opts.opt_level, opts.target,
                     opts.build_caps, opts.build_seed, opts.deny_unproven,
                     opts.strict_overflow_mode);
}

} // namespace
} // namespace curlee::cli
