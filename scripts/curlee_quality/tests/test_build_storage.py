"""Protect existing checkouts and isolate CI caches across jobs."""
import os
import shutil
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
               RUNNER_NAME="curlee-ci-01", RUNNER_OS="Linux",
               RUNNER_ARCH="X64", CXX="curlee-test-cxx",
               CC="curlee-test-cc",
               PATH=str(commands) + os.pathsep + os.environ["PATH"])
    for name, body in {
        "cmake": "printf 'cmake version 3.30.0\\n'\n",
        "ninja": "printf '1.12.1\\n'\n",
        "curlee-test-cxx": (
            "printf 'test compiler %s\\n' "
            "\"${CURLEE_TEST_CXX_VERSION:-1}\"\n"
        ),
        "curlee-test-cc": (
            "printf 'test C compiler %s\\n' "
            "\"${CURLEE_TEST_CC_VERSION:-1}\"\n"
        ),
    }.items():
        tool = commands / name
        tool.write_text("#!/bin/sh\n" + body)
        tool.chmod(0o755)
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


def test_retries_reuse_objects_but_clear_receipts(tmp_path, storage):
    first_workspace = tmp_path / "attempt-1"
    first = prepare(first_workspace, storage)
    assert first.returncode == 0, first.stderr
    target = (first_workspace / "build").resolve()
    (target / "compiled-object.marker").write_text("reusable object")
    coverage_report = target / "coverage" / "coverage-summary.json"
    coverage_report.parent.mkdir(parents=True)
    coverage_report.write_text("stale coverage")
    audit_report = target / "quality-audit-report.json"
    audit_report.write_text("stale audit")

    second_workspace = tmp_path / "attempt-2"
    second = prepare(
        second_workspace,
        dict(storage, GITHUB_RUN_ATTEMPT="2"),
    )
    assert second.returncode == 0, second.stderr
    assert (second_workspace / "build").resolve() == target
    assert (target / "compiled-object.marker").read_text() == "reusable object"
    assert not coverage_report.exists()
    assert not audit_report.exists()

    coverage_report.parent.mkdir(exist_ok=True)
    coverage_report.write_text("stale coverage again")
    audit_report.write_text("stale audit again")
    same_checkout_retry = prepare(
        first_workspace,
        dict(storage, GITHUB_RUN_ATTEMPT="3"),
    )
    assert same_checkout_retry.returncode == 0, same_checkout_retry.stderr
    assert (first_workspace / "build").resolve() == target
    assert (target / "compiled-object.marker").read_text() == "reusable object"
    assert not coverage_report.exists()
    assert not audit_report.exists()


@pytest.mark.parametrize("identity", [
    {"GITHUB_SHA": "b" * 40},
    {"GITHUB_RUN_ID": "124"},
    {"GITHUB_JOB": "different-job"},
    {"CURLEE_BUILD_VARIANT": "linux-release"},
    {"RUNNER_NAME": "curlee-ci-02"},
    {"CURLEE_TEST_CXX_VERSION": "2"},
    {"CURLEE_TEST_CC_VERSION": "2"},
])
def test_incompatible_identity_gets_separate_build(
    tmp_path, storage, identity
):
    first_workspace = tmp_path / "identity-1"
    first = prepare(first_workspace, storage)
    assert first.returncode == 0, first.stderr
    second_workspace = tmp_path / "identity-2"
    second = prepare(second_workspace, dict(storage, **identity))
    assert second.returncode == 0, second.stderr
    assert (second_workspace / "build").resolve() != (
        first_workspace / "build"
    ).resolve()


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


def test_coverage_directory_symlink_cannot_escape_storage(tmp_path, storage):
    first_workspace = tmp_path / "first"
    first = prepare(first_workspace, storage)
    assert first.returncode == 0, first.stderr
    target = (first_workspace / "build").resolve()
    external = tmp_path / "external"
    external.mkdir()
    sentinel = external / "coverage-summary.json"
    sentinel.write_text("external receipt")
    (target / "coverage").symlink_to(external, target_is_directory=True)

    retry_workspace = tmp_path / "retry"
    retry = prepare(
        retry_workspace,
        dict(storage, GITHUB_RUN_ATTEMPT="2"),
    )
    assert retry.returncode != 0
    assert "coverage report directory must not be a symlink" in retry.stderr
    assert not (retry_workspace / "build").exists()
    assert sentinel.read_text() == "external receipt"


def test_cache_target_symlink_cannot_escape_storage(tmp_path, storage):
    first_workspace = tmp_path / "first"
    first = prepare(first_workspace, storage)
    assert first.returncode == 0, first.stderr
    target = (first_workspace / "build").resolve()
    first_build_link = first_workspace / "build"
    first_build_link.unlink()
    external = tmp_path / "external-cache"
    external.mkdir()
    sentinel = external / "keep.txt"
    sentinel.write_text("external cache")
    shutil.rmtree(target)
    target.symlink_to(external, target_is_directory=True)

    retry_workspace = tmp_path / "retry"
    retry = prepare(
        retry_workspace,
        dict(storage, GITHUB_RUN_ATTEMPT="2"),
    )
    assert retry.returncode != 0
    assert "unexpected symlink" in retry.stderr
    assert not (retry_workspace / "build").exists()
    assert sentinel.read_text() == "external cache"


@pytest.mark.parametrize("key,value", [
    ("GITHUB_SHA", "../../other"), ("GITHUB_JOB", "../other"),
    ("GITHUB_RUN_ATTEMPT", "next"), ("CURLEE_BUILD_VARIANT", "../other"),
    ("RUNNER_NAME", ""), ("RUNNER_OS", ""), ("RUNNER_ARCH", ""),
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


@pytest.mark.parametrize(
    ("workflow", "artifact_step"),
    [
        ("coverage-ratchet.yml", "Upload coverage summary"),
        ("ci.yml", "Upload quality audit report"),
    ],
)
def test_report_upload_requires_current_storage_preparation(
    workflow, artifact_step
):
    workflow_path = (
        Path(__file__).resolve().parents[3]
        / ".github"
        / "workflows"
        / workflow
    )
    contents = workflow_path.read_text(encoding="utf-8")
    if workflow == "ci.yml":
        contents = contents.split("  quality-audit:", 1)[1].split(
            "  quality-audit-contract:", 1
        )[0]
    prepare = contents.split("- name: Prepare build storage", 1)[1].split(
        "- name:", 1
    )[0]
    assert "id: prepare" in prepare
    artifact = contents.split(f"- name: {artifact_step}", 1)[1].split(
        "- name:", 1
    )[0]
    assert "if: ${{ always() && steps.prepare.outcome == 'success' }}" in artifact
