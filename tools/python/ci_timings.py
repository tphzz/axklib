"""Measure CI phase durations, CTest hotspots, sccache stats, and workflow timings."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from collections.abc import Mapping, Sequence
from datetime import datetime
from pathlib import Path
from typing import Any

CTEST_RESULT_PATTERN = re.compile(
    r"Test\s+#\d+:\s+(.+?)(?:\s+\.*|\.{2,})\s*"
    r"(?:\*{3})?(Passed|Failed|Timeout|Not Run|Exception(?::[^0-9]+)?)\s+"
    r"([0-9]+(?:\.[0-9]+)?)\s+sec\b"
)
REPOSITORY_PATTERN = re.compile(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+")


def _configure_stdio_utf8() -> None:
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            try:
                reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


def _safe_stdout_write(text: str) -> None:
    try:
        sys.stdout.write(text)
    except UnicodeEncodeError:
        encoding = getattr(sys.stdout, "encoding", None) or "ascii"
        safe = text.encode(encoding, errors="replace").decode(encoding, errors="replace")
        sys.stdout.write(safe)
    sys.stdout.flush()


def format_duration(seconds: float) -> str:
    value = max(0.0, seconds)
    if value < 60.0:
        return f"{value:.1f}s"
    minutes, remainder = divmod(value, 60.0)
    if minutes < 60.0:
        return f"{int(minutes)}m {remainder:04.1f}s"
    hours, rem_minutes = divmod(int(minutes), 60)
    return f"{hours}h {rem_minutes:02d}m {remainder:04.1f}s"


def format_bytes(size_bytes: int | None) -> str:
    if size_bytes is None or size_bytes < 0:
        return "n/a"
    units = ("B", "KiB", "MiB", "GiB", "TiB")
    value = float(size_bytes)
    for unit in units:
        if value < 1024.0 or unit == units[-1]:
            return f"{value:.1f} {unit}" if unit != "B" else f"{int(value)} B"
        value /= 1024.0
    return f"{size_bytes} B"


def _resolve_command(command: Sequence[str]) -> list[str]:
    if not command:
        raise ValueError("command must not be empty")
    resolved = list(command)
    executable = resolved[0]
    if os.name == "nt" or (os.sep not in executable and "/" not in executable):
        found = shutil.which(executable)
        if found:
            resolved[0] = found
    return resolved


def _append_record(log_path: Path, record: Mapping[str, object]) -> None:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    with log_path.open("a", encoding="utf-8") as stream:
        stream.write(json.dumps(dict(record), sort_keys=True) + "\n")


def _load_records(log_path: Path) -> list[dict[str, Any]]:
    if not log_path.is_file():
        return []
    records: list[dict[str, Any]] = []
    for raw_line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        try:
            parsed = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(parsed, dict):
            records.append(parsed)
    return records


def _escape_cell(value: str) -> str:
    return value.replace("|", "\\|").replace("\r", " ").replace("\n", " ").strip()


def run_phase(
    *,
    log_path: Path,
    phase: str,
    command: Sequence[str],
    group: bool = False,
) -> int:
    resolved = _resolve_command(command)
    if group:
        _safe_stdout_write(f"::group::{phase}\n")
    start = time.monotonic()
    returncode = 1
    try:
        completed = subprocess.run(resolved, check=False)
        returncode = completed.returncode
    finally:
        elapsed = time.monotonic() - start
        if group:
            _safe_stdout_write("::endgroup::\n")
        _safe_stdout_write(
            f"[timing] {phase}: {format_duration(elapsed)} (exit {returncode})\n"
        )
        _append_record(
            log_path,
            {
                "kind": "phase",
                "phase": phase,
                "seconds": round(elapsed, 3),
                "exit_code": returncode,
            },
        )
    return returncode


def parse_ctest_line(line: str) -> tuple[str, str, float] | None:
    match = CTEST_RESULT_PATTERN.search(line)
    if match is None:
        return None
    name = match.group(1).strip(" .")
    status = match.group(2).strip()
    seconds = float(match.group(3))
    return name, status, seconds


def run_ctest_phase(
    *,
    log_path: Path,
    phase: str,
    command: Sequence[str],
    top: int = 10,
) -> int:
    resolved = _resolve_command(command)
    results: list[tuple[str, str, float]] = []
    start = time.monotonic()
    returncode = 1
    with subprocess.Popen(
        resolved,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    ) as process:
        try:
            assert process.stdout is not None
            for line in process.stdout:
                _safe_stdout_write(line)
                parsed = parse_ctest_line(line)
                if parsed is not None:
                    results.append(parsed)
        finally:
            if process.stdout is not None:
                process.stdout.close()
            returncode = process.wait()
            elapsed = time.monotonic() - start

    failed_count = sum(1 for _, status, _ in results if status != "Passed")
    slowest = sorted(results, key=lambda item: (-item[2], item[0]))[: max(0, top)]
    _safe_stdout_write(
        f"[timing] {phase}: {format_duration(elapsed)} "
        f"(exit {returncode}, {len(results)} tests, {failed_count} non-passing)\n"
    )
    if slowest:
        _safe_stdout_write(f"[timing] Top {len(slowest)} slowest tests ({phase}):\n")
        for index, (name, status, seconds) in enumerate(slowest, start=1):
            _safe_stdout_write(f"  {index:2d}. {seconds:6.2f}s  [{status}] {name}\n")

    _append_record(
        log_path,
        {
            "kind": "phase",
            "phase": phase,
            "seconds": round(elapsed, 3),
            "exit_code": returncode,
        },
    )
    _append_record(
        log_path,
        {
            "kind": "ctest",
            "phase": phase,
            "total_tests": len(results),
            "failed_tests": failed_count,
            "top_tests": [
                {"name": name, "status": status, "seconds": round(seconds, 3)}
                for name, status, seconds in slowest
            ],
        },
    )
    return returncode


def _extract_language_counts(container: object) -> dict[str, int]:
    if not isinstance(container, dict):
        return {}
    raw_counts = container.get("counts", container)
    if not isinstance(raw_counts, dict):
        return {}
    counts: dict[str, int] = {}
    for language, value in raw_counts.items():
        if isinstance(language, str) and type(value) is int:
            counts[language] = value
    return counts


def parse_sccache_stats(payload: Mapping[str, Any]) -> dict[str, Any]:
    stats = payload.get("stats")
    if not isinstance(stats, dict):
        stats = dict(payload)
    hits_by_lang = _extract_language_counts(stats.get("cache_hits"))
    misses_by_lang = _extract_language_counts(stats.get("cache_misses"))
    errors_by_lang = _extract_language_counts(stats.get("cache_errors"))
    languages = sorted(set(hits_by_lang) | set(misses_by_lang))
    per_language = [
        {
            "language": language,
            "hits": hits_by_lang.get(language, 0),
            "misses": misses_by_lang.get(language, 0),
        }
        for language in languages
    ]
    total_hits = sum(hits_by_lang.values())
    total_misses = sum(misses_by_lang.values())
    total_errors = sum(errors_by_lang.values())
    compile_requests = stats.get("compile_requests")
    non_cacheable = stats.get("requests_not_cacheable")
    cache_size = payload.get("cache_size")
    max_cache_size = payload.get("max_cache_size")
    return {
        "available": True,
        "compile_requests": compile_requests if type(compile_requests) is int else 0,
        "hits": total_hits,
        "misses": total_misses,
        "errors": total_errors,
        "non_cacheable": non_cacheable if type(non_cacheable) is int else 0,
        "cache_size_bytes": cache_size if type(cache_size) is int else None,
        "max_cache_size_bytes": max_cache_size if type(max_cache_size) is int else None,
        "languages": per_language,
    }


def record_sccache_stats(*, log_path: Path, phase: str = "sccache") -> int:
    candidate = os.environ.get("SCCACHE_EXE", "").strip()
    executable = candidate if candidate and Path(candidate).exists() else shutil.which("sccache")
    if not executable:
        _safe_stdout_write("[timing] sccache not available on this runner\n")
        _append_record(log_path, {"kind": "sccache", "phase": phase, "available": False})
        return 0
    try:
        completed = subprocess.run(
            [executable, "--show-stats", "--stats-format", "json"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        _safe_stdout_write(f"[timing] sccache stats failed: {type(error).__name__}\n")
        _append_record(log_path, {"kind": "sccache", "phase": phase, "available": False})
        return 0
    if completed.returncode != 0 or not completed.stdout.strip():
        _safe_stdout_write(
            f"[timing] sccache stats unavailable (exit {completed.returncode})\n"
        )
        _append_record(log_path, {"kind": "sccache", "phase": phase, "available": False})
        return 0
    try:
        parsed = json.loads(completed.stdout)
    except json.JSONDecodeError:
        _append_record(log_path, {"kind": "sccache", "phase": phase, "available": False})
        return 0
    if not isinstance(parsed, dict):
        _append_record(log_path, {"kind": "sccache", "phase": phase, "available": False})
        return 0
    summary = parse_sccache_stats(parsed)
    summary["kind"] = "sccache"
    summary["phase"] = phase
    _append_record(log_path, summary)
    total = summary["hits"] + summary["misses"]
    rate = (100.0 * summary["hits"] / total) if total else 0.0
    _safe_stdout_write(
        f"[timing] {phase}: hits={summary['hits']} misses={summary['misses']} "
        f"hit_rate={rate:.1f}% non_cacheable={summary['non_cacheable']} "
        f"errors={summary['errors']} size={format_bytes(summary['cache_size_bytes'])}\n"
    )
    return 0


def render_job_summary(records: Sequence[Mapping[str, Any]], *, title: str) -> str:
    lines = [f"### {title}", ""]
    phases = [record for record in records if record.get("kind") == "phase"]
    if phases:
        total_seconds = sum(float(record.get("seconds", 0.0)) for record in phases)
        lines.extend(
            [
                "| Phase | Duration | Share | Status |",
                "|---|---:|---:|---|",
            ]
        )
        for record in phases:
            name = _escape_cell(str(record.get("phase", "unknown")))
            seconds = float(record.get("seconds", 0.0))
            share = (100.0 * seconds / total_seconds) if total_seconds > 0.0 else 0.0
            exit_code = int(record.get("exit_code", 0))
            status = "ok" if exit_code == 0 else f"failed ({exit_code})"
            lines.append(f"| {name} | {format_duration(seconds)} | {share:.1f}% | {status} |")
        lines.append(f"| **Measured total** | **{format_duration(total_seconds)}** | **100.0%** | |")
        lines.append("")
    else:
        lines.extend(["_No timed phases recorded._", ""])

    sccache_records = [record for record in records if record.get("kind") == "sccache"]
    if sccache_records:
        latest = sccache_records[-1]
        lines.append("#### sccache")
        lines.append("")
        if not latest.get("available"):
            lines.extend(["_sccache unavailable or stats could not be read._", ""])
        else:
            lines.extend(["| Language | Hits | Misses | Hit rate |", "|---|---:|---:|---:|"])
            for entry in latest.get("languages", []):
                if not isinstance(entry, dict):
                    continue
                hits = int(entry.get("hits", 0))
                misses = int(entry.get("misses", 0))
                denom = hits + misses
                rate = f"{(100.0 * hits / denom):.1f}%" if denom else "n/a"
                lines.append(
                    f"| {_escape_cell(str(entry.get('language', 'unknown')))} | {hits} | {misses} | {rate} |"
                )
            total_hits = int(latest.get("hits", 0))
            total_misses = int(latest.get("misses", 0))
            total_denom = total_hits + total_misses
            total_rate = f"{(100.0 * total_hits / total_denom):.1f}%" if total_denom else "n/a"
            lines.append(f"| **Total** | **{total_hits}** | **{total_misses}** | **{total_rate}** |")
            lines.append("")
            size_text = format_bytes(latest.get("cache_size_bytes"))
            max_text = format_bytes(latest.get("max_cache_size_bytes"))
            lines.append(
                f"Compile requests: `{latest.get('compile_requests', 0)}` | "
                f"Non-cacheable: `{latest.get('non_cacheable', 0)}` | "
                f"Errors: `{latest.get('errors', 0)}` | "
                f"Cache size: `{size_text}` / `{max_text}`"
            )
            lines.append("")

    for record in records:
        if record.get("kind") != "ctest":
            continue
        top_tests = record.get("top_tests")
        if not isinstance(top_tests, list) or not top_tests:
            continue
        phase_name = _escape_cell(str(record.get("phase", "CTest")))
        total_tests = int(record.get("total_tests", len(top_tests)))
        failed_tests = int(record.get("failed_tests", 0))
        lines.append(
            f"#### Slowest CTest cases - {phase_name} "
            f"({total_tests} tests, {failed_tests} non-passing)"
        )
        lines.append("")
        lines.extend(["| # | Test | Duration | Status |", "|---:|---|---:|---|"])
        for index, test in enumerate(top_tests, start=1):
            if not isinstance(test, dict):
                continue
            name = _escape_cell(str(test.get("name", "")))
            seconds = float(test.get("seconds", 0.0))
            status = _escape_cell(str(test.get("status", "")))
            lines.append(f"| {index} | `{name}` | {format_duration(seconds)} | {status} |")
        lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def _parse_iso_timestamp(raw: object) -> datetime | None:
    if not isinstance(raw, str) or not raw:
        return None
    try:
        return datetime.fromisoformat(raw.replace("Z", "+00:00"))
    except ValueError:
        return None


def render_workflow_summary(jobs: Sequence[Mapping[str, Any]]) -> str:
    lines = [
        "### Workflow Timing Summary",
        "",
        "| Job | Queue | Execution | Total | Conclusion |",
        "|---|---:|---:|---:|---|",
    ]
    earliest: datetime | None = None
    latest: datetime | None = None
    for job in jobs:
        name = _escape_cell(str(job.get("name", "unknown")))
        created = _parse_iso_timestamp(job.get("created_at"))
        started = _parse_iso_timestamp(job.get("started_at"))
        completed = _parse_iso_timestamp(job.get("completed_at"))
        if created is not None and (earliest is None or created < earliest):
            earliest = created
        end_mark = completed or started
        if end_mark is not None and (latest is None or end_mark > latest):
            latest = end_mark
        queue_s = (
            max(0.0, (started - created).total_seconds())
            if created is not None and started is not None
            else None
        )
        exec_s = (
            max(0.0, (completed - started).total_seconds())
            if started is not None and completed is not None
            else None
        )
        total_s = (queue_s or 0.0) + exec_s if exec_s is not None else None
        conclusion = str(job.get("conclusion") or job.get("status") or "unknown")
        queue_text = format_duration(queue_s) if queue_s is not None else "n/a"
        exec_text = format_duration(exec_s) if exec_s is not None else "in progress"
        total_text = format_duration(total_s) if total_s is not None else "in progress"
        lines.append(
            f"| {name} | {queue_text} | {exec_text} | {total_text} | {_escape_cell(conclusion)} |"
        )
    if earliest is not None and latest is not None:
        wall_s = max(0.0, (latest - earliest).total_seconds())
        lines.append(f"| **Workflow wall-clock span** | | | **{format_duration(wall_s)}** | |")
    lines.append("")
    return "\n".join(lines)


def write_summary(path: Path | None, markdown: str) -> None:
    if path is not None:
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("a", encoding="utf-8") as stream:
            stream.write(markdown)
            if not markdown.endswith("\n\n"):
                stream.write("\n")
    _safe_stdout_write(markdown if markdown.endswith("\n") else markdown + "\n")


def publish_workflow_summary(
    *,
    repository: str,
    run_id: int,
    github_step_summary: Path | None,
) -> int:
    if not REPOSITORY_PATTERN.fullmatch(repository) or run_id <= 0:
        print("[timing] workflow-summary skipped: invalid repository or run ID", file=sys.stderr)
        return 0
    if not (os.environ.get("GH_TOKEN", "").strip() or os.environ.get("GITHUB_TOKEN", "").strip()):
        print("[timing] workflow-summary skipped: no GitHub token available", file=sys.stderr)
        return 0
    command = [
        "gh",
        "api",
        f"repos/{repository}/actions/runs/{run_id}/jobs?per_page=100",
        "--hostname",
        "github.com",
        "--paginate",
        "--slurp",
    ]
    try:
        completed = subprocess.run(
            command, capture_output=True, text=True, check=False, timeout=60
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        print(f"[timing] workflow-summary skipped: {type(error).__name__}", file=sys.stderr)
        return 0
    if completed.returncode != 0 or not completed.stdout.strip():
        print(
            f"[timing] workflow-summary skipped: gh api exited {completed.returncode}",
            file=sys.stderr,
        )
        return 0
    try:
        pages = json.loads(completed.stdout)
    except json.JSONDecodeError:
        print("[timing] workflow-summary skipped: malformed JSON from GitHub", file=sys.stderr)
        return 0
    jobs: list[dict[str, Any]] = []
    if isinstance(pages, list):
        for page in pages:
            if isinstance(page, dict) and isinstance(page.get("jobs"), list):
                jobs.extend(item for item in page["jobs"] if isinstance(item, dict))
    if not jobs:
        return 0
    write_summary(github_step_summary, render_workflow_summary(jobs))
    return 0


def _strip_separator(command: Sequence[str]) -> list[str]:
    values = list(command)
    return values[1:] if values[:1] == ["--"] else values


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="subcommand", required=True)

    run_parser = subparsers.add_parser("run", help="Time a command and log its duration")
    run_parser.add_argument("--log", type=Path, required=True)
    run_parser.add_argument("--phase", required=True)
    run_parser.add_argument("--group", action="store_true")
    run_parser.add_argument("command", nargs=argparse.REMAINDER)

    ctest_parser = subparsers.add_parser("ctest", help="Time CTest and record slowest tests")
    ctest_parser.add_argument("--log", type=Path, required=True)
    ctest_parser.add_argument("--phase", required=True)
    ctest_parser.add_argument("--top", type=int, default=10)
    ctest_parser.add_argument("command", nargs=argparse.REMAINDER)

    sccache_parser = subparsers.add_parser("sccache", help="Record sccache statistics")
    sccache_parser.add_argument("--log", type=Path, required=True)
    sccache_parser.add_argument("--phase", default="sccache")

    summary_parser = subparsers.add_parser("summary", help="Render job timing summary")
    summary_parser.add_argument("--log", type=Path, required=True)
    summary_parser.add_argument("--title", required=True)
    summary_parser.add_argument("--github-step-summary", type=Path)

    workflow_parser = subparsers.add_parser(
        "workflow-summary", help="Render run-wide job timings from the GitHub API"
    )
    workflow_parser.add_argument("--repository", required=True)
    workflow_parser.add_argument("--run-id", type=int, required=True)
    workflow_parser.add_argument("--github-step-summary", type=Path)
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    _configure_stdio_utf8()
    args = _parser().parse_args(argv)
    if args.subcommand == "run":
        return run_phase(
            log_path=args.log,
            phase=args.phase,
            command=_strip_separator(args.command),
            group=args.group,
        )
    if args.subcommand == "ctest":
        return run_ctest_phase(
            log_path=args.log,
            phase=args.phase,
            command=_strip_separator(args.command),
            top=args.top,
        )
    if args.subcommand == "sccache":
        return record_sccache_stats(log_path=args.log, phase=args.phase)
    if args.subcommand == "summary":
        markdown = render_job_summary(_load_records(args.log), title=args.title)
        write_summary(args.github_step_summary, markdown)
        return 0
    return publish_workflow_summary(
        repository=args.repository,
        run_id=args.run_id,
        github_step_summary=args.github_step_summary,
    )


if __name__ == "__main__":
    raise SystemExit(main())
