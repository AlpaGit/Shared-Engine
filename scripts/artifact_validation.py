"""Vérifie le format et les exports de la DLL distribuée."""

from pathlib import Path

import pefile

EXPECTED_VERSION_DLL_EXPORTS = (
    (1, "GetFileVersionInfoA"),
    (2, "GetFileVersionInfoByHandle"),
    (3, "GetFileVersionInfoExA"),
    (4, "GetFileVersionInfoExW"),
    (5, "GetFileVersionInfoSizeA"),
    (6, "GetFileVersionInfoSizeExA"),
    (7, "GetFileVersionInfoSizeExW"),
    (8, "GetFileVersionInfoSizeW"),
    (9, "GetFileVersionInfoW"),
    (10, "VerFindFileA"),
    (11, "VerFindFileW"),
    (12, "VerInstallFileA"),
    (13, "VerInstallFileW"),
    (14, "VerLanguageNameA"),
    (15, "VerLanguageNameW"),
    (16, "VerQueryValueA"),
    (17, "VerQueryValueW"),
)


def verify_standalone_version_dll_exports(dll_path: Path) -> None:
    """Vérifie les 17 exports Windows et le marqueur de compilation déterministe."""
    raw = dll_path.read_bytes()
    pe = pefile.PE(data=raw, fast_load=True)
    pe.parse_data_directories(directories=[0, 6])
    if not hasattr(pe, "DIRECTORY_ENTRY_EXPORT"):
        raise RuntimeError("version.dll n'a aucune table d'exports.")
    actual = tuple(
        (sym.ordinal, sym.name.decode("ascii") if sym.name else "")
        for sym in sorted(pe.DIRECTORY_ENTRY_EXPORT.symbols, key=lambda s: s.ordinal)
    )
    if actual != EXPECTED_VERSION_DLL_EXPORTS:
        raise RuntimeError(
            f"Exports inattendus dans version.dll: {actual!r} != {EXPECTED_VERSION_DLL_EXPORTS!r}"
        )
    debug_entries = getattr(pe, "DIRECTORY_ENTRY_DEBUG", [])
    debug_directory = pe.OPTIONAL_HEADER.DATA_DIRECTORY[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DEBUG"]]
    if debug_directory.Size or debug_directory.VirtualAddress:
        expected_size = sum(entry.struct.sizeof() for entry in debug_entries)
        if not debug_entries or debug_directory.Size != expected_size:
            raise RuntimeError("Répertoire de débogage inattendu dans version.dll.")
        ex_dll_chars_type = pefile.DEBUG_TYPE.get("IMAGE_DEBUG_TYPE_EX_DLLCHARACTERISTICS", 20)
        seen_types: set[int] = set()
        for debug_entry in debug_entries:
            entry = debug_entry.struct
            if entry.Type in seen_types:
                raise RuntimeError("Entrée de débogage dupliquée dans version.dll.")
            seen_types.add(entry.Type)
            if entry.Type == pefile.DEBUG_TYPE["IMAGE_DEBUG_TYPE_REPRO"]:
                if entry.SizeOfData != 36:
                    raise RuntimeError("Empreinte de compilation déterministe invalide dans version.dll.")
                marker = pe.get_data(entry.AddressOfRawData, entry.SizeOfData)
                if (len(marker) != 36 or int.from_bytes(marker[:4], "little") != 32
                        or pe.get_offset_from_rva(entry.AddressOfRawData) != entry.PointerToRawData):
                    raise RuntimeError("Empreinte de compilation déterministe invalide dans version.dll.")
            elif entry.Type == ex_dll_chars_type:
                if entry.SizeOfData != 4:
                    raise RuntimeError("Indicateur CETCOMPAT invalide dans version.dll.")
                flags = int.from_bytes(pe.get_data(entry.AddressOfRawData, 4), "little")
                if flags != 0x1 or pe.get_offset_from_rva(entry.AddressOfRawData) != entry.PointerToRawData:
                    raise RuntimeError("Indicateur CETCOMPAT inattendu dans version.dll.")
            else:
                raise RuntimeError("Seules l'empreinte de compilation déterministe et CETCOMPAT sont autorisées dans version.dll.")
