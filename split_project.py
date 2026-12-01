#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
split_project.py — Orkestrator Edition
--------------------------------------
Membaca langsung dari folder project dan memecahnya menjadi pack terpisah:

  Pack ROOT (pack_root.md) berisi:
    - File root (CMakeLists, LICENSE, .gitmodules, scripts)
    - config/*.json
    - apps/agent-app/** (SELURUHNYA — orkestrator utama)
    - modules/*/docs/** (HANYA docs — panduan penggunaan tiap modul)

  Pack MODULES (pack_modules_<name>.md) berisi:
    - include/, src/, tests/, examples/, CMakeLists.txt
    - TIDAK termasuk docs/ (sudah ada di pack_root)

Tujuan:
  - Agent-app cukup baca pack_root untuk memahami cara orkestrasi modul
  - Pack modules hanya dibuka saat perlu ubah implementasi internal modul
  - Token tidak membengkak karena docs tidak diduplikasi

Cara pakai:
  python3 split_project.py ./my-project --mode analyze
  python3 split_project.py ./my-project --mode split   --out ./packs
  python3 split_project.py ./my-project --mode index   --out ./packs
  python3 split_project.py ./my-project --mode split   --out ./packs --no-stats
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable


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
    "third-party", "third_party", "vendor", "legacy",
    ".venv", "venv", "env",
    ".idea", ".vscode", ".vs",
    "data", "logs", "model", "models",
    ".cache", ".tmp", "tmp",
    "packs", "output", "restored",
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
    "CMakeLists.txt", "Makefile", "Dockerfile",
    "LICENSE", "README", "CHANGELOG", "AUTHORS",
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
    # root | modules/<name>
    # "root" berisi: file root + config + apps/** + modules/*/docs/**
    # "modules/<name>" berisi: modules/<name>/** KECUALI docs/
    category: str = "root"
    module_name: str = ""


@dataclass
class ScanReport:
    total_files: int = 0
    total_bytes: int = 0
    total_chars: int = 0
    by_category: dict = field(default_factory=dict)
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
    return dir_name in IGNORE_DIRS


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


def classify_path(path: str) -> tuple[str, str]:
    """Klasifikasi path ke kategori pack.

    Aturan:
      - apps/**                     → root (orkestrator utama)
      - modules/<name>/docs/**      → root (panduan penggunaan, tidak diduplikasi)
      - modules/<name>/<lainnya>    → modules/<name> (implementasi internal)
      - config/**                   → root
      - file root lain              → root
    """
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
        # modules/<name>/docs/** → root (panduan penggunaan)
        if len(parts) >= 3 and parts[2] == "docs":
            return "root", ""
        # modules/<name>/<lainnya> → modules/<name> (implementasi)
        return f"modules/{module_name}", module_name

    # config/** → root
    if head == "config":
        return "root", ""

    # Default: root
    return "root", ""


def scan_directory(project_dir: Path) -> tuple[list[FileEntry], ScanReport]:
    """Scan seluruh file teks di direktori project."""
    entries: list[FileEntry] = []
    report = ScanReport()

    if not project_dir.is_dir():
        raise ValueError(f"Bukan direktori: {project_dir}")

    project_dir = project_dir.resolve()

    for file_path in project_dir.rglob("*"):
        if file_path.is_dir():
            continue

        rel_parts = file_path.relative_to(project_dir).parts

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

        rel_path = str(file_path.relative_to(project_dir))
        cat, mod = classify_path(rel_path)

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
def pack_name_for(category: str) -> str:
    """Nama pack tujuan untuk sebuah kategori."""
    if category == "root":
        return PACK_ROOT_NAME
    return "pack_" + category.replace("/", "_") + ".md"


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
def analyze(entries: list[FileEntry]) -> ScanReport:
    rep = ScanReport()
    for e in entries:
        rep.total_files += 1
        rep.total_bytes += len(e.content.encode("utf-8"))
        rep.total_chars += len(e.content)
        rep.by_category.setdefault(e.category, {"count": 0, "bytes": 0})
        rep.by_category[e.category]["count"] += 1
        rep.by_category[e.category]["bytes"] += len(e.content.encode("utf-8"))
    return rep


def print_report(rep: ScanReport) -> None:
    print("=" * 70)
    print("  LAPORAN ANALISIS PROJECT (ORCHESTRATOR EDITION)")
    print("=" * 70)
    print(f"  Total file     : {rep.total_files}")
    print(f"  Total ukuran   : {rep.total_bytes:,} byte ({rep.total_bytes/1024:.1f} KB)")
    print(f"  Total karakter : {rep.total_chars:,}")
    est_tok = rep.total_chars // 4
    print(f"  Estimasi token : ~{est_tok:,} (1 token ≈ 4 char)")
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
        label = "pack_root.md" if cat == "root" else f"pack_{cat.replace('/', '_')}.md"
        print(f"    {label:<36} {info['count']:>4} file  {info['bytes']:>10,} byte")
    print("=" * 70)
    print("\n  CATATAN DESAIN:")
    print("    pack_root.md berisi:")
    print("      - File root (CMakeLists, LICENSE, .gitmodules, scripts)")
    print("      - config/*.json")
    print("      - apps/agent-app/** (SELURUHNYA — orkestrator utama)")
    print("      - modules/*/docs/** (HANYA docs — panduan penggunaan)")
    print("    pack_modules_<name>.md berisi:")
    print("      - include/, src/, tests/, examples/, CMakeLists.txt")
    print("      - TIDAK termasuk docs/ (sudah ada di pack_root)")
    print("=" * 70)


# =============================================================================
# MODE: SPLIT (buat pack terpisah per kategori)
# =============================================================================
def describe_pack_contents(category: str, entries: list[FileEntry]) -> str:
    """Deskripsi isi pack untuk header."""
    if category == "root":
        apps_count = sum(1 for e in entries if e.path.startswith("apps/"))
        docs_count = sum(1 for e in entries
                         if e.path.startswith("modules/") and "/docs/" in e.path)
        config_count = sum(1 for e in entries if e.path.startswith("config/"))
        root_files_count = len(entries) - apps_count - docs_count - config_count

        lines = [
            "Pack ini adalah **otak orkestrator** + **manual book** seluruh modul.",
            "",
            f"- **File root** (CMakeLists, LICENSE, .gitmodules, scripts): {root_files_count} file",
            f"- **config/** (JSON konfigurasi): {config_count} file",
            f"- **apps/agent-app/** (orkestrator utama): {apps_count} file",
            f"- **modules/*/docs/** (panduan penggunaan tiap modul): {docs_count} file",
            "",
            "**Cara pakai AI:** Baca pack ini DULU untuk memahami cara agent-app memanggil modul.",
            "Buka pack `modules/<name>` hanya jika perlu ubah implementasi internal modul.",
        ]
        return "\n".join(lines)
    else:
        module_name = category.split("/", 1)[1] if "/" in category else category
        return (
            f"Pack ini berisi **implementasi internal modul `{module_name}`**.\n\n"
            f"- `include/{module_name}/` — header publik\n"
            f"- `src/` — implementasi\n"
            f"- `tests/` — unit test\n"
            f"- `examples/` — contoh penggunaan (jika ada)\n"
            f"- `CMakeLists.txt` — build config\n\n"
            f"**PENTING:** Panduan penggunaan lengkap sudah ada di `pack_root.md` "
            f"(bagian `modules/{module_name}/docs/`). Buka pack ini hanya jika perlu "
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


def render_pack(title: str, source: str, category: str, entries: list[FileEntry]) -> str:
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
    lines.append(describe_pack_contents(category, entries))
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


def split(entries: list[FileEntry], out_dir: Path, source_name: str) -> ScanReport:
    """Pecah entries menjadi beberapa pack file di out_dir."""
    rep = ScanReport()
    out_dir.mkdir(parents=True, exist_ok=True)

    groups: dict[str, list[FileEntry]] = {}
    for e in entries:
        groups.setdefault(e.category, []).append(e)

    for group_name, items in groups.items():
        if group_name == "root":
            out_name = PACK_ROOT_NAME
            title = "Root + Agent-App + Module Docs (Orkestrator)"
        else:
            safe = group_name.replace("/", "_")
            out_name = f"pack_{safe}.md"
            module_name = group_name.split("/", 1)[1] if "/" in group_name else group_name
            title = f"Module: {module_name} (Implementasi Internal)"

        content = render_pack(title, source_name, group_name, items)
        target = out_dir / out_name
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
        # (nama, bytes, token)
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


def render_index(entries: list[FileEntry], source_name: str,
                 show_stats: bool = True) -> str:
    """Render pack_structure.md: peta folder + tabel pack + aturan pakai.

    Menggunakan list-of-strings untuk menghindari masalah f-string triple-quoted
    yang mengandung markdown code fence (```).
    """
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

    # 2. Peta pack: kategori -> file pack tujuan
    groups: dict[str, dict] = {}
    for e in entries:
        pname = pack_name_for(e.category)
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
            scope = "root + config + apps/agent-app + modules/*/docs"
        else:
            cats_list = list(g["cats"])
            module_name = cats_list[0].split("/", 1)[1] if cats_list else "?"
            scope = f"modules/{module_name}/** (tanpa docs/)"
        map_rows.append(
            f"| `{pname}` | {scope} | {g['count']} | "
            f"{g['bytes'] / 1024:.1f}KB | ~{g['tokens']:,} |"
        )

    index_self_tokens = est_tokens(sum(len(l) for l in tree_lines) + 1500)

    # 3. Bangun output dengan list-of-strings (AMAN dari masalah f-string)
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
    lines.append("   - Cara agent-app mengorkestrasi seluruh modul")
    lines.append("   - Panduan penggunaan tiap modul (dari docs/)")
    lines.append("   - Konfigurasi JSON (config/*.json)")
    lines.append("3. Muat pack_modules_<name>.md HANYA JIKA:")
    lines.append("   - Perlu ubah implementasi internal modul tersebut")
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
    lines.append('   - Untuk pertanyaan "bagaimana implementasi internal X?" → `pack_modules_X.md`.')
    lines.append("4. **Dilarang** memuat seluruh pack sekaligus — token akan membengkak.")
    lines.append("")
    lines.append("## Directory Structure")
    lines.append("")
    lines.append("```text")
    lines.extend(tree_lines)
    lines.append("```")
    lines.append("")

    return "\n".join(lines)


def write_index(entries: list[FileEntry], out_dir: Path, source_name: str,
                show_stats: bool = True) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / PACK_INDEX_NAME
    content = render_index(entries, source_name, show_stats)
    target.write_text(content, encoding="utf-8")
    return target


# =============================================================================
# MAIN
# =============================================================================
def main() -> int:
    ap = argparse.ArgumentParser(
        description="Scan folder project dan pecah menjadi pack terpisah "
                    "(root+agent-app+docs jadi satu pack, modules impl terpisah)",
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
    args = ap.parse_args()

    if not args.project_dir.is_dir():
        print(f"[!] Direktori tidak ditemukan: {args.project_dir}", file=sys.stderr)
        return 1

    print(f"[*] Scanning: {args.project_dir}")
    entries, scan_report = scan_directory(args.project_dir)
    print(f"[*] Ditemukan {len(entries)} file teks")
    print(f"    Skip binary          : {scan_report.skipped_binary}")
    print(f"    Skip terlalu besar   : {scan_report.skipped_too_large}")
    print(f"    Skip direktori ignor : {scan_report.skipped_ignored_dir}")
    print(f"    Skip tanpa ekstensi  : {scan_report.skipped_no_extension}")

    if scan_report.errors:
        print(f"[!] {len(scan_report.errors)} error:")
        for e in scan_report.errors[:5]:
            print(f"    - {e}")

    if args.mode == "analyze":
        rep = analyze(entries)
        print_report(rep)
        return 0

    if args.mode == "split":
        print(f"[*] Mode split -> {args.out}")
        rep = split(entries, args.out, args.project_dir.name)
        print(f"[✓] {rep.total_files} pack dibuat:")
        for cat, info in sorted(rep.by_category.items()):
            label = PACK_ROOT_NAME if cat == "root" else f"pack_{cat.replace('/', '_')}.md"
            print(f"    {label:<36} {info['count']:>3} file  {info['bytes']:>8,} byte")
        idx = write_index(entries, args.out, args.project_dir.name,
                          show_stats=not args.no_stats)
        idx_size = idx.stat().st_size
        print(f"[✓] Peta struktur: {idx} ({idx_size:,} byte, ~{idx_size // 4:,} token)")
        return 0

    if args.mode == "index":
        target = write_index(entries, args.out, args.project_dir.name,
                             show_stats=not args.no_stats)
        size = target.stat().st_size
        print(f"[✓] Pack struktur: {target} ({size:,} byte, ~{size // 4:,} token)")
        return 0

    return 0


if __name__ == "__main__":
    raise SystemExit(main())