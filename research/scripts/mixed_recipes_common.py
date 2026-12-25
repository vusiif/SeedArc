# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared constants, fixed file classification table, and candidate recipes for V2-F2
(research/ideas/mixed-recipes-r0.md).

All classification rules and candidate lists are frozen here before running any measurement.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
from typing import Dict, List, Tuple

SCHEMA_VERSION = 1

# Format v2 fixed overhead with --front-tables off and no recovery data:
# 32-byte header ("SEEDARC1"...) + 44-byte footer ("SARCEND2"...) = 76 bytes,
# plus trailer_stored_bytes (content index record + additional record).
SARC2_FIXED_HEADER_FOOTER_BYTES = 76

CLASS_ORDER: Tuple[str, ...] = (
    "source_text",
    "executable_lib",
    "structured",
    "other_compressible",
    "compressed",
)

COMPRESSIBLE_CLASSES: Tuple[str, ...] = (
    "source_text",
    "executable_lib",
    "structured",
    "other_compressible",
)

PPMD_CLASSES: Tuple[str, ...] = (
    "source_text",
    "structured",
    "other_compressible",
)

# Compound compressed suffixes checked before single-extension lookup.
COMPOUND_COMPRESSED_SUFFIXES: Tuple[str, ...] = (
    ".tar.gz",
    ".tar.bz2",
    ".tar.xz",
    ".tar.zst",
    ".tar.lz4",
    ".tar.br",
    ".tar.lzma",
)

# Fixed lowercase extension map (frozen prior to Step 2 runs).
SOURCE_TEXT_EXTS = frozenset({
    # C / C++ / ObjC / Assembly
    ".c", ".h", ".cc", ".cpp", ".cxx", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".tpp",
    ".m", ".mm", ".s", ".asm", ".inc", ".def", ".dts", ".dtsi",
    # Systems & general languages
    ".rs", ".go", ".zig", ".nim", ".d", ".v", ".sv", ".vhd", ".vhdl",
    ".py", ".pyi", ".rb", ".php", ".pl", ".pm", ".lua", ".r", ".jl",
    ".js", ".mjs", ".cjs", ".ts", ".mts", ".cts", ".jsx", ".tsx",
    ".java", ".kt", ".kts", ".scala", ".groovy", ".cs", ".fs", ".vb", ".swift",
    ".dart", ".ex", ".exs", ".erl", ".hrl", ".hs", ".ml", ".mli", ".clj", ".cljs",
    ".lisp", ".el", ".scm", ".rkt", ".f", ".f90", ".f95", ".for", ".pas", ".ada", ".adb", ".ads",
    ".glsl", ".hlsl", ".wgsl", ".cu", ".cuh", ".cl",
    # Shell / scripts / query / schema
    ".sh", ".bash", ".zsh", ".fish", ".csh", ".ksh", ".ps1", ".psm1", ".psd1", ".bat", ".cmd",
    ".awk", ".sed", ".sql", ".vim", ".cmake", ".mk", ".mak", ".gradle", ".bazel", ".bzl",
    ".nix", ".tf", ".hcl", ".proto", ".thrift", ".fbs", ".capnp", ".graphql", ".gql", ".idl",
    # Web / styling / markup / docs / plain text
    ".css", ".scss", ".sass", ".less", ".html", ".htm", ".xhtml", ".svg",
    ".md", ".markdown", ".rst", ".adoc", ".asciidoc", ".txt", ".text", ".tex", ".sty", ".cls",
    ".bib", ".org", ".pod", ".info", ".man", ".1", ".2", ".3", ".4", ".5", ".6", ".7", ".8",
    ".diff", ".patch", ".log", ".stderr", ".stdout", ".snap", ".po", ".pot",
    ".conf", ".cfg", ".ini", ".env", ".properties", ".map", ".kconfig",
    ".gitignore", ".gitattributes", ".editorconfig", ".dockerignore",
})

# Standard extensionless source/build/documentation filenames (matched lowercased).
SOURCE_TEXT_EXACT_NAMES = frozenset({
    "makefile", "gnumakefile", "kconfig", "dockerfile", "vagrantfile", "rakefile",
    "gemfile", "justfile", "procfile", "readme", "license", "copying", "notice",
    "authors", "changelog", "changes", "news", "todo", "install", "credits",
    "patents", "maintainers",
})

EXECUTABLE_LIB_EXTS = frozenset({
    ".exe", ".dll", ".so", ".dylib", ".sys", ".drv", ".ocx", ".cpl", ".scr", ".com", ".efi",
    ".elf", ".o", ".obj", ".a", ".lib", ".rlib", ".rmeta", ".pdb", ".dbg", ".dwp", ".dwo",
    ".wasm", ".pyc", ".pyo", ".class", ".dex", ".odex", ".beam", ".bc", ".ko", ".node",
    ".pyd", ".exp", ".ilk", ".res",
})

STRUCTURED_EXTS = frozenset({
    ".json", ".jsonl", ".ndjson", ".geojson", ".topojson", ".json5", ".jsonc",
    ".xml", ".xsd", ".xsl", ".xslt", ".plist", ".csproj", ".vcxproj", ".fsproj", ".vbproj",
    ".props", ".targets", ".nuspec", ".pom",
    ".yaml", ".yml", ".toml", ".lock",
    ".csv", ".tsv", ".psv",
    ".sqlite", ".sqlite3", ".db", ".db3", ".sdb", ".mdb", ".accdb", ".dbf",
    ".parquet", ".avro", ".orc", ".arrow", ".feather",
    ".msgpack", ".cbor", ".bson", ".pb",
    ".rdf", ".ttl", ".nt", ".n3", ".ics", ".vcf", ".har", ".sarif", ".spdx", ".cdx",
    ".dfa", ".fst",
})

COMPRESSED_EXTS = frozenset({
    # Archives & packages
    ".zip", ".jar", ".war", ".ear", ".apk", ".aab", ".ipa", ".xpi", ".crx", ".vsix",
    ".nupkg", ".whl", ".egg", ".7z", ".rar", ".gz", ".tgz", ".bz2", ".tbz2", ".xz", ".txz",
    ".zst", ".tzst", ".lz4", ".lzma", ".lzo", ".br", ".cab", ".arj", ".lzh", ".ace",
    ".sarc", ".deb", ".rpm", ".dmg", ".pkg", ".appimage", ".squashfs",
    # Compressed office / ebook containers
    ".docx", ".xlsx", ".pptx", ".odt", ".ods", ".odp", ".epub", ".cbr", ".cbz", ".pdf", ".djvu",
    # Compressed images / audio / video / fonts
    ".png", ".jpg", ".jpeg", ".jpe", ".jfif", ".webp", ".avif", ".heic", ".heif", ".jxl", ".gif",
    ".mp3", ".aac", ".m4a", ".ogg", ".oga", ".opus", ".flac", ".wma",
    ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".flv", ".m2ts", ".3gp",
    ".woff", ".woff2",
})


def classify_path(rel_posix_path: str) -> str:
    """Deterministic extension-based classification into the five fixed classes."""
    name = rel_posix_path.rsplit("/", 1)[-1].lower()
    for suffix in COMPOUND_COMPRESSED_SUFFIXES:
        if name.endswith(suffix):
            return "compressed"
    dot = name.rfind(".")
    if dot <= 0:
        # No extension (or hidden dotfile like .gitignore): check full name first.
        if name in SOURCE_TEXT_EXTS or name in SOURCE_TEXT_EXACT_NAMES:
            return "source_text"
        return "other_compressible"
    ext = name[dot:]
    if ext in COMPRESSED_EXTS:
        return "compressed"
    if ext in EXECUTABLE_LIB_EXTS:
        return "executable_lib"
    if ext in STRUCTURED_EXTS:
        return "structured"
    if ext in SOURCE_TEXT_EXTS:
        return "source_text"
    return "other_compressible"


# Candidate SeedArc recipes (all with /dedup/x86 and without /store; user decision #2:
# 256 MiB frame 9e uses lzma2-9e-dict128MiB-sdk, 32 MiB frame 9e uses lzma2-9e-sdk).
CANDIDATE_RECIPES: Tuple[str, ...] = (
    "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86",
    "solid/zstd-9/g1-r0/frame-32MiB/dedup/x86",
    "solid/zstd-15/g1-r0/frame-32MiB/dedup/x86",
    "solid/zstd-19/g1-r0/frame-32MiB/dedup/x86",
    "solid/zstd-19/g1-r0/frame-256MiB/dedup/x86",
    "solid/lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86",
    "solid/lzma2-3-sdk/g1-r0/frame-32MiB/dedup/x86",
    "solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86",
    "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86",
    "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86",
)

# Current five product tiers as whole-tree controls (invoked via --tier <name>).
TIER_CONTROLS: Tuple[Tuple[str, str], ...] = (
    ("smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86"),
    ("smaller", "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86/store"),
    ("medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store"),
    ("faster", "solid/zstd-15/g1-r0/frame-32MiB/dedup/x86/store"),
    ("fastest", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store"),
)

# Direct-store recipe used for the `compressed` class (already-compressed files are routed to
# store_group by KindProbe; does not participate in candidate selection).
COMPRESSED_CLASS_RECIPE = "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store"

# Reference recipe whose index_bytes on the same class is added to PPMd7 payload_bytes.
PPMD_INDEX_REF_RECIPE = "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86"

# PPMd7 candidates: (method_name, order, mem_mib, frame_mib)
PPMD_CANDIDATES: Tuple[Tuple[str, int, int, int], ...] = (
    ("ppmd7-o6-64MiB/frame-32MiB", 6, 64, 32),
    ("ppmd7-o16-192MiB/frame-32MiB", 16, 192, 32),
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def scan_tree_manifest(root: Path) -> Tuple[int, int, str, List[Tuple[str, int, str]]]:
    """Return (file_count, input_bytes, list_sha256, [(rel_posix, size, file_sha256), ...])."""
    entries: List[Tuple[str, int, str]] = []
    for p in sorted(root.rglob("*")):
        if p.is_symlink():
            raise ValueError(f"symlink rejected: {p}")
        if p.is_file():
            rel = p.relative_to(root).as_posix()
            entries.append((rel, p.stat().st_size, sha256_file(p)))
    entries.sort(key=lambda x: x[0])
    h = hashlib.sha256()
    total_bytes = 0
    for rel, sz, digest in entries:
        total_bytes += sz
        h.update(f"{rel}\t{sz}\t{digest}\n".encode("utf-8"))
    return len(entries), total_bytes, h.hexdigest(), entries


def tree_class_summary(entries: List[Tuple[str, int, str]]) -> Dict[str, Dict[str, int]]:
    out = {c: {"files": 0, "bytes": 0} for c in CLASS_ORDER}
    for rel, sz, _ in entries:
        cls = classify_path(rel)
        out[cls]["files"] += 1
        out[cls]["bytes"] += sz
    return out
