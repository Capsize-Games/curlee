#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
"""Run one task command with a resource budget and low-memory stop."""
import os
import resource
import signal
import subprocess
import sys
import time
from functools import partial
from pathlib import Path

GIB = 1024 ** 3
MIB = 1024 ** 2
NORMAL_AS_LIMIT = 2 * GIB
ASAN_VIRTUAL_AS_LIMIT = 64 * 1024 * GIB
ASAN_FUZZER_OPTION = '--asan-fuzzer'
MAX_SWAP_GROWTH = 64 * MIB
# TMPDIR differs between CI jobs; it must not create independent build slots.
LOCK = Path('/tmp') / f'curlee-heavy-job-{os.getuid()}.lock'

def available():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('MemAvailable:'):
            return int(line.split()[1]) * 1024
    return 0

def swap_free():
    try:
        for line in Path('/proc/meminfo').read_text().splitlines():
            if line.startswith('SwapFree:'):
                return int(line.split()[1]) * 1024
    except (OSError, ValueError, IndexError):
        pass
    return None

def parse_command(argv):
    """Return (ASan-fuzzer mode, child command), preserving default limits."""
    asan_fuzzer = bool(argv and argv[0] == ASAN_FUZZER_OPTION)
    command = argv[1:] if asan_fuzzer else argv
    return asan_fuzzer, command

def setup(asan_fuzzer=False):
    os.nice(19)
    os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})
    address_limit = ASAN_VIRTUAL_AS_LIMIT if asan_fuzzer else NORMAL_AS_LIMIT
    resource.setrlimit(resource.RLIMIT_AS, (address_limit, address_limit))

def task_processes(group):
    """Include descendants that create another group, such as timeout/ctest."""
    processes = {}
    for entry in Path('/proc').iterdir():
        if not entry.name.isdigit():
            continue
        try:
            stat = (entry / 'stat').read_text().rsplit(')', 1)[1].split()
            processes[int(entry.name)] = (
                int(stat[1]), int(stat[3]),
                int(stat[21]) * os.sysconf('SC_PAGE_SIZE'))
        except (OSError, ValueError, IndexError):
            continue
    selected = {group} | {
        pid for pid, (_, session, _) in processes.items() if session == group
    }
    while True:
        children = {pid for pid, (parent, _, _) in processes.items()
                    if parent in selected}
        if children <= selected:
            break
        selected |= children
    return {pid: processes[pid][2] for pid in selected if pid in processes}


def group_rss(group):
    return sum(task_processes(group).values())

def stop(process):
    descendants = task_processes(process.pid)
    for pid in descendants:
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
    try:
        os.killpg(process.pid, signal.SIGTERM)
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        pass
    except ProcessLookupError:
        pass
    # A shell may exit before a child that ignores TERM. Reap the whole group.
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    for pid in descendants:
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    process.wait()

def main():
    import fcntl
    asan_fuzzer, command = parse_command(sys.argv[1:])
    if not command:
        return 2
    with LOCK.open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print('Resource guard: another task job holds the build slot.', flush=True)
            return 75
        if available() < 6 * GIB:
            print('Resource guard: less than 6 GiB available; job not started.', flush=True)
            return 75
        initial_swap_free = swap_free()
        env = dict(os.environ, CMAKE_BUILD_PARALLEL_LEVEL='1',
                   CTEST_PARALLEL_LEVEL='1', PYTHONDONTWRITEBYTECODE='1')
        build = Path.cwd() / 'build'
        if build.is_dir() and build.stat().st_dev != Path('/').stat().st_dev:
            temporary = build.resolve() / '.task-tmp'
            temporary.mkdir(exist_ok=True)
            env['TMPDIR'] = str(temporary)
        process = subprocess.Popen(
            ['ionice', '-c', '3', *command], env=env,
            start_new_session=True,
            preexec_fn=partial(setup, asan_fuzzer=asan_fuzzer))
        try:
            while process.poll() is None:
                if available() < 5 * GIB:
                    reason = 'system memory reserve reached'
                elif group_rss(process.pid) > 2 * GIB:
                    reason = 'task aggregate RSS exceeded 2 GiB'
                else:
                    current_swap_free = swap_free()
                    if (initial_swap_free is not None and
                            current_swap_free is not None and
                            current_swap_free < initial_swap_free - MAX_SWAP_GROWTH):
                        reason = 'system swap use grew by more than 64 MiB'
                    else:
                        reason = None
                if reason is not None:
                    print(f'Resource guard: {reason}; stopping task job.', flush=True)
                    stop(process)
                    return 75
                time.sleep(1)
        except BaseException:
            stop(process)
            raise
        return process.returncode

if __name__ == '__main__':
    sys.exit(main())
