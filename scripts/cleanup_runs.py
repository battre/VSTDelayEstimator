#!/usr/bin/env python3
"""Delete partial or outdated run folders ignored by VST Delay Estimator reports.

Scans one or more batch directories (or individual project directories),
identifies the active run referenced by `master_report.html`, `batch_plan.yaml`,
`latest_summary.yaml`, or `project.yaml`, and offers to delete any remaining
partial (incomplete) or outdated run folders after a concise confirmation.

Example:
    python3 scripts/cleanup_runs.py \
        "/Users/domi/tmp/Cinematic Studio Brass" \
        "/Users/domi/tmp/Cinematic Studio Woodwinds" \
        "/Users/domi/tmp/Cinematic Studio Strings"
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import sys
import time
import urllib.parse
from dataclasses import dataclass
from pathlib import Path

REPORT_HREF_RE = re.compile(r'"reportHref"\s*:\s*"([^"]+)"')
YAML_RUN_DIR_RE = re.compile(r'^\s*(?:last_run_dir|run_dir)\s*:\s*(.+?)\s*$', re.MULTILINE)


@dataclass
class RunCandidate:
    batch_name: str
    project_name: str
    run_dir: Path
    reason: str  # "partial" or "outdated"
    file_count: int
    total_bytes: int


def human_bytes(num_bytes: int) -> str:
    size = float(num_bytes)
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if size < 1024.0 or unit == "TB":
            return f"{size:.1f} {unit}" if unit != "B" else f"{int(size)} B"
        size /= 1024.0
    return f"{num_bytes} B"


def dir_stats(root: Path) -> tuple[int, int, float]:
    """Return (file_count, total_bytes, latest_mtime) recursively under root."""
    files = 0
    total = 0
    try:
        latest_mtime = os.lstat(root).st_mtime
    except OSError:
        latest_mtime = 0.0
    for dirpath, _dirnames, filenames in os.walk(root):
        try:
            dm = os.lstat(dirpath).st_mtime
            if dm > latest_mtime:
                latest_mtime = dm
        except OSError:
            pass
        files += len(filenames)
        for name in filenames:
            try:
                st = os.lstat(os.path.join(dirpath, name))
                total += st.st_size
                if st.st_mtime > latest_mtime:
                    latest_mtime = st.st_mtime
            except OSError:
                pass
    return files, total, latest_mtime


def strip_yaml_quotes(val: str) -> str:
    val = val.strip()
    if len(val) >= 2 and val[0] == val[-1] and val[0] in ("'", '"'):
        return val[1:-1]
    return val


def collect_protected_runs_from_batch(batch_root: Path) -> set[Path]:
    """Return resolved run directories referenced by master_report.html or batch_plan.yaml."""
    protected: set[Path] = set()

    master = batch_root / "master_report.html"
    if master.is_file():
        text = master.read_text(encoding="utf-8", errors="replace")
        for raw_href in REPORT_HREF_RE.findall(text):
            decoded = urllib.parse.unquote(raw_href.replace("\\/", "/"))
            if not decoded:
                continue
            target = (batch_root / decoded).resolve()
            if target.name == "report.html" and target.parent.parent.name == "runs":
                protected.add(target.parent)

    plan = batch_root / "batch_plan.yaml"
    if plan.is_file():
        text = plan.read_text(encoding="utf-8", errors="replace")
        for match in YAML_RUN_DIR_RE.findall(text):
            raw = strip_yaml_quotes(match)
            if not raw or raw == "null" or raw == "~":
                continue
            p = Path(raw)
            resolved = p.resolve() if p.is_absolute() else (batch_root / p).resolve()
            if resolved.parent.name == "runs":
                protected.add(resolved)

    return protected


def collect_protected_run_for_project(proj_dir: Path) -> Path | None:
    """Return the active run directory for a single project, if any."""
    latest_summary = proj_dir / "latest_summary.yaml"
    if latest_summary.is_file():
        text = latest_summary.read_text(encoding="utf-8", errors="replace")
        for match in YAML_RUN_DIR_RE.findall(text):
            raw = strip_yaml_quotes(match)
            if not raw:
                continue
            p = Path(raw)
            resolved = p.resolve() if p.is_absolute() else (proj_dir / p).resolve()
            if resolved.is_dir() and resolved.parent.name == "runs":
                return resolved

    proj_yaml = proj_dir / "project.yaml"
    if proj_yaml.is_file():
        text = proj_yaml.read_text(encoding="utf-8", errors="replace")
        for match in YAML_RUN_DIR_RE.findall(text):
            raw = strip_yaml_quotes(match)
            if not raw:
                continue
            p = Path(raw)
            resolved = p.resolve() if p.is_absolute() else (proj_dir / p).resolve()
            # Only protect project.yaml's last_run_dir if it actually finished a report
            if resolved.is_dir() and resolved.parent.name == "runs" and (resolved / "report.html").is_file():
                return resolved

    return None


def find_project_dirs(root: Path) -> list[Path]:
    """Return project directories (those containing a runs/ folder) under root."""
    if (root / "runs").is_dir():
        return [root]
    projects: list[Path] = []
    for child in sorted(root.iterdir()):
        if child.is_dir() and (child / "runs").is_dir():
            projects.append(child)
    return projects


def scan_root(
    root: Path,
    *,
    partial_only: bool,
    outdated_only: bool,
    min_age_sec: float,
) -> tuple[list[RunCandidate], int]:
    root_resolved = root.resolve()
    batch_protected = collect_protected_runs_from_batch(root_resolved)
    candidates: list[RunCandidate] = []
    skipped_recent = 0
    now = time.time()

    for proj_dir in find_project_dirs(root_resolved):
        runs_dir = proj_dir / "runs"
        run_dirs = sorted(p.resolve() for p in runs_dir.iterdir() if p.is_dir())
        if not run_dirs:
            continue

        proj_protected = {r for r in run_dirs if r in batch_protected}
        if not proj_protected:
            fallback = collect_protected_run_for_project(proj_dir)
            if fallback is not None and fallback in run_dirs:
                proj_protected.add(fallback)

        for rd in run_dirs:
            if rd in proj_protected:
                continue

            has_report = (rd / "report.html").is_file()
            if not has_report:
                reason = "partial"
            elif proj_protected:
                reason = "outdated"
            else:
                # No active run known for this project; don't delete a completed report
                continue

            if partial_only and reason != "partial":
                continue
            if outdated_only and reason != "outdated":
                continue

            file_count, total_bytes, latest_mtime = dir_stats(rd)
            if min_age_sec > 0 and (now - latest_mtime) < min_age_sec:
                skipped_recent += 1
                continue

            candidates.append(
                RunCandidate(
                    batch_name=root_resolved.name,
                    project_name=proj_dir.name,
                    run_dir=rd,
                    reason=reason,
                    file_count=file_count,
                    total_bytes=total_bytes,
                )
            )

    return candidates, skipped_recent


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Delete partial or outdated run folders ignored by VST Delay Estimator reports."
    )
    parser.add_argument(
        "inputs",
        nargs="+",
        type=Path,
        help="One or more batch directories or individual project directories to clean.",
    )
    group = parser.add_mutually_exclusive_group()
    group.add_argument(
        "--partial-only",
        action="store_true",
        help="Only delete partial/incomplete runs (missing report.html).",
    )
    group.add_argument(
        "--outdated-only",
        action="store_true",
        help="Only delete outdated completed runs superseded by a newer active run.",
    )
    parser.add_argument(
        "--min-age-min",
        type=float,
        default=10.0,
        help="Skip run folders modified within the last N minutes to protect active runs (default: 10).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="List runs that would be deleted without prompting or deleting anything.",
    )
    parser.add_argument(
        "-y",
        "--yes",
        action="store_true",
        help="Skip the confirmation prompt and delete immediately.",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)

    all_candidates: list[RunCandidate] = []
    total_skipped_recent = 0
    min_age_sec = max(0.0, args.min_age_min * 60.0)
    for raw in args.inputs:
        p = raw.resolve()
        if not p.is_dir():
            print(f"Error: directory does not exist: {raw}", file=sys.stderr)
            return 1
        found, skipped_recent = scan_root(
            p,
            partial_only=args.partial_only,
            outdated_only=args.outdated_only,
            min_age_sec=min_age_sec,
        )
        all_candidates.extend(found)
        total_skipped_recent += skipped_recent

    if total_skipped_recent > 0:
        print(
            f"Note: skipped {total_skipped_recent} recently modified run folder(s) "
            f"(< {args.min_age_min:g} min old, possibly still in progress).\n"
        )

    if not all_candidates:
        print("No partial or outdated run folders found.")
        return 0

    # Group by batch for readable, concise output (one line per run folder)
    by_batch: dict[str, list[RunCandidate]] = {}
    for c in all_candidates:
        by_batch.setdefault(c.batch_name, []).append(c)

    print("Run folders to delete:\n")
    for batch_name, items in by_batch.items():
        batch_bytes = sum(i.total_bytes for i in items)
        print(f"  {batch_name} ({len(items)} run folder(s), {human_bytes(batch_bytes)}):")
        for c in items:
            rel = f"{c.project_name}/runs/{c.run_dir.name}"
            print(
                f"    - [{c.reason:8s}] {rel}  "
                f"({c.file_count:,} files, {human_bytes(c.total_bytes)})"
            )
        print()

    partial_cnt = sum(1 for c in all_candidates if c.reason == "partial")
    outdated_cnt = sum(1 for c in all_candidates if c.reason == "outdated")
    total_files = sum(c.file_count for c in all_candidates)
    total_bytes = sum(c.total_bytes for c in all_candidates)

    print(
        f"Total: {len(all_candidates)} run folder(s) "
        f"({partial_cnt} partial, {outdated_cnt} outdated), "
        f"{total_files:,} files, {human_bytes(total_bytes)}."
    )

    if args.dry_run:
        print("Dry run — nothing was deleted.")
        return 0

    if not args.yes:
        try:
            reply = input(
                f"\nDelete these {len(all_candidates)} run folder(s) "
                f"({human_bytes(total_bytes)})? [y/N]: "
            ).strip().lower()
        except (EOFError, KeyboardInterrupt):
            print("\nAborted.")
            return 1
        if reply not in ("y", "yes"):
            print("Aborted — nothing was deleted.")
            return 0

    deleted = 0
    reclaimed = 0
    for c in all_candidates:
        try:
            shutil.rmtree(c.run_dir)
            deleted += 1
            reclaimed += c.total_bytes
        except OSError as exc:
            print(f"Error deleting {c.run_dir}: {exc}", file=sys.stderr)

    print(f"Deleted {deleted}/{len(all_candidates)} run folder(s), reclaimed {human_bytes(reclaimed)}.")
    return 0 if deleted == len(all_candidates) else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
