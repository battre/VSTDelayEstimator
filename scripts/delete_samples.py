#!/usr/bin/env python3
"""Delete recorded .wav sample files from VST Delay Estimator runs to free disk space.

Removes `.wav` files under `runs/<run_id>/audio/` while keeping `features/`,
`manifest.yaml`, `velocity_zones.yaml`, `report.html`, `latest_summary.yaml`,
and `master_report.html` intact so reports can still be viewed and regenerated
with `vstdelayest-cli report` or `vstdelayest-cli reanalyze`.

Note: Once `.wav` files are deleted, you can no longer play back cells in the
Cell Inspector or re-extract audio-based onset detectors (`reanalyze --force`).

Example:
    python3 scripts/delete_samples.py \\
        "/Users/domi/tmp/Cinematic Studio Brass" \\
        "/Users/domi/tmp/Cinematic Studio Woodwinds" \\
        "/Users/domi/tmp/Cinematic Studio Strings"
"""

from __future__ import annotations

import argparse
import os
import sys
import time
from dataclasses import dataclass
from pathlib import Path


@dataclass
class AudioDirCandidate:
    batch_name: str
    label: str
    audio_dir: Path
    wav_count: int
    total_bytes: int


def human_bytes(num_bytes: int) -> str:
    size = float(num_bytes)
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if size < 1024.0 or unit == "TB":
            return f"{size:.1f} {unit}" if unit != "B" else f"{int(size)} B"
        size /= 1024.0
    return f"{num_bytes} B"


def scan_audio_dir(audio_dir: Path) -> tuple[int, int, float]:
    """Return (wav_count, total_bytes, latest_mtime) for .wav files inside audio_dir."""
    count = 0
    total = 0
    try:
        latest_mtime = os.lstat(audio_dir).st_mtime
    except OSError:
        latest_mtime = 0.0

    try:
        with os.scandir(audio_dir) as it:
            for entry in it:
                if not entry.is_file(follow_symlinks=False):
                    continue
                if not entry.name.lower().endswith(".wav"):
                    continue
                try:
                    st = entry.stat(follow_symlinks=False)
                except OSError:
                    continue
                count += 1
                total += st.st_size
                if st.st_mtime > latest_mtime:
                    latest_mtime = st.st_mtime
    except OSError:
        pass
    return count, total, latest_mtime


def find_run_dirs(root: Path) -> list[tuple[str, Path]]:
    """Return list of (project_name, run_dir) under a batch, project, or run directory."""
    # Case 1: root is itself a run directory inside a runs/ folder
    if root.parent.name == "runs" and (root / "audio").is_dir():
        return [(root.parent.parent.name, root)]

    # Case 2: root is a single project directory (contains runs/)
    if (root / "runs").is_dir():
        return [
            (root.name, p.resolve())
            for p in sorted((root / "runs").iterdir())
            if p.is_dir()
        ]

    # Case 3: root is a batch directory (contains <project>/runs/<run_id>)
    results: list[tuple[str, Path]] = []
    for child in sorted(root.iterdir()):
        runs_dir = child / "runs"
        if child.is_dir() and runs_dir.is_dir():
            for rd in sorted(runs_dir.iterdir()):
                if rd.is_dir():
                    results.append((child.name, rd.resolve()))
    return results


def scan_root(root: Path, *, min_age_sec: float) -> tuple[list[AudioDirCandidate], int]:
    root_resolved = root.resolve()
    candidates: list[AudioDirCandidate] = []
    skipped_recent = 0
    now = time.time()

    for proj_name, run_dir in find_run_dirs(root_resolved):
        audio_dir = run_dir / "audio"
        if not audio_dir.is_dir():
            continue

        wav_count, total_bytes, latest_mtime = scan_audio_dir(audio_dir)
        if wav_count == 0:
            continue

        if min_age_sec > 0 and (now - latest_mtime) < min_age_sec:
            skipped_recent += 1
            continue

        candidates.append(
            AudioDirCandidate(
                batch_name=root_resolved.name,
                label=f"{proj_name}/runs/{run_dir.name}/audio",
                audio_dir=audio_dir,
                wav_count=wav_count,
                total_bytes=total_bytes,
            )
        )

    return candidates, skipped_recent


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Delete recorded .wav sample files from VST Delay Estimator runs to free disk space."
    )
    parser.add_argument(
        "inputs",
        nargs="+",
        type=Path,
        help="One or more batch directories, project directories, or run directories.",
    )
    parser.add_argument(
        "--min-age-min",
        type=float,
        default=10.0,
        help="Skip audio folders modified within the last N minutes to protect active runs (default: 10).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Show which audio folders would be emptied without prompting or deleting anything.",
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

    all_candidates: list[AudioDirCandidate] = []
    total_skipped_recent = 0
    min_age_sec = max(0.0, args.min_age_min * 60.0)

    for raw in args.inputs:
        p = raw.resolve()
        if not p.is_dir():
            print(f"Error: directory does not exist: {raw}", file=sys.stderr)
            return 1
        found, skipped_recent = scan_root(p, min_age_sec=min_age_sec)
        all_candidates.extend(found)
        total_skipped_recent += skipped_recent

    if total_skipped_recent > 0:
        print(
            f"Note: skipped {total_skipped_recent} recently modified audio folder(s) "
            f"(< {args.min_age_min:g} min old, possibly still in progress).\n"
        )

    if not all_candidates:
        print("No .wav sample files found to delete.")
        return 0

    by_batch: dict[str, list[AudioDirCandidate]] = {}
    for c in all_candidates:
        by_batch.setdefault(c.batch_name, []).append(c)

    print("Sample audio folders to clear (.wav files only):\n")
    for batch_name, items in by_batch.items():
        batch_wavs = sum(i.wav_count for i in items)
        batch_bytes = sum(i.total_bytes for i in items)
        print(
            f"  {batch_name} ({len(items)} run(s), {batch_wavs:,} .wav files, "
            f"{human_bytes(batch_bytes)}):"
        )
        for c in items:
            print(
                f"    - {c.label}  ({c.wav_count:,} .wav files, {human_bytes(c.total_bytes)})"
            )
        print()

    total_wavs = sum(c.wav_count for c in all_candidates)
    total_bytes = sum(c.total_bytes for c in all_candidates)

    print(
        f"Total: {total_wavs:,} .wav file(s) across {len(all_candidates)} run(s), "
        f"{human_bytes(total_bytes)}."
    )
    print(
        "Kept: features/, manifest.yaml, velocity_zones.yaml, report.html, "
        "latest_summary.yaml, and master_report.html."
    )

    if args.dry_run:
        print("Dry run — nothing was deleted.")
        return 0

    if not args.yes:
        try:
            reply = input(
                f"\nDelete {total_wavs:,} .wav file(s) across {len(all_candidates)} run(s) "
                f"({human_bytes(total_bytes)})? [y/N]: "
            ).strip().lower()
        except (EOFError, KeyboardInterrupt):
            print("\nAborted.")
            return 1
        if reply not in ("y", "yes"):
            print("Aborted — nothing was deleted.")
            return 0

    deleted_files = 0
    reclaimed = 0
    errors = 0

    for c in all_candidates:
        try:
            with os.scandir(c.audio_dir) as it:
                for entry in it:
                    if not entry.is_file(follow_symlinks=False):
                        continue
                    if not entry.name.lower().endswith(".wav"):
                        continue
                    try:
                        size = entry.stat(follow_symlinks=False).st_size
                        os.unlink(entry.path)
                        deleted_files += 1
                        reclaimed += size
                    except OSError as exc:
                        errors += 1
                        print(f"Error deleting {entry.path}: {exc}", file=sys.stderr)
            # Remove audio/ directory if it is now empty
            try:
                if not any(c.audio_dir.iterdir()):
                    c.audio_dir.rmdir()
            except OSError:
                pass
        except OSError as exc:
            errors += 1
            print(f"Error scanning {c.audio_dir}: {exc}", file=sys.stderr)

    print(
        f"Deleted {deleted_files:,} .wav file(s), reclaimed {human_bytes(reclaimed)}."
    )
    return 0 if errors == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
