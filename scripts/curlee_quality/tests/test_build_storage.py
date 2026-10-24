"""Protect existing checkouts and isolate CI caches across jobs."""
import os
import subprocess
from pathlib import Path

import pytest


SCRIPT = Path(__file__).resolve().parents[2] / "prepare_build_storage.sh"


@pytest.fixture
def storage(tmp_path):
    volume = tmp_path / "volume"
    volume.mkdir()
    commands = tmp_path / "bin"
    commands.mkdir()
    df = commands / "df"
    df.write_text("#!/bin/sh\nprintf 'Avail\\n31457280\\n'\n")
    df.chmod(0o755)
    env = dict(os.environ, CURLEE_BUILD_STORAGE=str(volume / "builds"),
               GITHUB_SHA="a" * 40, GITHUB_RUN_ID="123",
               GITHUB_RUN_ATTEMPT="1", GITHUB_JOB="build",
               CURLEE_BUILD_VARIANT="default",
               PATH=str(commands) + os.pathsep + os.environ["PATH"])
    return env


def prepare(workspace, env):
    workspace.mkdir(exist_ok=True)
    return subprocess.run(["bash", str(SCRIPT)], cwd=workspace, env=env,
                          capture_output=True, text=True)


def test_jobs_and_matrix_variants_have_isolated_builds(tmp_path, storage):
    targets = []
    for job, variant in [("build", "linux-debug"), ("build", "linux-release"),
                         ("vendored-z3-build", "linux-debug")]:
        workspace = tmp_path / f"{job}-{variant}"
        env = dict(storage, GITHUB_JOB=job, CURLEE_BUILD_VARIANT=variant)
        result = prepare(workspace, env)
        assert result.returncode == 0, result.stderr
        targets.append((workspace / "build").resolve())
    assert len(set(targets)) == 3


def test_existing_build_is_preserved(tmp_path, storage):
    workspace = tmp_path / "workspace"
    existing = workspace / "build"
    existing.mkdir(parents=True)
    marker = existing / "keep.txt"
    marker.write_text("existing work")
    result = prepare(workspace, storage)
    assert result.returncode != 0
    assert marker.read_text() == "existing work"
    assert not existing.is_symlink()


@pytest.mark.parametrize("key,value", [
    ("GITHUB_SHA", "../../other"), ("GITHUB_JOB", "../other"),
    ("GITHUB_RUN_ATTEMPT", "next"), ("CURLEE_BUILD_VARIANT", "../other"),
])
def test_invalid_identity_creates_no_build(tmp_path, storage, key, value):
    workspace = tmp_path / "workspace"
    result = prepare(workspace, dict(storage, **{key: value}))
    assert result.returncode != 0
    assert not (workspace / "build").exists()


def test_low_disk_capacity_refuses_build(tmp_path, storage):
    commands = Path(storage["PATH"].split(os.pathsep)[0])
    (commands / "df").write_text("#!/bin/sh\nprintf 'Avail\\n1024\\n'\n")
    workspace = tmp_path / "workspace"
    result = prepare(workspace, storage)
    assert result.returncode != 0
    assert "20 GiB" in result.stderr
    assert not (workspace / "build").exists()
