#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
"""Run one task command with a resource budget and low-memory stop."""
import functools
import os
import resource
import signal
import subprocess
import sys
import time
from pathlib import Path

GIB = 1024 ** 3
MIB = 1024 ** 2
# New jobs are refused below this free space on the system disk, and a
# running job is stopped below the lower stop reserve.
ROOT_START_RESERVE = 512 * MIB
ROOT_STOP_RESERVE = 256 * MIB
# The job is stopped when ITS OWN swap use (task tree VmSwap total) grows
# by more than this amount. System-wide swap churn from unrelated
# workloads must not kill the task: attributing it to the task was a
# misattribution bug (stale swap + concurrent sessions tripped it
# constantly). True system exhaustion keeps its own backstop below.
SWAP_GROWTH_BUDGET = 64 * MIB
# System backstop: stop the job when the whole box is nearly out of
# swap, whatever caused it. This is the OOM-avoidance floor.
SWAP_FREE_FLOOR = 512 * MIB
# TMPDIR differs between CI jobs; it must not create independent build slots.
LOCK = Path('/tmp') / f'curlee-heavy-job-{os.getuid()}.lock'

def available():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('MemAvailable:'):
            return int(line.split()[1]) * 1024
    return 0

def root_free():
    stats = os.statvfs('/')
    return stats.f_bavail * stats.f_frsize

def swap_free():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('SwapFree:'):
            return int(line.split()[1]) * 1024
    return 0

def parse_command(argv):
    if argv[:1] == ['--asan-fuzzer']:
        return True, argv[1:]
    return False, list(argv)

def setup(asan_fuzzer=False):
    os.nice(19)
    os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})
    # ASan maps tens of TiB of virtual shadow memory without reserving
    # that much RAM, so only the fuzzer mode raises the address-space cap.
    address_cap = 64 * 1024 ** 4 if asan_fuzzer else 2 * GIB
    resource.setrlimit(resource.RLIMIT_AS, (address_cap, address_cap))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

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


def group_swap(group):
    """Task-tree swap use in bytes (sum of VmSwap; races read as zero)."""
    total = 0
    for pid in task_processes(group):
        try:
            with open(f'/proc/{pid}/status') as handle:
                for line in handle:
                    if line.startswith('VmSwap:'):
                        total += int(line.split()[1]) * 1024
                        break
        except (OSError, ValueError):
            continue
    return total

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
        if root_free() < ROOT_START_RESERVE:
            print('Resource guard: system disk below reserve;',
                  'job not started.', flush=True)
            return 75
        env = dict(os.environ, CMAKE_BUILD_PARALLEL_LEVEL='1',
                   CTEST_PARALLEL_LEVEL='1', PYTHONDONTWRITEBYTECODE='1')
        build = Path.cwd() / 'build'
        if build.is_dir() and build.stat().st_dev != Path('/').stat().st_dev:
            temporary = build.resolve() / '.task-tmp'
            temporary.mkdir(exist_ok=True)
            env['TMPDIR'] = str(temporary)
        child_setup = functools.partial(setup, asan_fuzzer=asan_fuzzer)
        process = subprocess.Popen(['ionice', '-c', '2', '-n', '7', *command],
                                   env=env, start_new_session=True,
                                   preexec_fn=child_setup)
        task_swap_start = None
        try:
            while process.poll() is None:
                task_swap = group_swap(process.pid)
                if task_swap_start is None:
                    task_swap_start = task_swap
                if (available() < 5 * GIB
                        or group_rss(process.pid) > 2 * GIB
                        or task_swap - task_swap_start > SWAP_GROWTH_BUDGET
                        or swap_free() < SWAP_FREE_FLOOR
                        or root_free() < ROOT_STOP_RESERVE):
                    print('Resource guard: budget reached;',
                          'stopping task job.', flush=True)
                    stop(process)
                    return 75
                time.sleep(2)
        except BaseException:
            stop(process)
            raise
        return process.returncode

if __name__ == '__main__':
    sys.exit(main())
