// SPDX-License-Identifier: Apache-2.0
//
// curlee_rt_hosted: hosted runtime for `curlee build --target hosted-c`.
//
// Every bound and message mirrors the VM (src/vm/vm.cpp) so a hosted
// executable observes the same behavior as `curlee run`: line cap 4096
// ("stdin line too long"), file cap 1 MiB ("fs file too large" /
// "fs content too large"), path cap 512 with the same relative-path
// rules ("invalid fs path"), tty coordinates in [0, 999], and the same
// LCG constants for `rng.seeded`. The VM buffers tty output and prints
// it on flush; so does this runtime.

#include "rt_hosted.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// Bounds shared with the VM (src/vm/vm_helpers.h).
#define CURLEE_HOSTED_MAX_FS_BYTES ((unsigned long long)1048576)
#define CURLEE_HOSTED_MAX_FS_PATH ((unsigned long long)512)
#define CURLEE_HOSTED_MAX_LINE ((unsigned long long)4096)
#define CURLEE_HOSTED_MAX_TTY_LINES ((unsigned long long)4096)
#define CURLEE_HOSTED_DEFAULT_SEED ((unsigned long long)0x9e3779b97f4a7c15ULL)
#define CURLEE_HOSTED_RNG_MULT ((unsigned long long)6364136223846793005ULL)

static const char* g_baked_caps = "";
static int g_has_seed = 0;
static unsigned long long g_baked_seed = 0;
static unsigned long long g_rng_state = CURLEE_HOSTED_DEFAULT_SEED;

// Buffered virtual-screen log (mirrors the VM's tty_buffer): clear and
// write_at append marker lines; flush prints and clears them.
static char** g_tty_lines = NULL;
static unsigned long long g_tty_count = 0;
static unsigned long long g_tty_capacity = 0;

CURLEE_HOSTED_NORETURN void curlee_panic(const char* msg)
{
    fprintf(stderr, "curlee: %s\n", msg);
    exit(1);
}

static void* checked_malloc(unsigned long long n)
{
    void* p = malloc((size_t)n == 0 ? 1 : (size_t)n);
    if (p == NULL)
    {
        curlee_panic("out of memory");
    }
    return p;
}

// True when `cap` names an exact token of the blank/comma-separated
// `list`. Capability names never contain blanks or commas, so token
// comparison is exact.
static int cap_in_list(const char* list, const char* cap)
{
    const size_t want = strlen(cap);
    if (want == 0)
    {
        return 0;
    }
    const char* p = list;
    while (*p != '\0')
    {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == ',')
        {
            ++p;
        }
        if (*p == '\0')
        {
            break;
        }
        const char* start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' &&
               *p != ',')
        {
            ++p;
        }
        if ((size_t)(p - start) == want && memcmp(start, cap, want) == 0)
        {
            return 1;
        }
    }
    return 0;
}

int curlee_cap_allowed(const char* cap)
{
    if (!cap_in_list(g_baked_caps, cap))
    {
        return 0;
    }
    const char* env = getenv("CURLEE_CAPS");
    if (env == NULL)
    {
        return 1;
    }
    return cap_in_list(env, cap);
}

// Fail closed when a gated builtin runs without its capability. The
// build already rejects this statically; the runtime check enforces
// CURLEE_CAPS narrowing for hand-linked units.
static void require_cap(const char* cap)
{
    if (!curlee_cap_allowed(cap))
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "capability not granted: %s", cap);
        curlee_panic(msg);
    }
}

void curlee_hosted_init(const char* baked_caps, int has_seed,
                        unsigned long long seed)
{
    g_baked_caps = baked_caps != NULL ? baked_caps : "";
    g_has_seed = has_seed;
    g_baked_seed = seed;
    g_rng_state = has_seed ? seed : CURLEE_HOSTED_DEFAULT_SEED;
    const char* env_seed = getenv("CURLEE_SEED");
    if (env_seed != NULL)
    {
        char* end = NULL;
        const unsigned long long parsed = strtoull(env_seed, &end, 10);
        if (end == env_seed || *end != '\0')
        {
            curlee_panic("invalid CURLEE_SEED");
        }
        g_rng_state = parsed;
        g_has_seed = 1;
    }
}

// Mirrors vm_detail::is_valid_fs_path exactly: interior runs of `/`
// collapse like std::filesystem components, so only `.` and `..`
// components reject. Backslashes are ordinary filename bytes here,
// exactly as in the VM.
int curlee_fs_path_valid(const char* path, unsigned long long len)
{
    if (path == NULL || len == 0 || len > CURLEE_HOSTED_MAX_FS_PATH)
    {
        return 0;
    }
    // The remainder treats `path` as a NUL-terminated C string of
    // exactly `len` bytes: no missing terminator, no interior NUL.
    if (path[len] != '\0' || strlen(path) != (size_t)len)
    {
        return 0;
    }
    // Absolute paths escape the working directory.
    if (path[0] == '/')
    {
        return 0;
    }
    const char* p = path;
    while (*p != '\0')
    {
        const char* slash = strchr(p, '/');
        size_t part = slash != NULL ? (size_t)(slash - p) : strlen(p);
        if (part == 1 && p[0] == '.')
        {
            return 0;
        }
        if (part == 2 && p[0] == '.' && p[1] == '.')
        {
            return 0;
        }
        if (slash == NULL)
        {
            break;
        }
        p = slash + 1;
    }
    return 1;
}

int curlee_tty_coords_valid(int64_t row, int64_t col)
{
    return row >= 0 && col >= 0 && row <= 999 && col <= 999;
}

curlee_str curlee_str_from_cstr(const char* s)
{
    curlee_str out;
    out.data = s != NULL ? s : "";
    out.len = (int64_t)strlen(out.data);
    return out;
}

curlee_str curlee_str_concat(curlee_str a, curlee_str b)
{
    const unsigned long long total =
        (unsigned long long)a.len + (unsigned long long)b.len;
    char* buf = (char*)checked_malloc(total + 1);
    memcpy(buf, a.data, (size_t)a.len);
    memcpy(buf + a.len, b.data, (size_t)b.len);
    buf[total] = '\0';
    curlee_str out;
    out.data = buf;
    out.len = (int64_t)total;
    return out;
}

int curlee_str_equal(curlee_str a, curlee_str b)
{
    if (a.len != b.len)
    {
        return 0;
    }
    return memcmp(a.data, b.data, (size_t)a.len) == 0;
}

void curlee_print_int(int64_t v)
{
    require_cap("io.stdout");
    printf("%lld\n", (long long)v);
}

void curlee_print_bool(int v)
{
    require_cap("io.stdout");
    printf("%s\n", v ? "true" : "false");
}

void curlee_print_str(curlee_str s)
{
    require_cap("io.stdout");
    fwrite(s.data, 1, (size_t)s.len, stdout);
    fputc('\n', stdout);
}

curlee_str curlee_read_line(void)
{
    require_cap("io.stdin");
    char* buf = (char*)checked_malloc(CURLEE_HOSTED_MAX_LINE + 3);
    unsigned long long n = 0;
    int c = 0;
    while (n < CURLEE_HOSTED_MAX_LINE + 1)
    {
        c = getchar();
        if (c == EOF || c == '\n')
        {
            break;
        }
        buf[n++] = (char)c;
    }
    if (n > CURLEE_HOSTED_MAX_LINE)
    {
        // Drain the over-long line so the next read starts clean, then
        // fail exactly like the VM ("stdin line too long").
        while (c != EOF && c != '\n')
        {
            c = getchar();
        }
        curlee_panic("stdin line too long");
    }
    buf[n] = '\0';
    curlee_str out;
    out.data = buf;
    out.len = (int64_t)n;
    return out;
}

static int has_owner_read(const char* path)
{
    struct stat st;
    if (stat(path, &st) != 0)
    {
        // Mirror the VM: an unstatable path reads as permitted here so
        // the open below reports the failure instead.
        return 1;
    }
    return (st.st_mode & S_IRUSR) != 0;
}

static int has_owner_write(const char* path)
{
    struct stat st;
    if (stat(path, &st) != 0)
    {
        return 1;
    }
    return (st.st_mode & S_IWUSR) != 0;
}

curlee_str curlee_fs_read_text(curlee_str path)
{
    require_cap("fs.read");
    if (!curlee_fs_path_valid(path.data, (unsigned long long)path.len))
    {
        curlee_panic("invalid fs path");
    }
    struct stat st;
    if (stat(path.data, &st) != 0)
    {
        curlee_panic("fs file not found");
    }
    if (S_ISDIR(st.st_mode))
    {
        curlee_panic("fs read failed");
    }
    if (!has_owner_read(path.data))
    {
        curlee_panic("fs access denied");
    }
    if ((unsigned long long)st.st_size > CURLEE_HOSTED_MAX_FS_BYTES)
    {
        curlee_panic("fs file too large");
    }
    FILE* in = fopen(path.data, "rb");
    if (in == NULL)
    {
        curlee_panic("fs access denied");
    }
    const unsigned long long size = (unsigned long long)st.st_size;
    char* buf = (char*)checked_malloc(size + 1);
    if (size > 0 && fread(buf, 1, (size_t)size, in) != (size_t)size)
    {
        fclose(in);
        curlee_panic("fs read failed");
    }
    fclose(in);
    buf[size] = '\0';
    curlee_str out;
    out.data = buf;
    out.len = (int64_t)size;
    return out;
}

void curlee_fs_write_text(curlee_str path, curlee_str content)
{
    require_cap("fs.write");
    if (!curlee_fs_path_valid(path.data, (unsigned long long)path.len))
    {
        curlee_panic("invalid fs path");
    }
    if ((unsigned long long)content.len > CURLEE_HOSTED_MAX_FS_BYTES)
    {
        curlee_panic("fs content too large");
    }
    // Mirror the VM: a non-writable existing parent denies the write.
    char* parent = (char*)checked_malloc((unsigned long long)path.len + 1);
    memcpy(parent, path.data, (size_t)path.len + 1);
    char* slash = strrchr(parent, '/');
    if (slash != NULL)
    {
        *slash = '\0';
        if (*parent != '\0' && !has_owner_write(parent))
        {
            curlee_panic("fs access denied");
        }
    }
    FILE* out = fopen(path.data, "wb");
    if (out == NULL)
    {
        curlee_panic("fs access denied");
    }
    if (content.len > 0 &&
        fwrite(content.data, 1, (size_t)content.len, out) !=
            (size_t)content.len)
    {
        fclose(out);
        curlee_panic("fs write failed");
    }
    if (fclose(out) != 0)
    {
        curlee_panic("fs write failed");
    }
}

// The VM escapes `"` and `\` when buffering tty text; the hosted log
// matches it byte for byte. Returns the escaped length.
static unsigned long long escape_tty_text(const char* data,
                                          unsigned long long len, char* out)
{
    unsigned long long n = 0;
    for (unsigned long long i = 0; i < len; ++i)
    {
        if (data[i] == '\\' || data[i] == '"')
        {
            out[n++] = '\\';
        }
        out[n++] = data[i];
    }
    return n;
}

// Buffered lines: copies plus a parallel length array (the length is
// authoritative — text may hold NULs, exactly like the VM's buffer).
static unsigned long long* g_tty_lens = NULL;

static void tty_push_line(const char* data, unsigned long long len)
{
    require_cap("io.tty");
    if (g_tty_count >= CURLEE_HOSTED_MAX_TTY_LINES)
    {
        curlee_panic("tty buffer full");
    }
    if (g_tty_count == g_tty_capacity)
    {
        const unsigned long long next =
            g_tty_capacity == 0 ? 16 : g_tty_capacity * 2;
        char** grown =
            (char**)realloc(g_tty_lines, (size_t)next * sizeof(char*));
        unsigned long long* grown_lens = (unsigned long long*)realloc(
            g_tty_lens, (size_t)next * sizeof(unsigned long long));
        if (grown == NULL || grown_lens == NULL)
        {
            curlee_panic("out of memory");
        }
        g_tty_lines = grown;
        g_tty_lens = grown_lens;
        g_tty_capacity = next;
    }
    char* copy = (char*)checked_malloc(len + 1);
    memcpy(copy, data, (size_t)len);
    copy[len] = '\0';
    g_tty_lines[g_tty_count] = copy;
    g_tty_lens[g_tty_count] = len;
    ++g_tty_count;
}

void curlee_tty_clear(void)
{
    tty_push_line("[tty.clear]", 11);
}

void curlee_tty_write_at(int64_t row, int64_t col, curlee_str text)
{
    // The capability gate runs before argument validation, exactly
    // like the VM.
    require_cap("io.tty");
    if (!curlee_tty_coords_valid(row, col))
    {
        if (row < 0 || col < 0)
        {
            curlee_panic("tty coordinates must be >= 0");
        }
        curlee_panic("tty coordinates out of bounds (max 999)");
    }
    char prefix[128];
    const int prefix_len =
        snprintf(prefix, sizeof(prefix),
                 "[tty.write_at row=%lld col=%lld text=\"", (long long)row,
                 (long long)col);
    const unsigned long long text_len = (unsigned long long)text.len;
    const unsigned long long total =
        (unsigned long long)prefix_len + text_len * 2 + 2;
    char* line = (char*)checked_malloc(total + 1);
    memcpy(line, prefix, (size_t)prefix_len);
    const unsigned long long escaped =
        escape_tty_text(text.data, text_len, line + prefix_len);
    line[prefix_len + escaped] = '"';
    line[prefix_len + escaped + 1] = ']';
    tty_push_line(line, prefix_len + escaped + 2);
}

void curlee_tty_flush(void)
{
    require_cap("io.tty");
    for (unsigned long long i = 0; i < g_tty_count; ++i)
    {
        fwrite(g_tty_lines[i], 1, (size_t)g_tty_lens[i], stdout);
        fputc('\n', stdout);
    }
    fflush(stdout);
    g_tty_count = 0;
}

int64_t curlee_rng_next_int(int64_t max_exclusive)
{
    require_cap("rng.seeded");
    if (max_exclusive <= 0)
    {
        curlee_panic("rng max must be > 0");
    }
    g_rng_state = g_rng_state * CURLEE_HOSTED_RNG_MULT + 1;
    return (int64_t)(g_rng_state % (unsigned long long)max_exclusive);
}
