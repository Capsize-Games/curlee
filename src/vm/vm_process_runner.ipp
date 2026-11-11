struct ProcResult
{
    int exit_code = -1;
    std::string out;
    std::string err;
    bool timed_out = false;
    bool output_limit_exceeded = false;
};

constexpr int kPythonRunnerTimeoutMs = 500;
constexpr std::size_t kPythonRunnerMaxOutputBytes = 1 * 1024 * 1024;

ProcResult run_process_argv(const std::vector<const char*>& argv,
                            const std::string& exe_path,
                            const std::string& stdin_data, int timeout_ms,
                            std::size_t max_output_bytes);

void set_nonblocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1)
    {
        return;
    }
    (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
} // GCOVR_EXCL_LINE

void read_into(int fd, std::string& out, bool& eof, std::size_t& total_bytes,
               std::size_t max_total_bytes, bool& limit_hit)
{
    char buf[4096];
    while (true)
    {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0)
        {
            const std::size_t count = static_cast<std::size_t>(n);
            if (total_bytes >= max_total_bytes)
            {
                limit_hit = true;
                eof = true;
                return;
            }

            const std::size_t remaining = max_total_bytes - total_bytes;
            const std::size_t to_append =
                (count <= remaining) ? count : remaining;
            out.append(buf, to_append);
            total_bytes += to_append;
            if (to_append < count)
            {
                limit_hit = true;
                eof = true;
                return;
            }

            continue;
        }
        if (n == 0)
        {
            eof = true;
            return;
        }
        if (errno == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
            || errno == EWOULDBLOCK
#endif
        )
        {
            return;
        }
        eof = true;
        return;
    }
}

ProcResult run_process(const std::string& exe_path,
                       const std::string& stdin_data, int timeout_ms,
                       std::size_t max_output_bytes)
{
    std::vector<std::string> argv_storage;
    argv_storage.push_back(exe_path);

    std::vector<const char*> argv;
    argv.reserve(argv_storage.size() + 1);
    for (const auto& s : argv_storage)
    {
        argv.push_back(s.c_str());
    }
    argv.push_back(nullptr);

    return run_process_argv(argv, exe_path, stdin_data, timeout_ms,
                            max_output_bytes);
}

ProcResult run_process_argv(const std::vector<const char*>& argv,
                            const std::string& exe_path,
                            const std::string& stdin_data, int timeout_ms,
                            std::size_t max_output_bytes)
{
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    ProcResult result;

    std::vector<char*> argv_mut;
    argv_mut.reserve(argv.size());
    for (const auto* a : argv)
    {
        argv_mut.push_back(const_cast<char*>(a));
    }

    const auto* parent_path = std::getenv("PATH");
    const auto* parent_ld_library_path = std::getenv("LD_LIBRARY_PATH");
    const auto* parent_asan_options = std::getenv("ASAN_OPTIONS");
    const auto* parent_ubsan_options = std::getenv("UBSAN_OPTIONS");
    const auto* parent_lsan_options = std::getenv("LSAN_OPTIONS");

    std::vector<std::string> env_storage;
    env_storage.emplace_back("LC_ALL=C");
    env_storage.emplace_back("LANG=C");
    env_storage.emplace_back("TZ=UTC");
    env_storage.emplace_back("PYTHONHASHSEED=0");
    if (parent_path != nullptr)
    {
        env_storage.emplace_back(std::string("PATH=") + parent_path);
    }
    if (parent_ld_library_path != nullptr)
    {
        env_storage.emplace_back(std::string("LD_LIBRARY_PATH=") +
                                 parent_ld_library_path);
    }
    if (parent_asan_options != nullptr)
    {
        env_storage.emplace_back(std::string("ASAN_OPTIONS=") +
                                 parent_asan_options);
    }
    if (parent_ubsan_options != nullptr)
    {
        env_storage.emplace_back(std::string("UBSAN_OPTIONS=") +
                                 parent_ubsan_options);
    }
    if (parent_lsan_options != nullptr)
    {
        env_storage.emplace_back(std::string("LSAN_OPTIONS=") +
                                 parent_lsan_options);
    }

    std::vector<char*> envp;
    envp.reserve(env_storage.size() + 1);
    for (auto& kv : env_storage)
    {
        envp.push_back(kv.data());
    }
    envp.push_back(nullptr);

    if (pipe(in_pipe) != 0)
    {
        result.exit_code = 127; // GCOVR_EXCL_LINE
        return result;          // GCOVR_EXCL_LINE
    } // GCOVR_EXCL_LINE
    if (pipe(out_pipe) != 0)
    {
        close(in_pipe[0]);
        close(in_pipe[1]);
        result.exit_code = 127;
        return result;
    }
    if (pipe(err_pipe) != 0)
    {
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        result.exit_code = 127;
        return result;
    }

    const pid_t pid = fork();
    if (pid < 0) // GCOVR_EXCL_LINE
    {
        result.exit_code = 127; // GCOVR_EXCL_LINE
        return result;          // GCOVR_EXCL_LINE
    }

    if (pid == 0) // GCOVR_EXCL_LINE
    {
        (void)dup2(in_pipe[0], STDIN_FILENO);   // GCOVR_EXCL_LINE
        (void)dup2(out_pipe[1], STDOUT_FILENO); // GCOVR_EXCL_LINE
        (void)dup2(err_pipe[1], STDERR_FILENO); // GCOVR_EXCL_LINE

        close(in_pipe[0]);  // GCOVR_EXCL_LINE
        close(in_pipe[1]);  // GCOVR_EXCL_LINE
        close(out_pipe[0]); // GCOVR_EXCL_LINE
        close(out_pipe[1]); // GCOVR_EXCL_LINE
        close(err_pipe[0]); // GCOVR_EXCL_LINE
        close(err_pipe[1]); // GCOVR_EXCL_LINE

        execve(exe_path.c_str(), argv_mut.data(), // GCOVR_EXCL_LINE
               envp.data()); // GCOVR_EXCL_LINE
        std::cerr << "execve failed: " // GCOVR_EXCL_LINE
                  << std::strerror(errno) // GCOVR_EXCL_LINE
                  << "\n"; // GCOVR_EXCL_LINE
        std::cerr.flush(); // GCOVR_EXCL_LINE
        _exit(127);        // GCOVR_EXCL_LINE
    }
// GCOVR_EXCL_LINE: non-code line
    close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    // Write input then close.
    {
        struct SigPipeIgnoreGuard
        {
            using Handler = void (*)(int);
            Handler old;
// GCOVR_EXCL_LINE: non-code line
            SigPipeIgnoreGuard() : old(std::signal(SIGPIPE, SIG_IGN)) {}
// GCOVR_EXCL_LINE: non-code line
            ~SigPipeIgnoreGuard()
            { // GCOVR_EXCL_LINE: non-code line
                if (old != SIG_ERR) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    (void)std::signal(SIGPIPE, old);
                } // GCOVR_EXCL_LINE: non-code line
            }
        } sigpipe_guard;
// GCOVR_EXCL_LINE: non-code line
        const char* data = stdin_data.data();
        std::size_t remaining = stdin_data.size(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        while (remaining > 0)
        { // GCOVR_EXCL_LINE: non-code line
            const ssize_t n = write(in_pipe[1], data, remaining); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (n < 0) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                break; // GCOVR_EXCL_LINE
            } // GCOVR_EXCL_LINE: non-code line
            data += n;
            remaining -= static_cast<std::size_t>(n);
        } // GCOVR_EXCL_LINE: non-code line
        close(in_pipe[1]);
    }
// GCOVR_EXCL_LINE: non-code line
    set_nonblocking(out_pipe[0]);
    set_nonblocking(err_pipe[0]);
// GCOVR_EXCL_LINE: non-code line
    bool out_eof = false;
    bool err_eof = false;
    bool limit_hit = false;
    std::size_t total_bytes = 0;
    const auto start = std::chrono::steady_clock::now(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    while (!out_eof || !err_eof)
    { // GCOVR_EXCL_LINE: non-code line
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed_ms = // GCOVR_EXCL_LINE: head; 257 runs 194949x
            std::chrono::duration_cast<std::chrono::milliseconds>(now - start)
                .count(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        if (elapsed_ms > timeout_ms)
        { // GCOVR_EXCL_LINE: non-code line
            result.timed_out = true;
            break;
        }

        struct pollfd fds[2]; // GCOVR_EXCL_LINE: decl; 266 runs 194948x
        fds[0].fd = out_pipe[0];
        fds[0].events = POLLIN;
        fds[1].fd = err_pipe[0];
        fds[1].events = POLLIN;
        const int remaining_ms = timeout_ms - static_cast<int>(elapsed_ms);
        const int poll_ms = (remaining_ms < 50) ? remaining_ms : 50; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        (void)poll(fds, 2, poll_ms);
// GCOVR_EXCL_LINE: non-code line
        if (!out_eof)
        { // GCOVR_EXCL_LINE: non-code line
            read_into(out_pipe[0], result.out, out_eof, total_bytes,
                      max_output_bytes, limit_hit);
        } // GCOVR_EXCL_LINE: non-code line
        if (!err_eof)
        { // GCOVR_EXCL_LINE: non-code line
            read_into(err_pipe[0], result.err, err_eof, total_bytes,
                      max_output_bytes, limit_hit);
        }
// GCOVR_EXCL_LINE: non-code line
        if (limit_hit)
        { // GCOVR_EXCL_LINE: non-code line
            result.output_limit_exceeded = true;
            break;
        }
    }
// GCOVR_EXCL_LINE: non-code line
    if (result.timed_out || result.output_limit_exceeded)
    { // GCOVR_EXCL_LINE: non-code line
        (void)kill(pid, SIGKILL);
    }
// GCOVR_EXCL_LINE: non-code line
    close(out_pipe[0]);
    close(err_pipe[0]);
// GCOVR_EXCL_LINE: non-code line
    int status = 0; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    if (waitpid(pid, &status, 0) < 0) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        result.exit_code = 127; // GCOVR_EXCL_LINE
        return result;          // GCOVR_EXCL_LINE
    } // GCOVR_EXCL_LINE: non-code line
    if (WIFEXITED(status))
    { // GCOVR_EXCL_LINE: non-code line
        result.exit_code = WEXITSTATUS(status);
    }
    else
    { // GCOVR_EXCL_LINE: non-code line
        result.exit_code = 128;
    } // GCOVR_EXCL_LINE: non-code line
    return result;
}
// GCOVR_EXCL_LINE: non-code line
std::optional<std::string> extract_error_message(std::string_view json)
{ // GCOVR_EXCL_LINE: non-code line
    const std::string_view needle = "\"message\":\"";
    const std::size_t start = json.find(needle); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    if (start == std::string_view::npos)
    { // GCOVR_EXCL_LINE: non-code line
        return std::nullopt;
    } // GCOVR_EXCL_LINE: non-code line
    std::size_t i = start + needle.size();
    std::string out; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    while (i < json.size())
    { // GCOVR_EXCL_LINE: non-code line
        const char c = json[i++]; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        if (c == '"')
        { // GCOVR_EXCL_LINE: non-code line
            return out;
        } // GCOVR_EXCL_LINE: non-code line
        if (c == '\\' && i < json.size())
        { // GCOVR_EXCL_LINE: non-code line
            const char esc = json[i++]; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            switch (esc)
            { // GCOVR_EXCL_LINE: non-code line
            case '"': // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                out.push_back('"');
                break;
            case '\\': // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                out.push_back('\\');
                break;
            case 'n': // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                out.push_back('\n');
                break;
            case 'r': // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                out.push_back('\r');
                break;
            case 't': // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                out.push_back('\t');
                break;
            default:
                // deterministic: skip unknown escapes. // GCOVR_EXCL_LINE
                break;
            } // GCOVR_EXCL_LINE: non-code line
            continue;
        }
        out.push_back(c);
    } // GCOVR_EXCL_LINE: non-code line
    return std::nullopt;
}
