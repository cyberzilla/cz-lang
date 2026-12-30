#!/usr/bin/env python3
"""Generate GitHub Wiki pages (Home, _Sidebar, _Footer, and articles) from docs/*.md."""

import argparse
import pathlib
import re
import sys

REPO_URL = "https://github.com/cyberzilla/cz-lang"
PAGES_URL = "https://cyberzilla.github.io/cz-lang/"

PAGE_MAP = [
    ("README.md", "Home", "Start Here", "Wiki Home"),
    ("GUIDE.md", "Getting-Started", "Start Here", "Getting Started"),
    ("LANGUAGE.md", "Language-Reference", "Language & Libraries", "Language Reference"),
    ("UI_AND_CZI.md", "Declarative-UI-and-CZI", "Language & Libraries", "Declarative UI (.czi)"),
    ("STDLIB.md", "Standard-Library", "Language & Libraries", "Standard Library (45)"),
    ("CLI_AND_TOOLING.md", "CLI-and-Tooling", "Language & Libraries", "CLI & Tooling"),
    ("ARCHITECTURE_AND_FFI.md", "Architecture-and-FFI", "Language & Libraries", "Architecture & FFI"),
    ("SPEC_v0.1.md", "Formal-Spec-v0.1", "Specifications & Archive", "Formal Spec v0.1"),
    ("RELEASE_PLAN_v1.0.md", "Release-Plan-v1.0", "Specifications & Archive", "Release Plan v1.0"),
]

SLUG_BY_FILE = {src: slug for src, slug, _, _ in PAGE_MAP}
LINK_RE = re.compile(r"\]\(([^)#\s]+)(#[^)\s]*)?\)")


def rewrite_links(text: str) -> str:
    def _sub(match: re.Match[str]) -> str:
        target = match.group(1)
        anchor = match.group(2) or ""
        if target.startswith(("http://", "https://", "mailto:", "#")):
            return match.group(0)
        name = pathlib.PurePosixPath(target).name
        if name in SLUG_BY_FILE:
            return f"]({SLUG_BY_FILE[name]}{anchor})"
        return match.group(0)

    return LINK_RE.sub(_sub, text)


def build_sidebar() -> str:
    lines: list[str] = []
    current_group = None
    for _, slug, group, title in PAGE_MAP:
        if group != current_group:
            if lines:
                lines.append("")
            lines.append(f"### {group}")
            current_group = group
        lines.append(f"- [{title}]({slug})")

    lines.extend([
        "",
        "### Project Links",
        f"- [GitHub Repository]({REPO_URL})",
        f"- [Releases (v7.4.0)]({REPO_URL}/releases/tag/v7.4.0)",
        f"- [Changelog]({REPO_URL}/blob/main/CHANGELOG.md)",
        f"- [VS Code Extension]({REPO_URL}/tree/main/editors/vscode)",
        f"- [Blueprint]({REPO_URL}/blob/main/rencana_blueprint_cz_lang.md)",
        f"- [Docs Website (Pages)]({PAGES_URL})",
        "",
    ])
    return "\n".join(lines)


def build_footer() -> str:
    return (
        "---\n"
        f"Synced from [`docs/`]({REPO_URL}/tree/main/docs) on `main` · "
        f"[MIT License]({REPO_URL}/blob/main/LICENSE) · Copyright (c) 2026 Abu Dzakiyyah\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--docs", default="docs", help="Source docs directory")
    parser.add_argument("--out", required=True, help="Output wiki repository directory")
    args = parser.parse_args()

    docs_dir = pathlib.Path(args.docs)
    out_dir = pathlib.Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    for src_name, slug, _, _ in PAGE_MAP:
        src_path = docs_dir / src_name
        if not src_path.is_file():
            print(f"error: missing source file {src_path}", file=sys.stderr)
            return 1
        content = src_path.read_text(encoding="utf-8")
        (out_dir / f"{slug}.md").write_text(rewrite_links(content), encoding="utf-8")

    (out_dir / "_Sidebar.md").write_text(build_sidebar(), encoding="utf-8")
    (out_dir / "_Footer.md").write_text(build_footer(), encoding="utf-8")
    print(f"generated {len(PAGE_MAP)} wiki pages + _Sidebar.md + _Footer.md into {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
