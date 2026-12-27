#!/usr/bin/env python3
"""Reset measured outputs for one or more batch_plan.yaml files while preserving
saved plugin patches (patches/, plugin.yaml, project.yaml).

For every instrument listed in each batch_plan.yaml, this script removes:
  - <project_dir>/runs/
  - <project_dir>/articulations/        (unless --keep-articulations is set)
  - <project_dir>/latest_summary.yaml

By default, runs in DRY-RUN mode and only prints what would be deleted (along
with a warning if any manual anchors or chosen delays would be lost).  Pass
--execute to actually delete the files.

Usage:
  scripts/reset_batch_projects.py path/to/batch_plan.yaml [more_plans.yaml ...]
  scripts/reset_batch_projects.py --execute path/to/batch_plan.yaml
  scripts/reset_batch_projects.py --execute --reset-status path/to/batch_plan.yaml
"""

import argparse
import glob
import os
import re
import shutil
import sys
from pathlib import Path
from typing import List, Optional, Tuple


def format_bytes(n: int) -> str:
    size = float(n)
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if size < 1024.0 or unit == "TB":
            return f"{size:.1f} {unit}" if unit != "B" else f"{int(size)} B"
        size /= 1024.0
    return f"{n} B"


def dir_size_bytes(path: Path) -> int:
    total = 0
    if path.is_file() or path.is_symlink():
        try:
            return path.stat().st_size
        except OSError:
            return 0
    for root, _, files in os.walk(path):
        for fn in files:
            try:
                total += os.path.getsize(os.path.join(root, fn))
            except OSError:
                pass
    return total


def strip_yaml_scalar(raw: str) -> str:
    s = raw.strip()
    if len(s) >= 2 and ((s[0] == '"' and s[-1] == '"') or (s[0] == "'" and s[-1] == "'")):
        return s[1:-1]
    # Strip trailing inline comment if unquoted
    m = re.match(r"^(.*?)\s+#.*$", s)
    return m.group(1).strip() if m else s


def parse_batch_plan(plan_path: Path) -> Tuple[Path, List[Tuple[str, Path]]]:
    """Return (resolved_output_root, [(instrument_label, resolved_project_dir), ...])."""
    plan_dir = plan_path.parent
    output_root_str: Optional[str] = None
    instruments: List[dict] = []
    in_instruments = False
    cur: Optional[dict] = None

    with plan_path.open("r", encoding="utf-8") as f:
        for raw in f:
            line = raw.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue

            if not line.startswith(" "):
                if line.startswith("instruments:"):
                    in_instruments = True
                    continue
                in_instruments = False
                if line.startswith("output_root:"):
                    output_root_str = strip_yaml_scalar(line.split(":", 1)[1])
                continue

            if not in_instruments:
                continue

            m_item = re.match(r"^\s+-\s+([A-Za-z0-9_]+)\s*:\s*(.*)$", line)
            if m_item:
                if cur is not None:
                    instruments.append(cur)
                cur = {m_item.group(1): strip_yaml_scalar(m_item.group(2))}
                continue

            m_kv = re.match(r"^\s+([A-Za-z0-9_]+)\s*:\s*(.*)$", line)
            if m_kv and cur is not None:
                cur[m_kv.group(1)] = strip_yaml_scalar(m_kv.group(2))

    if cur is not None:
        instruments.append(cur)

    if output_root_str:
        out_root = Path(output_root_str)
        if not out_root.is_absolute():
            out_root = (plan_dir / out_root).resolve()
    else:
        out_root = plan_dir.resolve()

    resolved: List[Tuple[str, Path]] = []
    seen = set()
    for inst in instruments:
        pdir_str = inst.get("project_dir") or inst.get("id")
        if not pdir_str:
            continue
        pdir = Path(pdir_str)
        if not pdir.is_absolute():
            pdir = (out_root / pdir).resolve()
        if pdir in seen:
            continue
        seen.add(pdir)
        label = inst.get("instrument") or inst.get("id") or pdir.name
        resolved.append((label, pdir))

    return out_root, resolved


def count_user_annotations(proj_dir: Path) -> Tuple[int, int]:
    """Return (manual_anchor_cells, chosen_delay_articulations) in proj_dir."""
    anchors = 0
    for yf in glob.glob(str(proj_dir / "runs" / "*" / "features" / "*.yaml")):
        try:
            txt = Path(yf).read_text(encoding="utf-8", errors="ignore")
            if "manual_anchor_ms:" in txt or "manual_attack_anchor_ms:" in txt:
                anchors += 1
        except OSError:
            pass

    chosen = 0
    for yf in glob.glob(str(proj_dir / "articulations" / "*.yaml")):
        try:
            txt = Path(yf).read_text(encoding="utf-8", errors="ignore")
            if "chosen_track_delay_ms:" in txt or "chosen_attack_delay_ms:" in txt:
                chosen += 1
        except OSError:
            pass

    return anchors, chosen


def reset_plan_statuses(plan_path: Path, execute: bool) -> int:
    """Reset status: done/failed -> status: ready in batch_plan.yaml."""
    lines = plan_path.read_text(encoding="utf-8").splitlines(keepends=True)
    changed = 0
    new_lines = []
    for line in lines:
        m = re.match(r"^(\s+status:\s*)(done|failed)(\s*(?:#.*)?)$", line.rstrip("\r\n"))
        if m:
            eol = "\r\n" if line.endswith("\r\n") else "\n"
            new_lines.append(f"{m.group(1)}ready{m.group(3)}{eol}")
            changed += 1
        else:
            new_lines.append(line)
    if execute and changed > 0:
        plan_path.write_text("".join(new_lines), encoding="utf-8")
    return changed


def resolve_plan_args(raw_args: List[str]) -> List[Path]:
    plans: List[Path] = []
    for arg in raw_args:
        p = Path(arg).expanduser()
        if p.is_dir():
            cand = p / "batch_plan.yaml"
            if cand.is_file():
                plans.append(cand.resolve())
            else:
                print(f"ERROR: No batch_plan.yaml found in directory: {p}", file=sys.stderr)
                sys.exit(2)
        elif p.is_file():
            plans.append(p.resolve())
        else:
            print(f"ERROR: Path not found: {p}", file=sys.stderr)
            sys.exit(2)
    return plans


def main() -> int:
    ap = argparse.ArgumentParser(
        description=(
            "Delete runs/, articulations/, and latest_summary.yaml for projects "
            "referenced by one or more batch_plan.yaml files while keeping saved patches."
        )
    )
    ap.add_argument(
        "plans",
        nargs="+",
        help="One or more batch_plan.yaml files (or directories containing batch_plan.yaml).",
    )
    ap.add_argument(
        "--execute",
        action="store_true",
        help="Actually delete files (default is dry-run).",
    )
    ap.add_argument(
        "--keep-articulations",
        action="store_true",
        help="Keep articulations/ and only delete runs/ and latest_summary.yaml.",
    )
    ap.add_argument(
        "--reset-status",
        action="store_true",
        help="Also reset 'status: done/failed' to 'status: ready' in each batch_plan.yaml.",
    )
    ap.add_argument(
        "--skip-annotated",
        action="store_true",
        help="Skip projects that contain manual anchors or chosen delays.",
    )
    args = ap.parse_args()

    plan_paths = resolve_plan_args(args.plans)
    mode_tag = "EXECUTE" if args.execute else "DRY-RUN"

    total_projects = 0
    total_targets = 0
    total_bytes = 0
    total_anchors = 0
    total_chosen = 0
    total_skipped = 0

    for plan_path in plan_paths:
        out_root, instruments = parse_batch_plan(plan_path)
        print(f"\n=== [{mode_tag}] {plan_path} ({len(instruments)} instruments) ===")
        print(f"    output_root: {out_root}")

        for label, proj_dir in instruments:
            total_projects += 1
            if not proj_dir.is_dir():
                print(f"  - {label}: project dir not found ({proj_dir}) — skipping")
                continue

            targets: List[Path] = []
            for name in ("runs", "articulations", "latest_summary.yaml"):
                if name == "articulations" and args.keep_articulations:
                    continue
                cand = proj_dir / name
                if cand.exists() or cand.is_symlink():
                    targets.append(cand)

            if not targets:
                print(f"  - {label}: already clean")
                continue

            anchors, chosen = count_user_annotations(proj_dir)
            if args.keep_articulations:
                chosen = 0

            if args.skip_annotated and (anchors > 0 or chosen > 0):
                total_skipped += 1
                print(
                    f"  - {label}: SKIPPED (has {anchors} manual anchor(s), "
                    f"{chosen} chosen delay(s))"
                )
                continue

            proj_bytes = sum(dir_size_bytes(t) for t in targets)
            total_bytes += proj_bytes
            total_targets += len(targets)
            total_anchors += anchors
            total_chosen += chosen

            has_patches = (proj_dir / "patches").is_dir()
            warn = ""
            if anchors > 0 or chosen > 0:
                warn = f"  [WARNING: {anchors} manual anchor(s), {chosen} chosen delay(s)!]"
            kept_note = " (keeping patches/)" if has_patches else ""
            names = ", ".join(t.name + ("/" if t.is_dir() else "") for t in targets)
            action = "DELETED" if args.execute else "Would delete"
            print(f"  - {label}: {action} {names} ({format_bytes(proj_bytes)}){kept_note}{warn}")

            if args.execute:
                for t in targets:
                    if t.is_dir() and not t.is_symlink():
                        shutil.rmtree(t)
                    else:
                        t.unlink()

        if args.reset_status:
            n_reset = reset_plan_statuses(plan_path, args.execute)
            verb = "Reset" if args.execute else "Would reset"
            print(f"  * {verb} {n_reset} instrument status(es) to 'ready' in {plan_path.name}")

    print("\n--- Summary ---")
    print(f"Plans processed : {len(plan_paths)}")
    print(f"Projects checked: {total_projects} (skipped: {total_skipped})")
    print(f"Items to remove : {total_targets} ({format_bytes(total_bytes)})")
    if total_anchors > 0 or total_chosen > 0:
        print(
            f"WARNING         : {total_anchors} manual anchor(s) and "
            f"{total_chosen} chosen delay(s) in targeted projects!"
        )
    if not args.execute:
        print("Dry-run only — nothing was deleted. Re-run with --execute to delete.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
