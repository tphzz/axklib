from __future__ import annotations

import io
import json
import subprocess
import sys
from pathlib import Path
from typing import Any

import pytest

import ci_timings


def test_run_phase_propagates_exit_code_and_writes_jsonl(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    log_path = tmp_path / "timings" / "job.jsonl"
    ok_code = ci_timings.main(
        [
            "run",
            "--log",
            str(log_path),
            "--phase",
            "Quick ok",
            "--group",
            "--",
            sys.executable,
            "-c",
            "print('hello-phase')",
        ]
    )
    fail_code = ci_timings.main(
        [
            "run",
            "--log",
            str(log_path),
            "--phase",
            "Expected fail",
            "--",
            sys.executable,
            "-c",
            "import sys; sys.exit(7)",
        ]
    )
    assert ok_code == 0
    assert fail_code == 7

    captured = capsys.readouterr().out
    assert "::group::Quick ok" in captured
    assert "::endgroup::" in captured
    assert "[timing] Quick ok:" in captured
    assert "(exit 0)" in captured
    assert "[timing] Expected fail:" in captured
    assert "(exit 7)" in captured

    records = [json.loads(line) for line in log_path.read_text(encoding="utf-8").splitlines()]
    assert [record["phase"] for record in records] == ["Quick ok", "Expected fail"]
    assert [record["exit_code"] for record in records] == [0, 7]
    assert all(record["kind"] == "phase" and record["seconds"] >= 0.0 for record in records)


@pytest.mark.parametrize(
    ("line", "expected"),
    [
        (
            "  1/200 Test   #1: ServerContract.Foo ..............   Passed   12.34 sec",
            ("ServerContract.Foo", "Passed", 12.34),
        ),
        (
            " 12/200 Test  #12: VeryLongNameThatReachesColumn   Passed    0.05 sec",
            ("VeryLongNameThatReachesColumn", "Passed", 0.05),
        ),
        (
            " 15/200 Test  #15: CrashTest............***Failed    1.50 sec",
            ("CrashTest", "Failed", 1.5),
        ),
        (
            " 16/200 Test  #16: Suite.Case/0 ....***Exception: SegFault  0.12 sec",
            ("Suite.Case/0", "Exception: SegFault", 0.12),
        ),
        ("Start 1: ServerContract.Foo", None),
    ],
)
def test_parse_ctest_line_handles_standard_and_failure_formats(
    line: str, expected: tuple[str, str, float] | None
) -> None:
    assert ci_timings.parse_ctest_line(line) == expected


def test_ctest_phase_records_top_slowest_tests(tmp_path: Path) -> None:
    log_path = tmp_path / "timings.jsonl"
    fake_ctest = tmp_path / "fake_ctest.py"
    fake_ctest.write_text(
        "\n".join(
            [
                "import sys",
                "print('Test project /tmp/build')",
                "print('  1/3 Test #1: Fast.One .........   Passed    0.10 sec')",
                "print('  2/3 Test #2: Slow.Two .........   Passed    9.25 sec')",
                "print('  3/3 Test #3: Mid.Three ........***Failed    2.50 sec')",
                "sys.exit(8)",
            ]
        )
        + "\n",
        encoding="utf-8",
    )
    code = ci_timings.main(
        [
            "ctest",
            "--log",
            str(log_path),
            "--phase",
            "CTest Release",
            "--top",
            "2",
            "--",
            sys.executable,
            str(fake_ctest),
        ]
    )
    assert code == 8
    records = [json.loads(line) for line in log_path.read_text(encoding="utf-8").splitlines()]
    assert len(records) == 2
    assert records[0]["kind"] == "phase"
    assert records[0]["exit_code"] == 8
    assert records[1]["kind"] == "ctest"
    assert records[1]["total_tests"] == 3
    assert records[1]["failed_tests"] == 1
    assert records[1]["top_tests"] == [
        {"name": "Slow.Two", "status": "Passed", "seconds": 9.25},
        {"name": "Mid.Three", "status": "Failed", "seconds": 2.5},
    ]


def test_ctest_and_summary_tolerate_non_utf8_and_cp1252_stdout(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    log_path = tmp_path / "cp1252.jsonl"
    summary_file = tmp_path / "summary.md"
    fake_ctest = tmp_path / "invalid_utf8_ctest.py"
    fake_ctest.write_text(
        "\n".join(
            [
                "import sys",
                "sys.stdout.buffer.write(b'invalid bytes: ' + bytes([0xFF, 0xFE]) + b'\\n')",
                "sys.stdout.buffer.write(b'  1/1 Test #1: Unicode.Check ....   Passed    0.12 sec\\n')",
                "sys.stdout.buffer.flush()",
            ]
        )
        + "\n",
        encoding="utf-8",
    )
    buffer = io.BytesIO()
    cp1252_stdout = io.TextIOWrapper(buffer, encoding="cp1252", errors="strict")
    monkeypatch.setattr(sys, "stdout", cp1252_stdout)

    code = ci_timings.run_ctest_phase(
        log_path=log_path,
        phase="CTest Win",
        command=[sys.executable, str(fake_ctest)],
    )
    assert code == 0

    markdown = ci_timings.render_job_summary(
        ci_timings._load_records(log_path), title="Windows \u2014 Summary \ufffd"
    )
    ci_timings.write_summary(summary_file, markdown)
    assert summary_file.is_file()
    assert "Windows \u2014 Summary \ufffd" in summary_file.read_text(encoding="utf-8")


def test_sccache_stats_parsing_timeout_and_missing_binary_fallback(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    log_path = tmp_path / "sccache.jsonl"
    monkeypatch.delenv("SCCACHE_EXE", raising=False)
    monkeypatch.setattr(ci_timings.shutil, "which", lambda _: None)
    assert ci_timings.main(["sccache", "--log", str(log_path)]) == 0
    missing_record = json.loads(log_path.read_text(encoding="utf-8").splitlines()[-1])
    assert missing_record["available"] is False

    # Match real mozilla/sccache ServerInfo JSON structure: top-level cache_size /
    # max_cache_size alongside stats.requests_not_cacheable.
    fake_payload = {
        "stats": {
            "compile_requests": 123,
            "requests_not_cacheable": 3,
            "cache_hits": {"counts": {"C/C++": 80, "Rust": 25}},
            "cache_misses": {"counts": {"C/C++": 10, "Rust": 5}},
            "cache_errors": {"counts": {}},
        },
        "cache_size": 2 * 1024 * 1024 * 1024,
        "max_cache_size": 15 * 1024 * 1024 * 1024,
    }
    monkeypatch.setattr(ci_timings.shutil, "which", lambda _: "/usr/bin/sccache")

    def fake_run(*_args: Any, **_kwargs: Any) -> subprocess.CompletedProcess[str]:
        return subprocess.CompletedProcess(
            args=["sccache"],
            returncode=0,
            stdout=json.dumps(fake_payload),
            stderr="",
        )

    monkeypatch.setattr(ci_timings.subprocess, "run", fake_run)
    assert ci_timings.main(["sccache", "--log", str(log_path)]) == 0
    parsed_record = json.loads(log_path.read_text(encoding="utf-8").splitlines()[-1])
    assert parsed_record["available"] is True
    assert parsed_record["compile_requests"] == 123
    assert parsed_record["hits"] == 105
    assert parsed_record["misses"] == 15
    assert parsed_record["non_cacheable"] == 3
    assert parsed_record["cache_size_bytes"] == 2 * 1024 * 1024 * 1024
    assert parsed_record["max_cache_size_bytes"] == 15 * 1024 * 1024 * 1024

    def fake_timeout(*_args: Any, **_kwargs: Any) -> subprocess.CompletedProcess[str]:
        raise subprocess.TimeoutExpired(cmd=["sccache"], timeout=30)

    monkeypatch.setattr(ci_timings.subprocess, "run", fake_timeout)
    assert ci_timings.main(["sccache", "--log", str(log_path)]) == 0
    timeout_record = json.loads(log_path.read_text(encoding="utf-8").splitlines()[-1])
    assert timeout_record["available"] is False


def test_render_job_summary_and_workflow_summary(tmp_path: Path) -> None:
    log_path = tmp_path / "summary.jsonl"
    summary_file = tmp_path / "step-summary.md"
    records = [
        {"kind": "phase", "phase": "Configure", "seconds": 12.5, "exit_code": 0},
        {"kind": "phase", "phase": "Build", "seconds": 125.0, "exit_code": 0},
        {
            "kind": "sccache",
            "phase": "sccache",
            "available": True,
            "compile_requests": 52,
            "hits": 40,
            "misses": 10,
            "errors": 0,
            "non_cacheable": 2,
            "cache_size_bytes": 512 * 1024 * 1024,
            "max_cache_size_bytes": 15 * 1024 * 1024 * 1024,
            "languages": [{"language": "C/C++", "hits": 40, "misses": 10}],
        },
        {
            "kind": "ctest",
            "phase": "CTest",
            "total_tests": 10,
            "failed_tests": 0,
            "top_tests": [{"name": "ServerContract.Slow", "status": "Passed", "seconds": 3.4}],
        },
    ]
    log_path.write_text("\n".join(json.dumps(item) for item in records) + "\n", encoding="utf-8")

    assert (
        ci_timings.main(
            [
                "summary",
                "--log",
                str(log_path),
                "--title",
                "Linux x64 Timings",
                "--github-step-summary",
                str(summary_file),
            ]
        )
        == 0
    )
    rendered = summary_file.read_text(encoding="utf-8")
    assert "### Linux x64 Timings" in rendered
    assert "| Build | 2m 05.0s |" in rendered
    assert "| C/C++ | 40 | 10 | 80.0% |" in rendered
    assert "Non-cacheable: `2`" in rendered
    assert "Cache size: `512.0 MiB` / `15.0 GiB`" in rendered
    assert "`ServerContract.Slow`" in rendered

    workflow_md = ci_timings.render_workflow_summary(
        [
            {
                "name": "Prerequisite checks / Checks",
                "created_at": "2026-12-25T10:00:00Z",
                "started_at": "2026-12-25T10:00:10Z",
                "completed_at": "2026-12-25T10:02:10Z",
                "conclusion": "success",
            },
            {
                "name": "Linux x64 / Linux x64",
                "created_at": "2026-12-25T10:02:10Z",
                "started_at": "2026-12-25T10:02:15Z",
                "completed_at": "2026-12-25T10:08:15Z",
                "conclusion": "success",
            },
        ]
    )
    assert "| Prerequisite checks / Checks | 10.0s | 2m 00.0s | 2m 10.0s | success |" in workflow_md
    assert "| **Workflow wall-clock span** | | | **8m 15.0s** | |" in workflow_md
