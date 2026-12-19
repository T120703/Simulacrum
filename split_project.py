#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
split_project.py — Orkestrator Edition (Nested Packs + Submodule-Aware)
------------------------------------------------------------------------
Membaca langsung dari folder project dan memecahnya ke dalam subfolder packs/:

  packs/
    ├── pack_structure.md
    ├── pack_root.md                      (root + config + apps/** + modules/**/docs/**)
    └── modules/
        ├── <module>.md                   (modul tunggal)
        └── <umbrella>/
            ├── <umbrella>.md             (payung CMake & facade)
            ├── primitives/
            │   └── <submodule>.md         (implementasi submodule dasar)
            └── orchestration/
                └── <submodule>.md         (implementasi submodule orkestrasi)

Cara pakai:
  python3 split_project.py ./my-project --mode analyze
  python3 split_project.py ./my-project --mode split   --out ./packs
  python3 split_project.py ./my-project --mode index   --out ./packs
  python3 split_project.py ./my-project --mode split   --out ./packs --no-stats
  python3 split_project.py ./my-project --mode split   --out ./packs --no-submodules
  python3 split_project.py ./my-project --mode split   --out ./packs --flat
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field
from pathlib import Path


# =============================================================================
# KONSTANTA
# =============================================================================
PACK_ROOT_NAME = "pack_root.md"
PACK_INDEX_NAME = "pack_structure.md"

# Direktori yang diabaikan
IGNORE_DIRS = {
    ".git", ".kilo", ".svn", ".hg",
    "node_modules", "__pycache__", ".mypy_cache", ".pytest_cache",
    "build", "dist", "out", "target",
    "third-party", "third_party", "vendor",
    ".venv", "venv", "env",
    ".idea", ".vscode", ".vs",
    "data", "logs", "model", "models",
    ".cache", ".tmp", "tmp", ".agents", ".codex",
    "packs", "output", "restored", "tts_cache",
    "vits-piper-id_ID-news_tts-medium",
}

# Nama subfolder standar di dalam sebuah modul (BUKAN submodule)
NON_SUBMODULE_DIRS = {
    "include", "src", "tests", "test", "examples", "example",
    "docs", "doc", "cmake", "scripts", "assets", "resources",
    "fixtures", "data",
}

# Ekstensi file yang dianggap teks (whitelist)
TEXT_EXTENSIONS = {
    # Programming
    ".py", ".js", ".ts", ".jsx", ".tsx", ".vue", ".svelte",
    ".cpp", ".c", ".cc", ".cxx", ".h", ".hpp", ".hxx",
    ".java", ".kt", ".kts", ".scala", ".go", ".rs",
    ".cs", ".vb", ".fs", ".fsx",
    ".rb", ".php", ".pl", ".pm", ".lua", ".r",
    ".swift", ".m", ".mm",
    ".dart", ".elm", ".clj", ".cljs", ".erl", ".ex", ".exs",
    ".hs", ".ml", ".mli", ".nim", ".zig", ".v",
    # Web
    ".html", ".htm", ".css", ".scss", ".sass", ".less",
    # Config & Data
    ".json", ".yaml", ".yml", ".toml", ".ini", ".cfg", ".conf",
    ".xml", ".properties", ".env",
    # Build & CI
    ".cmake", ".gradle", ".sbt",
    ".dockerfile", ".dockerignore",
    ".gitignore", ".gitattributes", ".editorconfig", ".gitmodules",
    ".gitkeep", ".clang-format", ".clang-tidy",
    # Docs & Text
    ".md", ".markdown", ".txt", ".rst", ".adoc",
    ".tex", ".bib", ".org",
    # Script
    ".sh", ".bash", ".zsh", ".fish", ".bat", ".cmd", ".ps1",
    # SQL
    ".sql",
    # Misc
    ".proto", ".graphql", ".gql", ".tf", ".hcl",
}

# Nama file khusus yang dianggap teks (tanpa ekstensi)
TEXT_FILENAMES = {
    "CMakeLists.txt", "Makefile", "Dockerfile", "GNUmakefile",
    "LICENSE", "LICENSE.md", "README", "CHANGELOG", "AUTHORS",
    "CODEOWNERS", "CONTRIBUTING", "NOTICE", "PATENTS",
}

# Batas ukuran file (skip jika lebih besar)
MAX_FILE_SIZE = 2 * 1024 * 1024  # 2 MB


# =============================================================================
# STRUKTUR DATA
# =============================================================================
@dataclass
class FileEntry:
    path: str
    content: str
    # "root" | "modules/<name>" | legacy or nested submodule category
    category: str = "root"
    module_name: str = ""


@dataclass
class ScanReport:
    total_files: int = 0
    total_bytes: int = 0
    total_chars: int = 0
    by_category: dict = field(default_factory=dict)
    submodules: set[tuple[str, ...]] = field(default_factory=set)
    skipped_binary: int = 0
    skipped_too_large: int = 0
    skipped_ignored_dir: int = 0
    skipped_no_extension: int = 0
    errors: list = field(default_factory=list)


# =============================================================================
# SCANNER
# =============================================================================
def should_ignore_dir(dir_name: str) -> bool:
    """Cek apakah direktori harus diabaikan."""
    return dir_name in IGNORE_DIRS or dir_name.startswith("build-")


def has_text_extension(path: Path) -> bool:
    """Cek apakah file memiliki ekstensi/nama yang dikenal sebagai teks."""
    if path.name in TEXT_FILENAMES:
        return True
    ext = path.suffix.lower()
    return ext in TEXT_EXTENSIONS


def looks_binary_file(file_path: Path, sample_size: int = 4096) -> bool:
    """Deteksi cepat apakah file biner dengan membaca byte pertama."""
    try:
        with open(file_path, "rb") as f:
            sample = f.read(sample_size)
        if not sample:
            return False
        if b"\x00" in sample:
            return True
        non_print = sum(1 for b in sample
                        if b not in (0x0A, 0x0D, 0x09) and (b < 0x20 or b == 0x7F))
        return (non_print / len(sample)) > 0.3
    except Exception:
        return True


def detect_submodules(project_dir: Path) -> set[tuple[str, ...]]:
    """Detect legacy direct and nested module submodule layouts."""
    submodules: set[tuple[str, ...]] = set()
    modules_dir = project_dir / "modules"
    if not modules_dir.is_dir():
        return submodules

    def is_submodule(directory: Path) -> bool:
        return ((directory / "CMakeLists.txt").is_file() or
                (directory / "include").is_dir() or
                (directory / "src").is_dir())

    for mod_dir in modules_dir.iterdir():
        if not mod_dir.is_dir() or should_ignore_dir(mod_dir.name):
            continue

        # Older modules placed submodules directly under modules/<module>/.
        for sub_dir in mod_dir.iterdir():
            if not sub_dir.is_dir() or should_ignore_dir(sub_dir.name):
                continue
            if sub_dir.name in NON_SUBMODULE_DIRS:
                continue
            if sub_dir.name != "submodules" and is_submodule(sub_dir):
                submodules.add((mod_dir.name, sub_dir.name))

        # Current layout: modules/<module>/submodules/<layer>/<submodule>/.
        submodules_dir = mod_dir / "submodules"
        if not submodules_dir.is_dir():
            continue
        for layer_dir in submodules_dir.iterdir():
            if not layer_dir.is_dir() or should_ignore_dir(layer_dir.name):
                continue
            if is_submodule(layer_dir):
                submodules.add((mod_dir.name, layer_dir.name))
            for sub_dir in layer_dir.iterdir():
                if (sub_dir.is_dir() and not should_ignore_dir(sub_dir.name)
                        and is_submodule(sub_dir)):
                    submodules.add((mod_dir.name, layer_dir.name, sub_dir.name))
    return submodules


def classify_path(path: str,
                  submodules: set[tuple[str, ...]] | None = None
                  ) -> tuple[str, str]:
    """Klasifikasi path ke kategori pack."""
    parts = Path(path).parts
    if not parts:
        return "root", ""

    head = parts[0]

    # apps/** → selalu masuk root (orkestrator)
    if head == "apps":
        return "root", ""

    # modules/<name>/...
    if head == "modules" and len(parts) >= 2:
        module_name = parts[1]

        # Module and nested-submodule documentation belongs in the root pack.
        if len(parts) >= 3 and "docs" in parts[2:]:
            return "root", ""

        # Match both (module, submodule) and (module, layer, submodule).
        for submodule in submodules or ():
            if len(submodule) == 2:
                prefix = ("modules", *submodule)
            else:
                prefix = ("modules", submodule[0], "submodules", *submodule[1:])
            if parts[:len(prefix)] == prefix:
                category = "/".join(("modules", *submodule))
                return category, "/".join(submodule)

        # modules/<name>/<lainnya> → modules/<name>
        return f"modules/{module_name}", module_name

    # config/** → root
    if head == "config":
        return "root", ""

    # Default: root
    return "root", ""


def scan_directory(project_dir: Path,
                   split_submodules: bool = True
                   ) -> tuple[list[FileEntry], ScanReport]:
    """Scan seluruh file teks di direktori project."""
    entries: list[FileEntry] = []
    report = ScanReport()

    if not project_dir.is_dir():
        raise ValueError(f"Bukan direktori: {project_dir}")

    project_dir = project_dir.resolve()
    submodules = detect_submodules(project_dir) if split_submodules else set()
    report.submodules = submodules

    for file_path in sorted(project_dir.rglob("*")):
        if file_path.is_dir():
            continue

        rel_parts = file_path.relative_to(project_dir).parts

        # Ignore git metadata even inside nested submodules.
        if ".git" in rel_parts[:-1]:
            report.skipped_ignored_dir += 1
            continue

        # Cek apakah ada di direktori yang diabaikan
        if any(should_ignore_dir(p) for p in rel_parts[:-1]):
            report.skipped_ignored_dir += 1
            continue

        # Skip file di direktori output (hindari scan pack yang sudah dibuat)
        if rel_parts[0] in ("packs", "output", "restored"):
            report.skipped_ignored_dir += 1
            continue

        # Cek ekstensi/nama file
        if not has_text_extension(file_path):
            report.skipped_no_extension += 1
            continue

        # Cek ukuran
        try:
            file_size = file_path.stat().st_size
        except Exception as err:
            report.errors.append(f"{file_path}: {err}")
            continue

        if file_size > MAX_FILE_SIZE:
            report.skipped_too_large += 1
            continue

        # Cek binary
        if looks_binary_file(file_path):
            report.skipped_binary += 1
            continue

        # Baca konten
        try:
            content = file_path.read_text(encoding="utf-8", errors="ignore")
        except Exception as err:
            report.errors.append(f"{file_path}: {err}")
            continue

        rel_path = file_path.relative_to(project_dir).as_posix()
        cat, mod = classify_path(rel_path, submodules)

        entries.append(FileEntry(
            path=rel_path,
            content=content,
            category=cat,
            module_name=mod,
        ))

        report.total_files += 1
        report.total_bytes += len(content.encode("utf-8"))
        report.total_chars += len(content)

    return entries, report


# =============================================================================
# UTILITAS
# =============================================================================
def pack_relpath_for(category: str,
                     umbrellas: set[str] | None = None,
                     flat: bool = False) -> Path:
    """Path relatif file pack tujuan di dalam folder output."""
    if category == "root":
        return Path(PACK_ROOT_NAME)

    if flat:
        return Path("pack_" + category.replace("/", "_") + ".md")

    parts = Path(category).parts
    if len(parts) == 2 and parts[0] == "modules":
        mod = parts[1]
        if umbrellas and mod in umbrellas:
            return Path("modules") / mod / f"{mod}.md"
        return Path("modules") / f"{mod}.md"
    if len(parts) >= 3 and parts[0] == "modules":
        return Path(*parts[:-1]) / f"{parts[-1]}.md"

    return Path(category + ".md")


def est_tokens(n_chars: int) -> int:
    """Estimasi token kasar (1 token ≈ 4 karakter untuk kode)."""
    return n_chars // 4


def human_size(n: int) -> str:
    if n < 1024:
        return f"{n}B"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f}KB"
    return f"{n / 1024 / 1024:.2f}MB"


# =============================================================================
# MODE: ANALYZE
# =============================================================================
def analyze(entries: list[FileEntry],
            submodules: set[tuple[str, ...]] | None = None) -> ScanReport:
    rep = ScanReport()
    rep.submodules = submodules or set()
    for e in entries:
        rep.total_files += 1
        rep.total_bytes += len(e.content.encode("utf-8"))
        rep.total_chars += len(e.content)
        rep.by_category.setdefault(e.category, {"count": 0, "bytes": 0})
        rep.by_category[e.category]["count"] += 1
        rep.by_category[e.category]["bytes"] += len(e.content.encode("utf-8"))
    return rep


def print_report(rep: ScanReport, flat: bool = False) -> None:
    umbrellas = {submodule[0] for submodule in rep.submodules}
    print("=" * 70)
    print("  LAPORAN ANALISIS PROJECT (ORCHESTRATOR EDITION)")
    print("=" * 70)
    print(f"  Total file     : {rep.total_files}")
    print(f"  Total ukuran   : {rep.total_bytes:,} byte ({rep.total_bytes/1024:.1f} KB)")
    print(f"  Total karakter : {rep.total_chars:,}")
    est_tok = rep.total_chars // 4
    print(f"  Estimasi token : ~{est_tok:,} (1 token ≈ 4 char)")
    if rep.submodules:
        subs_fmt = ", ".join("/".join(submodule) for submodule in sorted(rep.submodules))
        print(f"  Submodule      : {subs_fmt}")
    print("-" * 70)
    print("  File yang dilewati:")
    print(f"    Binary         : {rep.skipped_binary}")
    print(f"    Terlalu besar  : {rep.skipped_too_large}")
    print(f"    Direktori ignor: {rep.skipped_ignored_dir}")
    print(f"    Tanpa ekstensi : {rep.skipped_no_extension}")
    print("-" * 70)
    print("  Rincian per pack:")
    for cat in sorted(rep.by_category.keys()):
        info = rep.by_category[cat]
        label = pack_relpath_for(cat, umbrellas, flat).as_posix()
        print(f"    {label:<46} {info['count']:>4} file  {info['bytes']:>10,} byte")
    print("=" * 70)


# =============================================================================
# MODE: SPLIT (buat pack terpisah per kategori)
# =============================================================================
def describe_pack_contents(category: str,
                           entries: list[FileEntry],
                           submodules: set[tuple[str, ...]],
                           flat: bool = False) -> str:
    """Deskripsi isi pack untuk header."""
    umbrellas = {submodule[0] for submodule in submodules}

    if category == "root":
        apps_count = sum(1 for e in entries if e.path.startswith("apps/"))
        docs_count = sum(1 for e in entries if e.path.startswith("modules/"))
        config_count = sum(1 for e in entries if e.path.startswith("config/"))
        root_files_count = len(entries) - apps_count - docs_count - config_count

        mod_hint = "pack_modules_<name>.md" if flat else "modules/<name>.md"
        lines = [
            "Pack ini adalah **otak orkestrator** + **manual book** seluruh modul.",
            "",
            f"- **File root** (CMakeLists, LICENSE, .gitmodules, scripts): {root_files_count} file",
            f"- **config/** (JSON konfigurasi): {config_count} file",
            f"- **apps/** (aplikasi aktif): {apps_count} file",
            f"- **modules/**/docs/** (panduan penggunaan tiap modul/submodule): {docs_count} file",
            "",
            "**Cara pakai AI:** Baca pack ini DULU untuk memahami cara aplikasi aktif memanggil modul.",
            f"Buka pack `{mod_hint}` hanya jika perlu ubah implementasi internal.",
        ]
        return "\n".join(lines)

    category_parts = Path(category).parts
    module_name = category_parts[1] if len(category_parts) > 1 else category
    is_umbrella_pack = len(category_parts) == 2 and module_name in umbrellas
    if is_umbrella_pack:
        umbrella_submodules = sorted(
            "/".join(submodule[1:])
            for submodule in submodules
            if submodule[0] == module_name
        )
        sub_packs = ", ".join(
            f"`{pack_relpath_for(f'modules/{module_name}/{submodule}', umbrellas, flat).as_posix()}`"
            for submodule in umbrella_submodules
        )
        return (
            f"Pack ini berisi **payung CMake & facade publik modul `{module_name}`**.\n\n"
            f"- `include/{module_name}/` — header facade gabungan\n"
            f"- `tests/` — smoke test facade\n"
            f"- `CMakeLists.txt` — build config payung\n"
            f"- Submodule terpisah: {sub_packs}\n\n"
            f"**PENTING:** Panduan penggunaan ada di `pack_root.md`."
        )

    module_rel = "/".join(category_parts[1:]) if len(category_parts) > 1 else category
    leaf_name = Path(module_rel).name

    return (
        f"Pack ini berisi **implementasi internal modul `{module_rel}`**.\n\n"
        f"- `include/{leaf_name}/` — header publik\n"
        f"- `src/` — implementasi\n"
        f"- `tests/` — unit test\n"
        f"- `examples/` — contoh penggunaan (jika ada)\n"
        f"- `CMakeLists.txt` — build config\n\n"
        f"**PENTING:** Panduan penggunaan lengkap sudah ada di `pack_root.md` "
        f"(bagian `modules/{module_rel}/docs/`). Buka pack ini hanya jika perlu "
        f"modifikasi implementasi internal."
    )


def build_tree(paths: list[str], root_label: str) -> str:
    """Buat tree ASCII sederhana dari daftar path."""
    tree: dict = {}
    for p in paths:
        parts = Path(p).parts
        node = tree
        for part in parts:
            node = node.setdefault(part, {})
    lines = [root_label + "/"]

    def walk(node: dict, indent: str) -> None:
        for name in sorted(node.keys()):
            children = node[name]
            if children:
                lines.append(f"{indent}{name}/")
                walk(children, indent + "   ")
            else:
                lines.append(f"{indent}{name}")

    walk(tree, "   ")
    return "\n".join(lines)


def render_pack(title: str,
                source: str,
                category: str,
                entries: list[FileEntry],
                submodules: set[tuple[str, ...]],
                flat: bool = False) -> str:
    """Render satu pack markdown dari kumpulan FileEntry."""
    total_bytes = sum(len(e.content.encode("utf-8")) for e in entries)
    total_chars = sum(len(e.content) for e in entries)
    paths = [e.path for e in entries]
    tree = build_tree(paths, title.split()[0].lower().replace("/", "_"))

    lines: list[str] = []
    lines.append(f"# {title}")
    lines.append("")
    lines.append("> Auto-generated by split_project.py (Orchestrator Edition)")
    lines.append(f"> Sumber: {source}")
    lines.append(f"> File count: {len(entries)} | Size: {total_bytes / 1024:.1f} KB | Est. tokens: ~{total_chars // 4:,}")
    lines.append("")
    lines.append("## Isi Pack Ini")
    lines.append("")
    lines.append(describe_pack_contents(category, entries, submodules, flat))
    lines.append("")
    lines.append("## Directory Structure")
    lines.append("")
    lines.append("```")
    lines.append(tree)
    lines.append("```")
    lines.append("")
    lines.append("## Files")
    lines.append("")

    for e in entries:
        lines.append(f"## File: {e.path}")
        lines.append("```")
        lines.append(e.content)
        lines.append("```")
        lines.append("")

    return "\n".join(lines)


def split(entries: list[FileEntry],
          out_dir: Path,
          source_name: str,
          submodules: set[tuple[str, ...]] | None = None,
          flat: bool = False) -> ScanReport:
    """Pecah entries menjadi beberapa pack file (dengan subfolder di out_dir)."""
    rep = ScanReport()
    subs = submodules or set()
    rep.submodules = subs
    out_dir.mkdir(parents=True, exist_ok=True)

    umbrellas = {submodule[0] for submodule in subs}

    groups: dict[str, list[FileEntry]] = {}
    for e in entries:
        groups.setdefault(e.category, []).append(e)

    for group_name, items in sorted(groups.items()):
        rel_out = pack_relpath_for(group_name, umbrellas, flat)
        if group_name == "root":
            title = "Root + Agent-App + Module Docs (Orkestrator)"
        else:
            category_parts = Path(group_name).parts
            module_name = category_parts[1] if len(category_parts) > 1 else group_name
            module_rel = "/".join(category_parts[1:]) if len(category_parts) > 1 else group_name
            if len(category_parts) == 2 and module_name in umbrellas:
                title = f"Module Facade: {module_name} (Payung & Header Gabungan)"
            else:
                title = f"Module: {module_rel} (Implementasi Internal)"

        content = render_pack(title, source_name, group_name, items, subs, flat)
        target = out_dir / rel_out
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8")

        rep.total_files += 1
        rep.total_bytes += len(content.encode("utf-8"))
        rep.by_category[group_name] = {
            "count": len(items),
            "bytes": len(content.encode("utf-8")),
        }

    return rep


# =============================================================================
# MODE: INDEX — pack berisi STRUKTUR FOLDER SAJA (tanpa isi file)
# =============================================================================
class TreeNode:
    __slots__ = ("dirs", "files")

    def __init__(self) -> None:
        self.dirs: dict[str, TreeNode] = {}
        self.files: list[tuple[str, int, int]] = []


def render_node(node: TreeNode, prefix: str, show_stats: bool
                ) -> tuple[list[str], int, int]:
    """Render tree ASCII; return (baris, total_bytes, total_token)."""
    items: list[tuple[str, object]] = [("dir", n) for n in sorted(node.dirs)]
    items += [("file", f) for f in sorted(node.files, key=lambda x: x[0])]

    lines: list[str] = []
    size_sum = 0
    tok_sum = 0

    for i, (kind, payload) in enumerate(items):
        last = (i == len(items) - 1)
        connector = "└── " if last else "├── "
        extension = "    " if last else "│   "

        if kind == "dir":
            name = payload
            sub_lines, cs, ct = render_node(node.dirs[name], prefix + extension, show_stats)
            size_sum += cs
            tok_sum += ct
            label = f"{prefix}{connector}{name}/"
            if show_stats:
                label += f"  ({cs / 1024:.1f}KB ~{ct:,}tok)"
            lines.append(label)
            lines.extend(sub_lines)
        else:
            name, size, tok = payload
            size_sum += size
            tok_sum += tok
            label = f"{prefix}{connector}{name}"
            if show_stats:
                label += f" ({human_size(size)} ~{tok:,}tok)"
            lines.append(label)

    return lines, size_sum, tok_sum


def render_index(entries: list[FileEntry],
                 source_name: str,
                 show_stats: bool = True,
                 submodules: set[tuple[str, ...]] | None = None,
                 flat: bool = False) -> str:
    """Render pack_structure.md: peta folder + tabel pack + aturan pakai."""
    subs = submodules or set()
    umbrellas = {submodule[0] for submodule in subs}

    # 1. Bangun pohon dari path asli
    root = TreeNode()
    for e in entries:
        parts = Path(e.path).parts
        if not parts:
            continue
        node = root
        for p in parts[:-1]:
            node = node.dirs.setdefault(p, TreeNode())
        node.files.append((
            parts[-1],
            len(e.content.encode("utf-8")),
            est_tokens(len(e.content)),
        ))

    tree_lines, total_bytes, total_tokens = render_node(root, "", show_stats)

    # 2. Peta pack: kategori -> path file pack tujuan
    groups: dict[str, dict] = {}
    for e in entries:
        pname = pack_relpath_for(e.category, umbrellas, flat).as_posix()
        g = groups.setdefault(pname, {"count": 0, "bytes": 0, "tokens": 0, "cats": set()})
        g["count"] += 1
        g["bytes"] += len(e.content.encode("utf-8"))
        g["tokens"] += est_tokens(len(e.content))
        g["cats"].add(e.category)

    map_rows: list[str] = []
    map_rows.append("| Pack | Cakupan | File | Ukuran | Est. Token |")
    map_rows.append("|------|---------|-----:|-------:|-----------:|")
    for pname in sorted(groups, key=lambda p: (p != PACK_ROOT_NAME, p)):
        g = groups[pname]
        if pname == PACK_ROOT_NAME:
            scope = "root + config + apps/** + modules/**/docs"
        else:
            cats_list = list(g["cats"])
            category_parts = Path(cats_list[0]).parts if cats_list else ()
            module_name = category_parts[1] if len(category_parts) > 1 else "?"
            if len(category_parts) == 2 and module_name in umbrellas:
                scope = f"modules/{module_name}/* (payung & facade, tanpa submodule/docs)"
            else:
                module_rel = "/".join(category_parts[1:]) if len(category_parts) > 1 else module_name
                scope = f"modules/{module_rel}/** (tanpa docs/)"
        map_rows.append(
            f"| `{pname}` | {scope} | {g['count']} | "
            f"{g['bytes'] / 1024:.1f}KB | ~{g['tokens']:,} |"
        )

    index_self_tokens = est_tokens(sum(len(l) for l in tree_lines) + 1500)
    mod_pack_example = (
        "pack_modules_<name>.md"
        if flat
        else "modules/<name>.md (atau modules/<umbrella>/<layer>/<submodule>.md)"
    )

    # 3. Bangun output
    lines: list[str] = []
    lines.append("# Repository Map — Orchestrator Edition")
    lines.append("")
    lines.append("> Auto-generated by split_project.py (mode: index)")
    lines.append(f"> Sumber: {source_name}")
    lines.append("> Pack ini HANYA berisi struktur folder, BUKAN isi file.")
    lines.append("")
    lines.append("## Ringkasan")
    lines.append("")
    lines.append(f"- Total file teks : {len(entries)}")
    lines.append(f"- Total ukuran    : {total_bytes:,} byte ({total_bytes / 1024:.1f} KB)")
    lines.append(f"- Estimasi isi    : ~{total_tokens:,} token (jika semua pack dimuat)")
    lines.append(f"- Biaya pack ini  : ~{index_self_tokens:,} token (selalu aman dimuat)")
    lines.append("")
    lines.append("## Peta Pack (muat sesuai kebutuhan)")
    lines.append("")
    lines.extend(map_rows)
    lines.append("")
    lines.append("## Alur Baca yang Disarankan")
    lines.append("")
    lines.append("```")
    lines.append(f"1. SELALU muat pack_structure.md (peta ini) — ~{index_self_tokens:,} token")
    lines.append("2. Muat pack_root.md untuk memahami:")
    lines.append("   - Integrasi aplikasi dan modul aktif")
    lines.append("   - Panduan penggunaan tiap modul (dari docs/)")
    lines.append("   - Konfigurasi JSON (config/*.json)")
    lines.append(f"3. Muat {mod_pack_example} HANYA JIKA:")
    lines.append("   - Perlu ubah implementasi internal modul/submodule tersebut")
    lines.append("   - Perlu debug bug di level modul")
    lines.append("   - Perlu lihat test suite modul")
    lines.append("```")
    lines.append("")
    lines.append("## Aturan Pakai untuk AI")
    lines.append("")
    lines.append("1. **Pack ini** adalah satu-satunya konteks yang selalu tersedia.")
    lines.append("2. **Jangan mengarang** isi file. Jika butuh implementasi, minta pack yang")
    lines.append("   tepat dari tabel di atas berdasarkan path yang terlihat di pohon.")
    lines.append("3. **Prioritas muat:**")
    lines.append('   - Untuk pertanyaan "bagaimana cara pakai modul X?" → `pack_root.md`')
    lines.append("     (karena docs/ sudah ada di sana).")
    lines.append(f'   - Untuk pertanyaan "bagaimana implementasi internal X?" → `{mod_pack_example}`.')
    lines.append("4. **Dilarang** memuat seluruh pack sekaligus — token akan membengkak.")
    lines.append("")
    lines.append("## Directory Structure")
    lines.append("")
    lines.append("```text")
    lines.extend(tree_lines)
    lines.append("```")
    lines.append("")

    return "\n".join(lines)


def write_index(entries: list[FileEntry],
                out_dir: Path,
                source_name: str,
                show_stats: bool = True,
                submodules: set[tuple[str, ...]] | None = None,
                flat: bool = False) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / PACK_INDEX_NAME
    content = render_index(entries, source_name, show_stats, submodules, flat)
    target.write_text(content, encoding="utf-8")
    return target


# =============================================================================
# MAIN
# =============================================================================
def main() -> int:
    ap = argparse.ArgumentParser(
        description="Scan folder project dan pecah menjadi pack terpisah ke subfolder packs/",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("project_dir", type=Path, help="Path ke direktori project")
    ap.add_argument("--mode", choices=("analyze", "split", "index"),
                    default="analyze",
                    help="Mode operasi (default: analyze)")
    ap.add_argument("--out", type=Path, default=Path("./packs"),
                    help="Direktori output (untuk split/index)")
    ap.add_argument("--no-stats", action="store_true",
                    help="Sembunyikan ukuran/token per baris di pack struktur")
    ap.add_argument("--no-submodules", action="store_true",
                    help="Jangan pecah submodule di dalam modules/<umbrella>/ menjadi pack terpisah")
    ap.add_argument("--flat", action="store_true",
                    help="Simpan semua pack datar di dalam --out tanpa subfolder")
    args = ap.parse_args()

    if not args.project_dir.is_dir():
        print(f"[!] Direktori tidak ditemukan: {args.project_dir}", file=sys.stderr)
        return 1

    print(f"[*] Scanning: {args.project_dir}")
    entries, scan_report = scan_directory(
        args.project_dir,
        split_submodules=not args.no_submodules,
    )
    print(f"[*] Ditemukan {len(entries)} file teks")
    if scan_report.submodules:
        print(f"    Submodule terdeteksi : {len(scan_report.submodules)}")
    print(f"    Skip binary          : {scan_report.skipped_binary}")
    print(f"    Skip terlalu besar   : {scan_report.skipped_too_large}")
    print(f"    Skip direktori ignor : {scan_report.skipped_ignored_dir}")
    print(f"    Skip tanpa ekstensi  : {scan_report.skipped_no_extension}")

    if scan_report.errors:
        print(f"[!] {len(scan_report.errors)} error:")
        for e in scan_report.errors[:5]:
            print(f"    - {e}")

    if args.mode == "analyze":
        rep = analyze(entries, scan_report.submodules)
        print_report(rep, flat=args.flat)
        return 0

    if args.mode == "split":
        print(f"[*] Mode split -> {args.out}")
        rep = split(
            entries, args.out, args.project_dir.name,
            submodules=scan_report.submodules,
            flat=args.flat,
        )
        umbrellas = {submodule[0] for submodule in scan_report.submodules}
        print(f"[✓] {rep.total_files} pack dibuat:")
        for cat, info in sorted(rep.by_category.items()):
            label = pack_relpath_for(cat, umbrellas, args.flat).as_posix()
            print(f"    {label:<46} {info['count']:>3} file  {info['bytes']:>8,} byte")
        idx = write_index(
            entries, args.out, args.project_dir.name,
            show_stats=not args.no_stats,
            submodules=scan_report.submodules,
            flat=args.flat,
        )
        idx_size = idx.stat().st_size
        print(f"[✓] Peta struktur: {idx} ({idx_size:,} byte, ~{idx_size // 4:,} token)")
        return 0

    if args.mode == "index":
        target = write_index(
            entries, args.out, args.project_dir.name,
            show_stats=not args.no_stats,
            submodules=scan_report.submodules,
            flat=args.flat,
        )
        size = target.stat().st_size
        print(f"[✓] Pack struktur: {target} ({size:,} byte, ~{size // 4:,} token)")
        return 0

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
