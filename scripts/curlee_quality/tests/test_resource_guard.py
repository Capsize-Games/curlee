"""Fail-closed resource control; no compiler or large allocation is needed."""
import importlib.util
import os
import signal
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock, call

import pytest


@pytest.fixture
def guard(monkeypatch, tmp_path):
    source = Path(__file__).resolve().parents[2] / "run_limited.py"
    spec = importlib.util.spec_from_file_location("resource_guard", source)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    monkeypatch.setattr(module, "LOCK", tmp_path / "job.lock")
    monkeypatch.setattr(module, "available", lambda: 8 * module.GIB)
    monkeypatch.setattr(module, "root_free", lambda: 8 * module.GIB)
    monkeypatch.setattr(sys, "argv", ["run_limited.py", "true"])
    return module


def test_low_memory_never_launches(guard, monkeypatch):
    launch = Mock()
    monkeypatch.setattr(guard, "available", lambda: 6 * guard.GIB - 1)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    assert guard.main() == 75
    launch.assert_not_called()


def test_low_system_disk_never_launches(guard, monkeypatch):
    launch = Mock()
    monkeypatch.setattr(guard, "root_free", lambda: guard.ROOT_START_RESERVE - 1)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    assert guard.main() == 75
    launch.assert_not_called()


def test_exclusive_slot_never_launches_second_job(guard, monkeypatch):
    import fcntl
    launch = Mock()
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    with guard.LOCK.open("a") as held:
        fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)
        assert guard.main() == 75
    launch.assert_not_called()


@pytest.mark.parametrize("exit_code", [0, 1, 70])
def test_exit_code_and_serial_environment(guard, monkeypatch, exit_code):
    child = Mock(returncode=exit_code)
    child.poll.return_value = exit_code
    launch = Mock(return_value=child)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    assert guard.main() == exit_code
    args, kwargs = launch.call_args
    assert args[0] == ["ionice", "-c", "2", "-n", "7", "true"]
    assert kwargs["start_new_session"] is True
    assert kwargs["preexec_fn"].func is guard.setup
    assert kwargs["preexec_fn"].keywords == {"asan_fuzzer": False}
    assert kwargs["env"]["CMAKE_BUILD_PARALLEL_LEVEL"] == "1"
    assert kwargs["env"]["CTEST_PARALLEL_LEVEL"] == "1"


def test_asan_fuzzer_mode_is_explicit_and_preserves_default(guard):
    assert guard.parse_command(["bash", "run.sh"]) == (False, ["bash", "run.sh"])
    assert guard.parse_command(["--asan-fuzzer", "bash", "run.sh"]) == (
        True, ["bash", "run.sh"])


def test_asan_fuzzer_mode_reaches_child_setup(guard, monkeypatch):
    child = Mock(returncode=0)
    child.poll.return_value = 0
    launch = Mock(return_value=child)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    monkeypatch.setattr(sys, "argv", [
        "run_limited.py", "--asan-fuzzer", "bash", "fuzz.sh"])
    assert guard.main() == 0
    _, kwargs = launch.call_args
    assert kwargs["preexec_fn"].keywords == {"asan_fuzzer": True}


@pytest.mark.parametrize("asan_fuzzer,expected", [
    (False, 2 * 1024 ** 3),
    (True, 64 * 1024 ** 4),
])
def test_setup_applies_mode_specific_address_limit(guard, monkeypatch,
                                                   asan_fuzzer, expected):
    calls = []
    monkeypatch.setattr(guard.os, "nice", lambda _: None)
    monkeypatch.setattr(guard.os, "sched_getaffinity", lambda _: {0})
    monkeypatch.setattr(guard.os, "sched_setaffinity", lambda *_: None)
    monkeypatch.setattr(guard.resource, "setrlimit", lambda *args: calls.append(args))
    guard.setup(asan_fuzzer=asan_fuzzer)
    assert calls == [(guard.resource.RLIMIT_AS, (expected, expected)),
                     (guard.resource.RLIMIT_CORE, (0, 0))]


@pytest.mark.parametrize("low_reserve", [True, False])
def test_running_job_is_stopped_at_budget(guard, monkeypatch, low_reserve):
    child = Mock(pid=12345)
    child.poll.return_value = None
    launch = Mock(return_value=child)
    reserve = iter([8 * guard.GIB, (5 if low_reserve else 8) * guard.GIB - 1])
    monkeypatch.setattr(guard, "available", lambda: next(reserve))
    monkeypatch.setattr(guard, "group_rss", lambda _: 3 * guard.GIB)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    stop = Mock()
    monkeypatch.setattr(guard, "stop", stop)
    assert guard.main() == 75
    stop.assert_called_once_with(child)


def test_running_job_is_stopped_after_swap_growth(guard, monkeypatch):
    child = Mock(pid=12345)
    child.poll.return_value = None
    launch = Mock(return_value=child)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    monkeypatch.setattr(guard, "available", lambda: 8 * guard.GIB)
    swap = iter([256 * guard.MIB, 191 * guard.MIB])
    monkeypatch.setattr(guard, "swap_free", lambda: next(swap))
    monkeypatch.setattr(guard, "group_rss", lambda _: 1 * guard.GIB)
    stop = Mock()
    monkeypatch.setattr(guard, "stop", stop)
    assert guard.main() == 75
    stop.assert_called_once_with(child)


def test_running_job_stops_when_system_disk_fills(guard, monkeypatch):
    child = Mock(pid=12345)
    child.poll.return_value = None
    launch = Mock(return_value=child)
    monkeypatch.setattr(guard.subprocess, "Popen", launch)
    free = iter([8 * guard.GIB, guard.ROOT_STOP_RESERVE - 1])
    monkeypatch.setattr(guard, "root_free", lambda: next(free))
    stop = Mock()
    monkeypatch.setattr(guard, "stop", stop)
    assert guard.main() == 75
    stop.assert_called_once_with(child)


def test_memory_counts_descendants_across_groups_and_sessions(guard, monkeypatch,
                                                             tmp_path):
    proc = tmp_path / "proc"
    proc.mkdir()
    for pid, parent, session, pages in [
        (1000, 0, 1000, 1), (1001, 1000, 1000, 2),
        (1002, 1001, 1002, 3), (333, 1, 333, 99),
    ]:
        entry = proc / str(pid)
        entry.mkdir()
        fields = ["S", str(parent), str(pid), str(session)]
        fields += ["0"] * 17 + [str(pages)]
        (entry / "stat").write_text(f"{pid} (test child) " + " ".join(fields))
    monkeypatch.setattr(guard, "Path", lambda path: proc if path == "/proc" else Path(path))
    assert guard.group_rss(1000) == 6 * os.sysconf("SC_PAGE_SIZE")


@pytest.mark.parametrize("leader_times_out", [True, False])
def test_stop_kills_descendants_even_after_leader_exits(guard, monkeypatch,
                                                       leader_times_out):
    child = Mock(pid=12345)
    if leader_times_out:
        child.wait.side_effect = [subprocess.TimeoutExpired("test", 3), 0]
    kill = Mock()
    kill_pid = Mock()
    monkeypatch.setattr(os, "killpg", kill)
    monkeypatch.setattr(os, "kill", kill_pid)
    monkeypatch.setattr(guard, "task_processes", lambda _: {12346: 1024})
    guard.stop(child)
    assert kill.call_args_list == [
        call(12345, signal.SIGTERM), call(12345, signal.SIGKILL)
    ]
    assert kill_pid.call_args_list == [
        call(12346, signal.SIGTERM), call(12346, signal.SIGKILL)
    ]
