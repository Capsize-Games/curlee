// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    [[nodiscard]] bool CEmitter::program_uses_box(const Program& program)
    {
        // Null-safe expression scan (box_in_expr/box_in_stmt): forged-AST
        // defense tests null out child pointers, so this cannot use the
        // unchecked generic walk.
        for (const auto& s : program.structs)
        {
            for (const auto& field : s.fields)
            {
                if (field.type.is_box)
                {
                    return true;
                }
            }
        }
        for (const auto& s : program.statics)
        {
            if (s.type.is_box)
            {
                return true;
            }
        }
        for (const auto& f : program.functions)
        {
            if (f.is_ghost)
            {
                continue;
            }
            if ((f.return_type.has_value() && f.return_type->is_box) ||
                std::any_of(f.params.begin(), f.params.end(),
                            [](const Function::Param& p)
                            { return p.type.is_box; }))
            {
                return true;
            }
            if (block_uses_box(f.body))
            {
                return true;
            }
        }
        return false;
    }

    void CEmitter::emit_box_runtime()
    {
        writer_.line("/* Bounded Box arena: 1 MiB, 64 slots, */");
        writer_.line("/* 8-byte budget unit per element. */");
        writer_.line("typedef struct {");
        writer_.line("    int64_t len;");
        writer_.line("    int64_t offset;");
        writer_.line("    int64_t slot;");
        writer_.line("    uint64_t gen;");
        writer_.line("    int32_t ok;");
        writer_.line("    int32_t elem_size;");
        writer_.line("} curlee_box;");
        writer_.line("static uint64_t curlee_box_arena_words[131072];");
        writer_.line("static int64_t curlee_box_slot_offset[64];");
        writer_.line("static int64_t curlee_box_slot_size[64];");
        writer_.line("static int64_t curlee_box_slot_len[64];");
        writer_.line("static uint64_t curlee_box_slot_gen[64];");
        writer_.line("static int32_t curlee_box_slot_elem[64];");
        writer_.line("static int32_t curlee_box_slot_used[64];");
        writer_.line("static uint64_t curlee_box_next_gen = 1;");
        writer_.line("static inline unsigned char *curlee_box_bytes(void)");
        writer_.open_brace();
        writer_.line("return (unsigned char *)(void *)");
        writer_.line("    curlee_box_arena_words;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline curlee_box curlee_box_failed(void)");
        writer_.open_brace();
        writer_.line("curlee_box b;");
        writer_.line("b.len = 0; b.offset = -1; b.slot = -1;");
        writer_.line("b.gen = 0; b.ok = 0; b.elem_size = 0;");
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_store(int64_t off,");
        writer_.line("    const void *src, int32_t n)");
        writer_.open_brace();
        writer_.line("const unsigned char *s =");
        writer_.line("    (const unsigned char *)src;");
        writer_.line("unsigned char *a = curlee_box_bytes();");
        writer_.line("for (int32_t i = 0; i < n; i++)");
        writer_.open_brace();
        writer_.line("a[off + i] = s[i];");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_load(int64_t off,");
        writer_.line("    void *dst, int32_t n)");
        writer_.open_brace();
        writer_.line("unsigned char *d = (unsigned char *)dst;");
        writer_.line("unsigned char *a = curlee_box_bytes();");
        writer_.line("for (int32_t i = 0; i < n; i++)");
        writer_.open_brace();
        writer_.line("d[i] = a[off + i];");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        emit_box_alloc_raw();
        emit_box_accessors();
    }

    void CEmitter::emit_box_alloc_placement_scan()
    {
        // First-fit placement scan for the bounded Box arena: find the
        // lowest 8-aligned offset with room for `need` bytes, skipping
        // occupied slot ranges. Emits straight-line C; no locals cross
        // the extraction boundary (everything goes through writer_).
        writer_.line("int64_t need = len * (int64_t)elem_size;");
        writer_.line("int64_t cand = 0;");
        writer_.line("if (need > 0)");
        writer_.open_brace();
        writer_.line("for (;;)");
        writer_.open_brace();
        writer_.line("cand = (cand + 7) & ~(int64_t)7;");
        writer_.line("if (cand + need > 1048576)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("int64_t jump = -1;");
        writer_.line("for (int64_t i = 0; i < 64; i++)");
        writer_.open_brace();
        writer_.line("if (!curlee_box_slot_used[i]) continue;");
        writer_.line("int64_t s = curlee_box_slot_offset[i];");
        writer_.line("int64_t e = s + curlee_box_slot_size[i];");
        writer_.line("if (cand < e && s < cand + need)");
        writer_.open_brace();
        writer_.line("jump = e;");
        writer_.line("break;");
        writer_.close_brace();
        writer_.close_brace();
        writer_.line("if (jump < 0) break;");
        writer_.line("cand = jump;");
        writer_.close_brace();
        writer_.close_brace();
    }

    void CEmitter::emit_box_alloc_raw()
    {
        writer_.line("static inline curlee_box curlee_box_alloc_raw(");
        writer_.line("    int64_t len, int32_t elem_size)");
        writer_.open_brace();
        writer_.line("if (len < 0 || len > 131072)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("int64_t slot = -1;");
        writer_.line("int64_t used_elems = 0;");
        writer_.line("for (int64_t i = 0; i < 64; i++)");
        writer_.open_brace();
        writer_.line("if (curlee_box_slot_used[i])");
        writer_.open_brace();
        writer_.line("used_elems += curlee_box_slot_len[i];");
        writer_.close_brace();
        writer_.line("else if (slot < 0)");
        writer_.open_brace();
        writer_.line("slot = i;");
        writer_.close_brace();
        writer_.close_brace();
        writer_.line("if (slot < 0 || len > 131072 - used_elems)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        emit_box_alloc_placement_scan();
        writer_.line("if (curlee_box_next_gen == 0)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("uint64_t gen = curlee_box_next_gen++;");
        writer_.line("curlee_box_slot_used[slot] = 1;");
        writer_.line("curlee_box_slot_offset[slot] = cand;");
        writer_.line("curlee_box_slot_size[slot] = need;");
        writer_.line("curlee_box_slot_len[slot] = len;");
        writer_.line("curlee_box_slot_gen[slot] = gen;");
        writer_.line("curlee_box_slot_elem[slot] = elem_size;");
        writer_.line("curlee_box b;");
        writer_.line("b.len = len; b.offset = cand; b.slot = slot;");
        writer_.line("b.gen = gen; b.ok = 1; b.elem_size = elem_size;");
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
    }

    void CEmitter::emit_box_accessors()
    {
        writer_.line("static inline void curlee_box_require(curlee_box b,");
        writer_.line("    int32_t elem_size)");
        writer_.open_brace();
        writer_.line("if (!b.ok || b.slot < 0 || b.slot >= 64 ||");
        writer_.line("    !curlee_box_slot_used[b.slot] ||");
        writer_.line("    curlee_box_slot_gen[b.slot] != b.gen ||");
        writer_.line("    curlee_box_slot_len[b.slot] != b.len ||");
        writer_.line("    curlee_box_slot_elem[b.slot] != elem_size ||");
        writer_.line("    b.elem_size != elem_size)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline int64_t curlee_box_len(curlee_box b)");
        writer_.open_brace();
        writer_.line("return b.ok ? b.len : 0;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline int curlee_box_is_ok(curlee_box b)");
        writer_.open_brace();
        writer_.line("return b.ok ? 1 : 0;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_free_owner(curlee_box b)");
        writer_.open_brace();
        writer_.line("if (!b.ok || b.slot < 0 || b.slot >= 64)");
        writer_.open_brace();
        writer_.line("return;");
        writer_.close_brace();
        writer_.line("if (!curlee_box_slot_used[b.slot] ||");
        writer_.line("    curlee_box_slot_gen[b.slot] != b.gen)");
        writer_.open_brace();
        writer_.line("return;");
        writer_.close_brace();
        writer_.line("curlee_box_slot_used[b.slot] = 0;");
        writer_.close_brace();
        writer_.newline();
        struct BoxKind
        {
            const char* suffix;
            const char* c_type;
            const char* size;
            const char* max_text;
        };
        const BoxKind kinds[] = {{"i64", "int64_t", "8", nullptr},
                                 {"u8", "uint8_t", "1", "255"},
                                 {"u16", "uint16_t", "2", "65535"},
                                 {"u32", "uint32_t", "4", "4294967295"},
                                 {"u64", "uint64_t", "8", nullptr}};
        for (const auto& k : kinds)
        {
            emit_box_kind(k.suffix, k.c_type, k.size, k.max_text);
        }
    }

    void CEmitter::emit_box_kind(const char* suffix, const char* c_type,
                       const char* size, const char* max_text)
    {
        const std::string sfx(suffix);
        const bool is_u64 = sfx == "u64";
        const std::string init_type = is_u64 ? "uint64_t" : "int64_t";
        writer_.line("static inline curlee_box curlee_box_new_" + sfx +
                     "(int64_t len, " + init_type + " init)");
        writer_.open_brace();
        if (max_text != nullptr)
        {
            writer_.line(std::string("if (init < 0 || init > ") +
                         max_text + ")");
            writer_.open_brace();
            writer_.line("curlee_panic(\"narrowing store out of range\");");
            writer_.close_brace();
        }
        writer_.line("curlee_box b = curlee_box_alloc_raw(len, " +
                     std::string(size) + ");");
        writer_.line("if (!b.ok) return b;");
        writer_.line(std::string(c_type) + " v = (" + c_type + ")init;");
        writer_.line("for (int64_t i = 0; i < b.len; i++)");
        writer_.open_brace();
        writer_.line("curlee_box_store(b.offset + i * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.close_brace();
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
        writer_.line(std::string("static inline ") + c_type +
                     " curlee_box_get_" + sfx +
                     "(curlee_box b, int64_t idx)");
        writer_.open_brace();
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line("if (idx < 0 || idx >= b.len)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.line(std::string(c_type) + " v = 0;");
        writer_.line("curlee_box_load(b.offset + idx * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_set_" + sfx +
                     "(curlee_box b, int64_t idx, " + init_type +
                     " value)");
        writer_.open_brace();
        if (max_text != nullptr)
        {
            writer_.line(std::string("if (value < 0 || value > ") +
                         max_text + ")");
            writer_.open_brace();
            writer_.line("curlee_panic(\"narrowing store out of range\");");
            writer_.close_brace();
        }
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line("if (idx < 0 || idx >= b.len)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.line(std::string(c_type) + " v = (" + c_type + ")value;");
        writer_.line("curlee_box_store(b.offset + idx * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.close_brace();
        writer_.newline();
        writer_.line(std::string("static inline ") + c_type +
                     " *curlee_box_data_" + sfx + "(curlee_box b)");
        writer_.open_brace();
        writer_.line("if (!b.ok)");
        writer_.open_brace();
        writer_.line(std::string("return (") + c_type +
                     " *)(void *)curlee_box_bytes();");
        writer_.close_brace();
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line(std::string("return (") + c_type + " *)(void *)");
        writer_.line("(curlee_box_bytes() + b.offset);");
        writer_.close_brace();
        writer_.newline();
    }

} // namespace curlee::codegen
