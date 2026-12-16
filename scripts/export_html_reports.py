#!/usr/bin/env python3
"""Export only HTML reports from VST Delay Estimator batch directories.

Copies `master_report.html` and the per-instrument `report.html` files it
references (preserving relative paths so links keep working), excluding all
audio samples, expression maps, plugin patches, and YAML metadata.

Example:
    python3 scripts/export_html_reports.py \\
        -o ./exported-reports \\
        "/Users/domi/tmp/Cinematic Studio Brass" \\
        "/Users/domi/tmp/Cinematic Studio Woodwinds" \\
        "/Users/domi/tmp/Cinematic Studio Strings"
"""

from __future__ import annotations

import argparse
import html
import re
import shutil
import sys
import urllib.parse
from pathlib import Path

REPORT_HREF_RE = re.compile(r'"reportHref"\s*:\s*"([^"]+)"')


def extract_linked_reports(master_html: str) -> list[str]:
    """Return unique relative paths referenced by reportHref in master_report.html."""
    seen: set[str] = set()
    result: list[str] = []
    for raw_href in REPORT_HREF_RE.findall(master_html):
        # Unescape JSON forward slashes if present and decode URL percent-encoding
        decoded = urllib.parse.unquote(raw_href.replace("\\/", "/"))
        if not decoded or decoded in seen:
            continue
        seen.add(decoded)
        result.append(decoded)
    return result


def resolve_within(root: Path, rel_path: str) -> Path | None:
    """Resolve rel_path under root, returning None if it escapes root or is not .html."""
    rel = Path(rel_path)
    if rel.is_absolute():
        return None
    try:
        resolved = (root / rel).resolve()
        resolved.relative_to(root.resolve())
    except ValueError:
        return None
    if resolved.suffix.lower() != ".html":
        return None
    return resolved


def sanitize_local_prefix(content: str, batch_root: Path) -> str:
    """Strip the local parent directory prefix above batch_root from HTML text."""
    root_resolved = batch_root.resolve()
    parent_str = str(root_resolved.parent)
    if not parent_str or parent_str == "/":
        return content
    prefix = parent_str.rstrip("/") + "/"
    # Also handle JSON-escaped forward slashes just in case
    content = content.replace(prefix, "")
    content = content.replace(prefix.replace("/", "\\/"), "")
    return content


def copy_html_file(src: Path, dst: Path, batch_root: Path, keep_paths: bool) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if keep_paths:
        shutil.copy2(src, dst)
        return
    text = src.read_text(encoding="utf-8")
    text = sanitize_local_prefix(text, batch_root)
    dst.write_text(text, encoding="utf-8")


def export_batch(
    batch_root: Path,
    dest_root: Path,
    all_runs: bool,
    keep_paths: bool,
) -> tuple[bool, int]:
    """Export HTML files from one batch directory.

    Returns (has_master_report, num_html_files_copied).
    """
    batch_resolved = batch_root.resolve()
    master_src = batch_resolved / "master_report.html"
    copied: set[Path] = set()

    if master_src.is_file() and not all_runs:
        master_text = master_src.read_text(encoding="utf-8")
        copy_html_file(master_src, dest_root / "master_report.html", batch_resolved, keep_paths)
        copied.add(master_src)

        for rel_href in extract_linked_reports(master_text):
            src = resolve_within(batch_resolved, rel_href)
            if src is None or not src.is_file():
                print(
                    f"  [warn] Referenced report not found in '{batch_root.name}': {rel_href}",
                    file=sys.stderr,
                )
                continue
            rel = src.relative_to(batch_resolved)
            copy_html_file(src, dest_root / rel, batch_resolved, keep_paths)
            copied.add(src)
        return True, len(copied)

    # Fallback (or --all-runs): copy every *.html file preserving relative paths
    has_master = master_src.is_file()
    for src in sorted(batch_resolved.rglob("*.html")):
        if not src.is_file():
            continue
        rel = src.relative_to(batch_resolved)
        copy_html_file(src, dest_root / rel, batch_resolved, keep_paths)
        copied.add(src)
    return has_master, len(copied)


def write_index_html(
    output_dir: Path,
    entries: list[tuple[str, str, bool, int]],
) -> None:
    """Write a self-contained index.html linking to each exported batch."""
    cards: list[str] = []
    for display_name, folder_name, has_master, count in entries:
        inst_count = max(0, count - (1 if has_master else 0))
        if has_master:
            href = urllib.parse.quote(f"{folder_name}/master_report.html", safe="/")
            subtitle = f"{inst_count} instrument report{'s' if inst_count != 1 else ''}"
            cards.append(
                f'    <a class="card" href="{html.escape(href, quote=True)}">\n'
                f'      <div class="card-title">{html.escape(display_name)}</div>\n'
                f'      <div class="card-meta">{html.escape(subtitle)}</div>\n'
                f'    </a>'
            )
        else:
            cards.append(
                f'    <div class="card card-muted">\n'
                f'      <div class="card-title">{html.escape(display_name)}</div>\n'
                f'      <div class="card-meta">{count} HTML file(s) (no master_report.html)</div>\n'
                f'    </div>'
            )

    page = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>VST Delay Estimator — Exported Reports</title>
<style>
:root {{
  --bg: #0f1218;
  --surface: #171c25;
  --border: #283040;
  --text: #e6ebf5;
  --text-dim: #9aa6bc;
  --accent: #5aa9ff;
}}
* {{ box-sizing: border-box; }}
body {{
  margin: 0;
  padding: 32px 24px;
  background: var(--bg);
  color: var(--text);
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
  line-height: 1.5;
}}
.wrap {{ max-width: 880px; margin: 0 auto; }}
h1 {{ margin: 0 0 6px; font-size: 24px; font-weight: 700; }}
.sub {{ margin: 0 0 24px; color: var(--text-dim); font-size: 14px; }}
.grid {{
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(260px, 1fr));
  gap: 14px;
}}
.card {{
  display: block;
  padding: 16px 18px;
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 10px;
  text-decoration: none;
  color: inherit;
  transition: border-color 0.15s ease, transform 0.15s ease;
}}
.card:hover {{ border-color: var(--accent); transform: translateY(-1px); }}
.card-muted {{ opacity: 0.7; }}
.card-title {{ font-size: 16px; font-weight: 600; color: var(--accent); }}
.card-meta {{ margin-top: 4px; font-size: 13px; color: var(--text-dim); }}
</style>
</head>
<body>
<div class="wrap">
  <h1>VST Delay Estimator — Reports</h1>
  <p class="sub">{len(entries)} batch report{"s" if len(entries) != 1 else ""} exported (HTML only).</p>
  <div class="grid">
{chr(10).join(cards)}
  </div>
</div>
</body>
</html>
"""
    (output_dir / "index.html").write_text(page, encoding="utf-8")


def unique_folder_name(base: str, used: set[str]) -> str:
    candidate = base
    n = 2
    while candidate in used:
        candidate = f"{base}-{n}"
        n += 1
    used.add(candidate)
    return candidate


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Export only HTML reports from VST Delay Estimator batch directories."
    )
    parser.add_argument(
        "-o",
        "--output",
        required=True,
        type=Path,
        help="Output directory where HTML reports will be written.",
    )
    parser.add_argument(
        "inputs",
        nargs="+",
        type=Path,
        help="One or more batch directories to export.",
    )
    parser.add_argument(
        "--all-runs",
        action="store_true",
        help="Export all *.html files in each input directory instead of only reports linked from master_report.html.",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Remove the output directory before exporting.",
    )
    parser.add_argument(
        "--no-index",
        action="store_true",
        help="Do not generate a top-level index.html in the output directory.",
    )
    parser.add_argument(
        "--keep-paths",
        action="store_true",
        help="Copy HTML verbatim without stripping local parent directory paths.",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    output_dir = args.output.resolve()

    input_dirs: list[Path] = []
    for raw in args.inputs:
        p = raw.resolve()
        if not p.is_dir():
            print(f"Error: input directory does not exist: {raw}", file=sys.stderr)
            return 1
        if output_dir == p or output_dir.is_relative_to(p):
            print(
                f"Error: output directory ({output_dir}) must not be inside input directory ({p}).",
                file=sys.stderr,
            )
            return 1
        input_dirs.append(p)

    if args.clean and output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    used_names: set[str] = set()
    entries: list[tuple[str, str, bool, int]] = []
    total_files = 0

    for inp in input_dirs:
        folder_name = unique_folder_name(inp.name, used_names)
        dest_root = output_dir / folder_name
        has_master, count = export_batch(
            inp,
            dest_root,
            all_runs=args.all_runs,
            keep_paths=args.keep_paths,
        )
        entries.append((inp.name, folder_name, has_master, count))
        total_files += count
        print(f"[export] {inp.name} -> {dest_root} ({count} HTML file(s))")

    if not args.no_index:
        write_index_html(output_dir, entries)
        print(f"[export] Wrote index: {output_dir / 'index.html'}")

    print(f"[export] Done: {len(entries)} batch(es), {total_files} HTML file(s) exported.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
