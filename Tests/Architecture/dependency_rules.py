"""Static architecture and dependency boundary analyzer for Single Window."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path, PureWindowsPath
import re
from typing import Dict, List, Optional, Set, Tuple

SOURCE_EXTENSIONS = {".h", ".hpp", ".hh", ".hxx", ".inl", ".ipp", ".tpp", ".inc",
                     ".c", ".cc", ".cpp", ".cxx"}
RUNTIME_MODULES = {"Core", "SharedAssets", "Adapters", "Presentation", "Bootstrap"}

ALLOWED_MODULE_DEPS: Dict[str, Set[str]] = {
    "Core": set(),
    "SharedAssets": {"Core"},
    "Adapters": {"Core", "SharedAssets"},
    "Presentation": {"Core", "SharedAssets"},
    "Bootstrap": {"Core", "SharedAssets", "Adapters", "Presentation"},
    "Tools": set(),
    "Experiments": {"Core", "SharedAssets", "Adapters", "Presentation", "Bootstrap"},
    "Tests": {"Experiments", "Tools", "Core", "SharedAssets", "Adapters", "Presentation", "Bootstrap"},
}

FORBIDDEN_CATCHALL_DIRS = {"common", "utils", "misc"}

# Platform headers forbidden throughout the portable target graph.
FORBIDDEN_PORTABLE_HEADERS = {
    # Windows / Win32 / OS
    "windows.h",
    "winbase.h",
    "windef.h",
    "wingdi.h",
    "winuser.h",
    "winsock.h",
    "winsock2.h",
    "ws2tcpip.h",
    "winnt.h",
    "winreg.h",
    "winhttp.h",
    "dwmapi.h",
    "shlobj.h",
    "shellapi.h",
    "unknwn.h",
    "objbase.h",
    "combaseapi.h",
    "ole2.h",
    "psapi.h",
    "dbghelp.h",
    "tlhelp32.h",
    "processthreadsapi.h",
    "synchapi.h",
    "unistd.h",
    "pthread.h",
    "dlfcn.h",
    "fcntl.h",
    "poll.h",
    # DirectX / Graphics APIs
    "d3d11.h",
    "d3d11_1.h",
    "d3d11_4.h",
    "d3d12.h",
    "dxgi.h",
    "dxgi1_2.h",
    "dxgi1_4.h",
    "dxgi1_6.h",
    "d3dcompiler.h",
    "d2d1.h",
    "dwrite.h",
    "vulkan.h",
    # Unity / IL2CPP / FMOD
    "iunityinterface.h",
    "iunitygraphics.h",
    "il2cpp-api.h",
    "il2cpp-api-types.h",
    "il2cpp-object-internals.h",
    "il2cpp-class-internals.h",
    "il2cpp-metadata.h",
    "fmod.h",
    "fmod.hpp",
    "fmod_studio.h",
    "fmod_studio.hpp",
}

FORBIDDEN_PORTABLE_PREFIXES = (
    "wrl/",
    "sys/",
    "linux/",
    "mach/",
    "unity/",
    "unityengine/",
    "il2cpp/",
    "directx/",
    "fmod/",
)

FORBIDDEN_CORE_CMAKE_LIBS = {
    "user32",
    "gdi32",
    "kernel32",
    "advapi32",
    "dwmapi",
    "ole32",
    "shell32",
    "d3d11",
    "d3d12",
    "dxgi",
    "fmod",
    "fmodstudio",
    "unityplayer",
    "gameassembly",
    "single_window_adapters",
    "single_window_presentation",
    "single_window_shared_assets",
    "single_window_bootstrap",
}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_RE = re.compile(r"//[^\n]*")
STRING_LITERAL_RE = re.compile(r'"(?:\\.|[^"\\])*"')

# Patterns detecting hardcoded client-version dependencies in Runtime/.
# Mathematical / structural invariants (e.g. SplitMix64 0x9E3779B97F4A7C15ULL,
# FIPS 180-4 SHA-256 constants, bitmasks) are explicitly NOT matched.
HARDCODED_CLIENT_VERSION_RE = re.compile(
    r"(?:\b\d+\.\d+\.\d+\.\d+\b|\b(?:20\d\d|6000)\.\d+\.\d+(?:[abfp]\d+)?\b|dofus-[a-z0-9_-]*-\d+\.\d+)",
    re.IGNORECASE,
)
HARDCODED_SHA256_RE = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])")
HARDCODED_LOCAL_PROFILE_RE = re.compile(
    r"(?:profiles[/\\]local|profile-\d|symbols-\d)",
    re.IGNORECASE,
)
HARDCODED_CLIENT_SYMBOL_LITERAL_RE = re.compile(
    r"\b(?:GameCompositor|Animator2D|Dofus_Data|ProfilerRecorderHandle_GetAvailable)\b"
)
HARDCODED_CLIENT_OFFSET_RE = re.compile(
    r"\b[A-Za-z0-9_]*(?:rva|field_offset|method_offset|il2cpp_offset|hook_site|patch_site|trampoline_offset|static_fields_offset)[A-Za-z0-9_]*\s*(?:=|\{)\s*0x[0-9a-fA-F]+[uUlL]*\b"
    r"|(?:\b(?:static|reinterpret)_cast\s*<\s*(?:const\s+)?(?:std::)?(?:uint8_t|byte|char)\s*\*\s*>"
    r"\s*\([^()]*\)\s*\+\s*|\b(?:il2cpp_)?field_get_offset_?\s*\([^()]*\)\s*==\s*)"
    r"(?:0x[0-9a-f]+|[1-9][0-9]*)[uUlL]*\b",
    re.IGNORECASE,
)
HARDCODED_OBFUSCATED_SYMBOL_ASSIGN_RE = re.compile(
    r'\b[A-Za-z0-9_]*(?:obfuscated|symbol_name|class_name|method_name|field_name|type_name)[A-Za-z0-9_]*\s*=\s*"[a-z]{3,4}(?:\.[a-z]{3,4})?"',
    re.IGNORECASE,
)

# Only the separately linked compatibility builder assembles client adapters.
CLIENT_ASSEMBLY_FILES = {
    Path("Runtime/Bootstrap/Host/CompatibilityHostBuilder.cpp"),
    Path("Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"),
}


def is_portable_source(path: Path, module: Optional[str]) -> bool:
    return module in {"Core", "SharedAssets", "Presentation", "Bootstrap"} and path not in CLIENT_ASSEMBLY_FILES


FORBIDDEN_POC_COMPAT_IDENTIFIER_RE = re.compile(
    r"\b(?:"
    r"ClientFingerprint|CatalogCandidate|ProfileCheckReason|CheckCompatibility|"
    r"ValidatedCompatibilityProfile|ValidatedSymbolCatalog|ProfileLoader|ProfileLoadResult|"
    r"SemanticSymbolKey|DofusExpectedProfile|"
    r"ReloginWaitGuard|ShouldRunConsoleServiceReset|kReloginTokenGraceSentinelSec|"
    r"assembly_sha256|metadata_sha256|player_sha256|unity_player_sha256|"
    r"symbols_digest|symbols_sha256|profile_provenance|catalog_revision|"
    r"client_version|engine_version|"
    r"AssemblyHashMismatch|MetadataHashMismatch|UnknownClientVersion|"
    r"EngineVersionMismatch|AmbiguousCatalogProvenance"
    r")\b"
)
FORBIDDEN_POC_COMPAT_TOKEN_RE = re.compile(
    r"(?:unityplayer\.dll|gameassembly|global-metadata|profile\.json|symbols\.json|il2cpp)",
    re.IGNORECASE,
)


@dataclass(frozen=True)
class Violation:
    code: str
    path: str
    detail: str


def strip_comments_and_strings(text: str) -> str:
    text = BLOCK_COMMENT_RE.sub(" ", text)
    text = LINE_COMMENT_RE.sub(" ", text)
    text = STRING_LITERAL_RE.sub('""', text)
    return text


def classify_file(rel_path: Path) -> Tuple[Optional[str], Optional[Tuple[str, str]]]:
    """Returns (module_name, adapter_id) for a relative path inside the repo."""
    parts = rel_path.parts
    if not parts:
        return None, None
    if parts[0] in {"Tests", "Tools", "Experiments"}:
        return parts[0], None
    if parts[0] == "Runtime" and len(parts) >= 2:
        module = parts[1]
        if module == "Adapters":
            # Valid adapter path: Runtime/Adapters/<domain>/<provider>/<file...>
            if len(parts) >= 5:
                return "Adapters", (parts[2], parts[3])
            return "Adapters", None
        if module in RUNTIME_MODULES:
            return module, None
    return None, None


def is_forbidden_portable_header(include_target: str) -> bool:
    normalized = include_target.replace("\\", "/").strip().lower()
    base = normalized.rsplit("/", 1)[-1]
    if normalized in FORBIDDEN_PORTABLE_HEADERS or base in FORBIDDEN_PORTABLE_HEADERS:
        return True
    for prefix in FORBIDDEN_PORTABLE_PREFIXES:
        if normalized.startswith(prefix) or f"/{prefix}" in normalized:
            return True
    if "il2cpp" in base or "unityplayer" in base:
        return True
    return False


def resolve_local_include(
    repo_root: Path,
    source_file: Path,
    include_target: str,
) -> Optional[Path]:
    normalized = include_target.replace("\\", "/")
    candidates = [source_file.parent / normalized, repo_root / normalized]
    for candidate in candidates:
        if candidate.is_file():
            try:
                return candidate.resolve().relative_to(repo_root.resolve())
            except ValueError:
                return None
    # Generated project headers can be absent on a clean checkout. Their declared
    # module still constrains the consumer before generation or compilation.
    declared = Path(normalized)
    if declared.parts and declared.parts[0] in {"Runtime", "Tests", "Experiments", "Tools"}:
        try:
            return (repo_root / declared).resolve().relative_to(repo_root)
        except ValueError:
            return None
    return None


def check_hardcoded_client_dependencies(rel_path: Path, raw_text: str) -> List[Violation]:
    """Detects hardcoded client versions, SHA-256 digests, offsets/RVAs,
    local profile paths, or obfuscated/client-specific symbol names in Runtime/."""
    violations: List[Violation] = []
    no_comments = LINE_COMMENT_RE.sub("", BLOCK_COMMENT_RE.sub("", raw_text))

    # Strip #include lines before inspecting string literals.
    code_lines = [
        line for line in no_comments.splitlines()
        if not INCLUDE_RE.match(line)
    ]
    code_without_includes = "\n".join(code_lines)

    for lit_match in STRING_LITERAL_RE.finditer(code_without_includes):
        literal = lit_match.group(0)[1:-1]
        if HARDCODED_CLIENT_VERSION_RE.search(literal):
            violations.append(
                Violation(
                    code="HARDCODED_CLIENT_DEPENDENCY",
                    path=rel_path.as_posix(),
                    detail=f"hardcoded client/engine version literal detected: '{literal}'",
                )
            )
        if HARDCODED_SHA256_RE.search(literal):
            violations.append(
                Violation(
                    code="HARDCODED_CLIENT_DEPENDENCY",
                    path=rel_path.as_posix(),
                    detail="hardcoded 64-hex SHA-256 fingerprint detected in Runtime/",
                )
            )
        if HARDCODED_LOCAL_PROFILE_RE.search(literal):
            violations.append(
                Violation(
                    code="HARDCODED_CLIENT_DEPENDENCY",
                    path=rel_path.as_posix(),
                    detail=f"hardcoded local/versioned profile path detected: '{literal}'",
                )
            )
        if HARDCODED_CLIENT_SYMBOL_LITERAL_RE.search(literal):
            violations.append(
                Violation(
                    code="HARDCODED_CLIENT_DEPENDENCY",
                    path=rel_path.as_posix(),
                    detail=f"hardcoded client symbol/path literal detected: '{literal}'",
                )
            )

    for obf_match in HARDCODED_OBFUSCATED_SYMBOL_ASSIGN_RE.finditer(code_without_includes):
        violations.append(
            Violation(
                code="HARDCODED_CLIENT_DEPENDENCY",
                path=rel_path.as_posix(),
                detail=f"hardcoded obfuscated symbol literal detected: '{obf_match.group(0)}'",
            )
        )

    cleaned_no_strings = STRING_LITERAL_RE.sub('""', code_without_includes)
    for offset_match in HARDCODED_CLIENT_OFFSET_RE.finditer(cleaned_no_strings):
        violations.append(
            Violation(
                code="HARDCODED_CLIENT_DEPENDENCY",
                path=rel_path.as_posix(),
                detail=f"hardcoded client RVA/offset detected: '{offset_match.group(0)}'",
            )
        )

    return violations


def check_portable_layer_poc_coupling(
    rel_path: Path,
    module: Optional[str],
    raw_text: str,
) -> List[Violation]:
    """Prevents external compiled-client compatibility concepts (profiles, hashes,
    symbol catalogs, IL2CPP) from leaking into portable sources."""
    if not is_portable_source(rel_path, module):
        return []

    violations: List[Violation] = []
    no_comments = LINE_COMMENT_RE.sub("", BLOCK_COMMENT_RE.sub("", raw_text))
    code_lines = [line for line in no_comments.splitlines() if not INCLUDE_RE.match(line)]
    code = "\n".join(code_lines)

    seen_tokens: Set[str] = set()
    for match in FORBIDDEN_POC_COMPAT_IDENTIFIER_RE.finditer(code):
        token = match.group(0)
        if token not in seen_tokens:
            seen_tokens.add(token)
            violations.append(
                Violation(
                    code="FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
                    path=rel_path.as_posix(),
                    detail=(
                        f"{module} must stay independent of external compatibility profiles/catalogs "
                        f"(found '{token}')"
                    ),
                )
            )
    for match in FORBIDDEN_POC_COMPAT_TOKEN_RE.finditer(code):
        token = match.group(0)
        low = token.lower()
        if low not in seen_tokens:
            seen_tokens.add(low)
            violations.append(
                Violation(
                    code="FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
                    path=rel_path.as_posix(),
                    detail=(
                        f"{module} must not reference compiled-client compatibility internals "
                        f"(found '{token}')"
                    ),
                )
            )
    return violations


FORBIDDEN_UNITY_PLAYER_HANDLE_RE = re.compile(
    r'(?:GetModuleHandle[AW]?\s*\(\s*L?"UnityPlayer\.dll"\s*\)|\bLdrRegisterDllNotification\b)',
    re.IGNORECASE,
)

FORBIDDEN_EXPERIMENTS_COMPAT_INTERNAL_RE = re.compile(
    r'\b(?:SemanticSymbolKey|ComputeFileSha256Hex)\b|\b(?:profile|symbols)\.json\b',
    re.IGNORECASE,
)
FORBIDDEN_SINGLE_WINDOW_HOST_JSON_RE = re.compile(
    r"\b(?:ParseStrictJson|StrictJson)\b",
)
FORBIDDEN_SINGLE_WINDOW_HOST_IL2CPP_LITERAL_RE = re.compile(
    r'"il2cpp_[a-z0-9_]+"',
)


def check_experiments_compat_boundary(rel_path: Path, raw_text: str) -> List[Violation]:
    """Ensures Experiments/ delegates fingerprinting, JSON parsing, symbol projection,
    and direct IL2CPP export lookups to Adapters/ and Bootstrap/."""
    violations: List[Violation] = []
    no_comments = LINE_COMMENT_RE.sub("", BLOCK_COMMENT_RE.sub("", raw_text))
    for match in FORBIDDEN_EXPERIMENTS_COMPAT_INTERNAL_RE.finditer(no_comments):
        violations.append(
            Violation(
                code="EXPERIMENTS_CLIENT_COMPAT_LEAK",
                path=rel_path.as_posix(),
                detail=(
                    f"Experiments/ must delegate compatibility internals to Adapters/Bootstrap "
                    f"(found '{match.group(0)}')"
                ),
            )
        )
    for match in FORBIDDEN_SINGLE_WINDOW_HOST_IL2CPP_LITERAL_RE.finditer(no_comments):
        violations.append(
            Violation(
                code="EXPERIMENTS_DIRECT_IL2CPP_CALL",
                path=rel_path.as_posix(),
                detail=(
                    f"Experiments/ must confine direct IL2CPP export lookups to Adapters/ "
                    f"(found '{match.group(0)}')"
                ),
            )
        )
    if len(rel_path.parts) >= 2 and rel_path.parts[1] == "SingleWindowHost":
        for match in FORBIDDEN_SINGLE_WINDOW_HOST_JSON_RE.finditer(no_comments):
            violations.append(
                Violation(
                    code="EXPERIMENTS_CLIENT_COMPAT_LEAK",
                    path=rel_path.as_posix(),
                    detail=(
                        f"Experiments/SingleWindowHost/ must not parse compatibility JSON directly "
                        f"(found '{match.group(0)}')"
                    ),
                )
            )
    return violations


def check_unity_boundaries(rel_path: Path, raw_text: str) -> List[Violation]:
    """Keep UnityPlayer internals and client-owned texture quality outside host control."""
    violations: List[Violation] = []
    no_comments = LINE_COMMENT_RE.sub("", BLOCK_COMMENT_RE.sub("", raw_text))
    for match in re.finditer(r"\bset_(?:streamingMipmaps\w*|globalTextureMipmapLimit|masterTextureLimit)\b", no_comments):
        violations.append(Violation(
            code="CLIENT_TEXTURE_QUALITY_OVERRIDE",
            path=rel_path.as_posix(),
            detail=f"Dofus owns texture quality. Remove the binding to '{match.group(0)}'.",
        ))
    for match in FORBIDDEN_UNITY_PLAYER_HANDLE_RE.finditer(no_comments):
        violations.append(
            Violation(
                code="FORBIDDEN_UNITY_PLAYER_MUTATION",
                path=rel_path.as_posix(),
                detail=(
                    f"acquiring UnityPlayer.dll handle is forbidden by architecture rules "
                    f"(found '{match.group(0)}')"
                ),
            )
        )
    return violations


def check_core_mutable_static(rel_path: Path, raw_text: str) -> List[Violation]:
    violations: List[Violation] = []
    cleaned = strip_comments_and_strings(raw_text)

    if re.search(r"\bthread_local\b", cleaned):
        violations.append(
            Violation(
                code="CORE_MUTABLE_STATIC_STATE",
                path=rel_path.as_posix(),
                detail="thread_local storage is forbidden in Runtime/Core",
            )
        )

    # Scan statements containing `static` that are neither const/constexpr nor
    # function declarations/definitions (e.g. `static Foo Bar(...);`).
    for match in re.finditer(r"\bstatic\b([^;{}]*?)([;{}])", cleaned):
        decl = " ".join(match.group(1).split())
        terminator = match.group(2)
        if not decl:
            continue
        if re.search(r"\b(const|constexpr|constinit)\b", decl):
            continue
        # Function declarations/definitions contain `(` before any `=` initializer.
        before_eq = decl.split("=", 1)[0]
        if "(" in before_eq:
            continue
        if terminator == "{":
            # Could be uniform initialization `static int x{0};` -> forbidden!
            pass
        violations.append(
            Violation(
                code="CORE_MUTABLE_STATIC_STATE",
                path=rel_path.as_posix(),
                detail=f"mutable static variable detected in Core: 'static {decl}'",
            )
        )
    return violations


def check_cmake_rules(repo_root: Path) -> List[Violation]:
    violations: List[Violation] = []
    cmake_path = repo_root / "CMakeLists.txt"
    if not cmake_path.is_file():
        return violations

    text = cmake_path.read_text(encoding="utf-8")
    # Strip CMake comments.
    lines = [re.sub(r"#.*$", "", line) for line in text.splitlines()]
    cleaned = "\n".join(lines)

    for required_pattern, label in [
        (r"CXX_STANDARD\s+17\b", "CXX_STANDARD 17"),
        (r"CXX_STANDARD_REQUIRED\s+(ON|TRUE|YES)\b", "CXX_STANDARD_REQUIRED ON"),
        (r"CXX_EXTENSIONS\s+(OFF|FALSE|NO)\b", "CXX_EXTENSIONS OFF"),
    ]:
        if not re.search(required_pattern, cleaned):
            violations.append(
                Violation(
                    code="CMAKE_BOUNDARY_VIOLATION",
                    path="CMakeLists.txt",
                    detail=f"missing required portable C++17 CMake setting: {label}",
                )
            )

    for match in re.finditer(
        r"target_link_libraries\s*\(\s*single_window_core\b([^)]*)\)",
        cleaned,
        flags=re.IGNORECASE | re.DOTALL,
    ):
        tokens = re.findall(r"[A-Za-z0-9_.:-]+", match.group(1))
        for token in tokens:
            low = token.lower()
            if low in {"private", "public", "interface"}:
                continue
            if low in FORBIDDEN_CORE_CMAKE_LIBS or low.endswith(".lib"):
                violations.append(
                    Violation(
                        code="CMAKE_BOUNDARY_VIOLATION",
                        path="CMakeLists.txt",
                        detail=f"single_window_core links forbidden library: {token}",
                    )
                )

    return violations


def analyze_repository(repo_root: Path) -> List[Violation]:
    repo_root = repo_root.resolve()
    violations: List[Violation] = []

    allowed_source_roots = {"Runtime", "Tests", "Experiments", "Tools"}
    for entry in sorted(repo_root.iterdir()):
        name = entry.name
        if name.startswith(".") or name.lower().startswith("build"):
            continue
        if entry.is_file():
            if entry.suffix.lower() in SOURCE_EXTENSIONS:
                violations.append(
                    Violation(
                        code="SOURCE_OUTSIDE_ALLOWED_ROOTS",
                        path=name,
                        detail=(
                            "C/C++ sources must live under Runtime/, Tests/, Experiments/, or Tools/"
                        ),
                    )
                )
        elif entry.is_dir() and name not in allowed_source_roots:
            for file_path in sorted(entry.rglob("*")):
                if file_path.is_file() and file_path.suffix.lower() in SOURCE_EXTENSIONS:
                    rel_stray = file_path.relative_to(repo_root)
                    violations.append(
                        Violation(
                            code="SOURCE_OUTSIDE_ALLOWED_ROOTS",
                            path=rel_stray.as_posix(),
                            detail=(
                                f"C/C++ source under '{name}/' escapes allowed roots "
                                "(Runtime/, Tests/, Experiments/, Tools/)"
                            ),
                        )
                    )

    source_files: List[Path] = []
    for sub in ("Runtime", "Tests", "Experiments", "Tools"):
        base = repo_root / sub
        if not base.exists():
            continue
        for file_path in sorted(base.rglob("*")):
            if file_path.is_file() and file_path.suffix.lower() in SOURCE_EXTENSIONS:
                source_files.append(file_path.relative_to(repo_root))

    # Directory & adapter path checks.
    file_modules: Dict[Path, Tuple[Optional[str], Optional[Tuple[str, str]]]] = {}
    for rel in source_files:
        module, adapter_id = classify_file(rel)
        file_modules[rel] = (module, adapter_id)

        if rel.parts[0] == "Runtime":
            if module is None:
                violations.append(Violation(
                    code="UNKNOWN_RUNTIME_MODULE", path=rel.as_posix(),
                    detail="Runtime sources must belong to a declared module.",
                ))
            for part in rel.parts[1:-1]:
                if part.lower() in FORBIDDEN_CATCHALL_DIRS:
                    violations.append(
                        Violation(
                            code="FORBIDDEN_CATCHALL_DIR",
                            path=rel.as_posix(),
                            detail=f"catch-all directory '{part}' is forbidden under Runtime/",
                        )
                    )

        if module == "Adapters" and adapter_id is None:
            violations.append(
                Violation(
                    code="ADAPTER_PATH_INVALID",
                    path=rel.as_posix(),
                    detail="files under Runtime/Adapters/ must live in Runtime/Adapters/<domain>/<provider>/",
                )
            )

    # Parse direct includes & check Core mutable statics.
    local_graph: Dict[Path, List[Path]] = {rel: [] for rel in source_files}
    external_includes: Dict[Path, List[str]] = {rel: [] for rel in source_files}

    for rel in source_files:
        full_path = repo_root / rel
        raw_text = full_path.read_text(encoding="utf-8")
        module, _ = file_modules[rel]
        if rel.parts[0] == "Runtime":
            milestone = r"\b(?:k?Sw|SW)\d{2}\w*"
            if re.search(milestone, strip_comments_and_strings(raw_text)) or re.search(milestone, rel.stem):
                violations.append(Violation(code="MILESTONE_IDENTIFIER", path=rel.as_posix(),
                                            detail="Use functional names in Runtime."))

        if module == "Core":
            violations.extend(check_core_mutable_static(rel, raw_text))
        if rel.parts[0] in {"Runtime", "Experiments"}:
            violations.extend(check_unity_boundaries(rel, raw_text))
        if rel.parts[0] == "Experiments":
            violations.extend(check_experiments_compat_boundary(rel, raw_text))
        if rel.parts[0] == "Runtime":
            violations.extend(check_hardcoded_client_dependencies(rel, raw_text))
            violations.extend(check_portable_layer_poc_coupling(rel, module, raw_text))

        # Ignore includes inside block comments.
        no_block_comments = BLOCK_COMMENT_RE.sub("", raw_text)
        for line in no_block_comments.splitlines():
            match = INCLUDE_RE.match(line)
            if not match:
                continue
            target = match.group(2).strip()
            # A missing sibling checkout must not turn a relative dependency into a system header.
            include_path = PureWindowsPath(target)
            resolved = None if include_path.anchor else resolve_local_include(repo_root, full_path, target)
            if include_path.anchor or (resolved is None and ".." in include_path.parts):
                violations.append(Violation(
                    code="INCLUDE_OUTSIDE_PROJECT",
                    path=rel.as_posix(),
                    detail=f"Include '{target}' must resolve within the standalone project.",
                ))
                continue
            if resolved is not None:
                local_graph[rel].append(resolved)
                if resolved not in local_graph:
                    local_graph[resolved] = []
                    external_includes[resolved] = []
                    file_modules[resolved] = classify_file(resolved)
            else:
                external_includes[rel].append(target)

    # Direct & transitive dependency checks.
    for rel in source_files:
        src_module, src_adapter = file_modules[rel]
        if src_module is None:
            continue

        visited: Set[Path] = set()
        stack: List[Tuple[Path, List[Path]]] = [(rel, [rel])]
        reported_pairs: Set[Tuple[str, str]] = set()

        while stack:
            current, chain = stack.pop()
            if current in visited:
                continue
            visited.add(current)

            # Check external headers (direct and transitive) for portable layers.
            if is_portable_source(rel, src_module):
                for ext in external_includes.get(current, []):
                    if is_forbidden_portable_header(ext):
                        key = ("FORBIDDEN_CORE_HEADER", ext.lower())
                        if key not in reported_pairs:
                            reported_pairs.add(key)
                            via = " -> ".join(p.as_posix() for p in chain)
                            violations.append(
                                Violation(
                                    code="FORBIDDEN_CORE_HEADER",
                                    path=rel.as_posix(),
                                    detail=f"{src_module} includes forbidden header '{ext}' via {via}",
                                )
                            )

            for dep in local_graph.get(current, []):
                dep_module, dep_adapter = file_modules.get(dep, (None, None))
                next_chain = chain + [dep]
                if (src_module == "Bootstrap" and is_portable_source(rel, src_module)
                        and (dep_module == "Adapters" or dep in CLIENT_ASSEMBLY_FILES)):
                    via = " -> ".join(p.as_posix() for p in next_chain)
                    violations.append(Violation(
                        code="FORBIDDEN_PORTABLE_ADAPTER", path=rel.as_posix(),
                        detail=f"Portable host cannot depend on client wiring via {via}",
                    ))
                    continue
                if dep_module is not None:
                    if dep_module != src_module:
                        allowed = ALLOWED_MODULE_DEPS.get(src_module, set())
                        if dep_module not in allowed:
                            key = ("FORBIDDEN_MODULE_DEPENDENCY", f"{src_module}->{dep_module}")
                            if key not in reported_pairs:
                                reported_pairs.add(key)
                                via = " -> ".join(p.as_posix() for p in next_chain)
                                violations.append(
                                    Violation(
                                        code="FORBIDDEN_MODULE_DEPENDENCY",
                                        path=rel.as_posix(),
                                        detail=f"{src_module} cannot depend on {dep_module} (via {via})",
                                    )
                                )
                    elif (
                        src_module == "Adapters"
                        and src_adapter is not None
                        and dep_adapter is not None
                        and src_adapter != dep_adapter
                    ):
                        key = ("ADAPTER_TO_ADAPTER_DEPENDENCY", f"{src_adapter}->{dep_adapter}")
                        if key not in reported_pairs:
                            reported_pairs.add(key)
                            via = " -> ".join(p.as_posix() for p in next_chain)
                            violations.append(
                                Violation(
                                    code="ADAPTER_TO_ADAPTER_DEPENDENCY",
                                    path=rel.as_posix(),
                                    detail=(
                                        f"adapter {src_adapter[0]}/{src_adapter[1]} cannot depend on "
                                        f"adapter {dep_adapter[0]}/{dep_adapter[1]} (via {via})"
                                    ),
                                )
                            )

                if dep not in visited:
                    stack.append((dep, next_chain))

    # Include cycle detection (3-color DFS).
    color: Dict[Path, int] = {node: 0 for node in local_graph}
    dfs_path: List[Path] = []
    reported_cycles: Set[Tuple[str, ...]] = set()

    def dfs(node: Path) -> None:
        color[node] = 1
        dfs_path.append(node)
        for neighbor in local_graph.get(node, []):
            state = color.get(neighbor, 0)
            if state == 1:
                idx = dfs_path.index(neighbor)
                cycle_nodes = dfs_path[idx:] + [neighbor]
                signature = tuple(sorted(p.as_posix() for p in cycle_nodes[:-1]))
                if signature not in reported_cycles:
                    reported_cycles.add(signature)
                    chain_str = " -> ".join(p.as_posix() for p in cycle_nodes)
                    violations.append(
                        Violation(
                            code="INCLUDE_CYCLE",
                            path=cycle_nodes[0].as_posix(),
                            detail=f"include cycle detected: {chain_str}",
                        )
                    )
            elif state == 0:
                dfs(neighbor)
        dfs_path.pop()
        color[node] = 2

    for node in sorted(local_graph.keys()):
        if color[node] == 0:
            dfs(node)

    # CMake boundary rules.
    violations.extend(check_cmake_rules(repo_root))

    return violations
