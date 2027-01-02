"""Package a self-contained Windows NSIS signing kit for offline/local code signing.

Relocates Tauri's generated ``installer.nsi`` and all referenced binaries, hooks,
icons, plugins, and resource files into a portable relative-path ZIP alongside the
matching Windows CLI archive and a SHA-256 ``build-manifest.json``.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import struct
import tempfile
import zipfile
from dataclasses import dataclass
from pathlib import Path, PurePosixPath, PureWindowsPath

import release_metadata
import version_metadata

SUPPORTED_ARCHS = ("x64", "arm64")
PE_MACHINES = {"x64": 0x8664, "arm64": 0xAA64}
REQUIRED_PAYLOAD_EXES = ("payload/axkdeck.exe", "payload/axklib-server.exe", "payload/axklib_helper.exe")

_ADDPLUGINDIR_RE = re.compile(r'^(\s*!addplugindir\s+")([^"]+)(".*)$', re.IGNORECASE)
_INCLUDE_RE = re.compile(r'^(\s*!include\s+")([^"]+)(".*)$', re.IGNORECASE)
_DEFINE_RE = re.compile(r'^(\s*!define\s+([A-Za-z0-9_]+)\s+")([^"]*)(".*)$', re.IGNORECASE)
_FILE_ONAME_RE = re.compile(
    r'^(\s*File\s+(?:/a\s+)?"/oname=([^"]+)"\s+")([^"]+)(".*)$', re.IGNORECASE
)
_WINDOWS_ABS_RE = re.compile(r'(?:^|["\s=])(?:[A-Za-z]:[\\/]|\\\\[^\\])')
_SHA40_RE = re.compile(r"^[0-9a-fA-F]{40}$")

_ASSET_DEFINES = frozenset(
    {
        "INSTALLERICON",
        "UNINSTALLERICON",
        "SIDEBARIMAGE",
        "HEADERIMAGE",
        "UNINSTALLERHEADERIMAGE",
        "LICENSE",
        "WEBVIEW2BOOTSTRAPPERPATH",
        "WEBVIEW2INSTALLERPATH",
    }
)


@dataclass(frozen=True)
class SigningKitResult:
    output_dir: Path
    manifest_path: Path
    nsis_kit_path: Path
    cli_archive_path: Path


def sha256_file(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read_pe_machine_bytes(header_bytes: bytes, label: str) -> int:
    if len(header_bytes) < 64 or header_bytes[:2] != b"MZ":
        raise ValueError(f"invalid PE executable (missing MZ header): {label}")
    pe_offset = struct.unpack("<I", header_bytes[60:64])[0]
    if len(header_bytes) < pe_offset + 6:
        raise ValueError(f"truncated PE header: {label}")
    if header_bytes[pe_offset : pe_offset + 4] != b"PE\0\0":
        raise ValueError(f"invalid PE signature: {label}")
    return int(struct.unpack("<H", header_bytes[pe_offset + 4 : pe_offset + 6])[0])


def verify_pe_file(path: Path, arch: str) -> None:
    expected = PE_MACHINES[arch]
    with path.open("rb") as stream:
        head = stream.read(4096)
    if len(head) >= 64:
        pe_offset = struct.unpack("<I", head[60:64])[0]
        if pe_offset + 6 > len(head):
            with path.open("rb") as stream:
                head = stream.read(pe_offset + 6)
    actual = read_pe_machine_bytes(head, str(path))
    if actual != expected:
        raise ValueError(
            f"PE architecture mismatch for {path}: expected {arch} (0x{expected:04X}), "
            f"found 0x{actual:04X}"
        )


def verify_cli_zip(cli_zip: Path, arch: str) -> None:
    if not cli_zip.is_file():
        raise ValueError(f"CLI archive does not exist: {cli_zip}")
    expected = PE_MACHINES[arch]
    with zipfile.ZipFile(cli_zip) as archive:
        if "bin/axklib.exe" not in archive.namelist():
            raise ValueError(f"CLI archive is missing bin/axklib.exe: {cli_zip}")
        with archive.open("bin/axklib.exe") as member:
            head = member.read(4096)
        if len(head) >= 64:
            pe_offset = struct.unpack("<I", head[60:64])[0]
            if pe_offset + 6 > len(head):
                with archive.open("bin/axklib.exe") as member:
                    head = member.read(pe_offset + 6)
    actual = read_pe_machine_bytes(head, f"{cli_zip.name}:bin/axklib.exe")
    if actual != expected:
        raise ValueError(
            f"PE architecture mismatch for {cli_zip.name}:bin/axklib.exe: "
            f"expected {arch} (0x{expected:04X}), found 0x{actual:04X}"
        )


def _is_external_abs_path(raw: str) -> bool:
    if not raw or "${" in raw:
        return False
    return bool(re.match(r"^(?:[A-Za-z]:[\\/]|\\\\|/)", raw))


def _resolve_nsi_path(raw: str, *, base_dir: Path) -> Path:
    stripped = raw
    if stripped.startswith("\\\\?\\"):
        stripped = stripped[4:]
    candidate = Path(stripped)
    if candidate.exists():
        return candidate.resolve()
    posix_candidate = Path(stripped.replace("\\", "/"))
    if posix_candidate.exists():
        return posix_candidate.resolve()
    rel_candidate = base_dir / stripped.replace("\\", "/")
    if rel_candidate.exists():
        return rel_candidate.resolve()
    raise ValueError(f"referenced NSIS input path does not exist: {raw!r}")


def _to_nsis_rel(rel: PurePosixPath) -> str:
    return str(PureWindowsPath(*rel.parts))


def _normalize_oname(raw: str) -> PurePosixPath:
    normalized = raw.replace("\\", "/").lstrip("/")
    rel = PurePosixPath(normalized)
    if not normalized or rel.is_absolute() or ".." in rel.parts:
        raise ValueError(f"unsafe NSIS /oname path: {raw!r}")
    return rel


def _unique_rel_file(dest_root: Path, subdir: str, source: Path, seen: dict[Path, PurePosixPath]) -> PurePosixPath:
    resolved = source.resolve()
    if resolved in seen:
        return seen[resolved]
    base_name = resolved.name
    candidate_rel = PurePosixPath(subdir) / base_name
    index = 1
    while (dest_root / candidate_rel).exists():
        candidate_rel = PurePosixPath(subdir) / f"{index}-{base_name}"
        index += 1
    dest_file = dest_root / candidate_rel
    dest_file.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(resolved, dest_file)
    seen[resolved] = candidate_rel
    return candidate_rel


def _copy_plugin_dir(
    dest_root: Path,
    source_dir: Path,
    plugin_dirs_seen: dict[Path, PurePosixPath],
    plugin_dlls: list[str],
) -> PurePosixPath:
    resolved = source_dir.resolve()
    if resolved in plugin_dirs_seen:
        return plugin_dirs_seen[resolved]
    rel = PurePosixPath("plugins") / f"plugin-{len(plugin_dirs_seen)}"
    target = dest_root / rel
    shutil.copytree(resolved, target)
    for item in sorted(target.rglob("*")):
        if item.is_file() and item.suffix.lower() == ".dll":
            plugin_dlls.append(item.relative_to(dest_root).as_posix())
    plugin_dirs_seen[resolved] = rel
    return rel


def _relocate_installer_nsi(
    nsis_source_dir: Path,
    stage_dir: Path,
) -> tuple[list[str], list[str], str]:
    """Copy *nsis_source_dir* into *stage_dir* and rewrite all external paths to relative paths."""
    nsis_source_resolved = nsis_source_dir.resolve()
    installer_nsi = nsis_source_resolved / "installer.nsi"
    if not installer_nsi.is_file():
        raise ValueError(f"missing Tauri-generated installer.nsi in {nsis_source_dir}")

    stage_dir.mkdir(parents=True, exist_ok=True)
    for entry in sorted(nsis_source_resolved.iterdir()):
        if entry.name.lower() == "nsis-output.exe":
            continue
        dest = stage_dir / entry.name
        if entry.is_dir():
            shutil.copytree(entry, dest)
        elif entry.is_file():
            shutil.copy2(entry, dest)

    raw_text = installer_nsi.read_text(encoding="utf-8-sig")
    lines = raw_text.splitlines()

    rewritten: list[str] = []
    copied_files: dict[Path, PurePosixPath] = {}
    plugin_dirs_seen: dict[Path, PurePosixPath] = {}
    payload_exes: list[str] = []
    plugin_dlls: list[str] = []
    out_file = "nsis-output.exe"
    has_uninstaller_sign_define = False

    for line in lines:
        stripped = line.lstrip()
        if stripped.startswith(";") or stripped.startswith("#"):
            rewritten.append(line)
            continue

        plug_match = _ADDPLUGINDIR_RE.match(line)
        if plug_match and _is_external_abs_path(plug_match.group(2)):
            src_dir = _resolve_nsi_path(plug_match.group(2), base_dir=nsis_source_resolved)
            if not src_dir.is_dir():
                raise ValueError(f"NSIS plugin path is not a directory: {src_dir}")
            rel_dir = _copy_plugin_dir(stage_dir, src_dir, plugin_dirs_seen, plugin_dlls)
            rewritten.append(f"{plug_match.group(1)}{_to_nsis_rel(rel_dir)}{plug_match.group(3)}")
            continue

        inc_match = _INCLUDE_RE.match(line)
        if inc_match and _is_external_abs_path(inc_match.group(2)):
            src_file = _resolve_nsi_path(inc_match.group(2), base_dir=nsis_source_resolved)
            if src_file.is_relative_to(nsis_source_resolved):
                rel_inc = PurePosixPath(src_file.relative_to(nsis_source_resolved).as_posix())
            else:
                rel_inc = _unique_rel_file(stage_dir, "hooks", src_file, copied_files)
            rewritten.append(f"{inc_match.group(1)}{_to_nsis_rel(rel_inc)}{inc_match.group(3)}")
            continue

        def_match = _DEFINE_RE.match(line)
        if def_match:
            name = def_match.group(2).upper()
            value = def_match.group(3)
            if name == "OUTFILE" and value:
                out_file = value
                rewritten.append(line)
                continue
            if name == "UNINSTALLERSIGNCOMMAND":
                has_uninstaller_sign_define = True
                rewritten.append(line)
                continue
            if name == "TAURIDIR":
                rewritten.append(f"{def_match.group(1)}.{def_match.group(4)}")
                continue
            if name == "MAINBINARYSRCPATH" and value:
                src_bin = _resolve_nsi_path(value, base_dir=nsis_source_resolved)
                rel_bin = PurePosixPath("payload") / src_bin.name
                dest_bin = stage_dir / rel_bin
                dest_bin.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src_bin, dest_bin)
                payload_exes.append(rel_bin.as_posix())
                rewritten.append(f"{def_match.group(1)}{_to_nsis_rel(rel_bin)}{def_match.group(4)}")
                continue
            if name == "ADDITIONALPLUGINSPATH" and _is_external_abs_path(value):
                src_dir = _resolve_nsi_path(value, base_dir=nsis_source_resolved)
                rel_dir = _copy_plugin_dir(stage_dir, src_dir, plugin_dirs_seen, plugin_dlls)
                rewritten.append(f"{def_match.group(1)}{_to_nsis_rel(rel_dir)}{def_match.group(4)}")
                continue
            if name in _ASSET_DEFINES and _is_external_abs_path(value):
                src_asset = _resolve_nsi_path(value, base_dir=nsis_source_resolved)
                rel_asset = _unique_rel_file(stage_dir, "assets", src_asset, copied_files)
                rewritten.append(
                    f"{def_match.group(1)}{_to_nsis_rel(rel_asset)}{def_match.group(4)}"
                )
                continue

        file_match = _FILE_ONAME_RE.match(line)
        if file_match and _is_external_abs_path(file_match.group(3)):
            oname_rel = _normalize_oname(file_match.group(2))
            src_file = _resolve_nsi_path(file_match.group(3), base_dir=nsis_source_resolved)
            bucket = "payload" if oname_rel.suffix.lower() in {".exe", ".dll"} else "resources"
            dest_rel = PurePosixPath(bucket) / oname_rel
            dest_path = stage_dir / dest_rel
            dest_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_file, dest_path)
            if oname_rel.suffix.lower() == ".exe":
                payload_exes.append(dest_rel.as_posix())
            rewritten.append(f"{file_match.group(1)}{_to_nsis_rel(dest_rel)}{file_match.group(4)}")
            continue

        rewritten.append(line)

    if not has_uninstaller_sign_define:
        raise ValueError("installer.nsi is missing UNINSTALLERSIGNCOMMAND define")

    for line_no, line in enumerate(rewritten, start=1):
        stripped = line.lstrip()
        if stripped.startswith(";") or stripped.startswith("#"):
            continue
        if _WINDOWS_ABS_RE.search(line):
            raise ValueError(
                f"unrelocated absolute path remained in installer.nsi:{line_no}: {line.strip()}"
            )

    staged_nsi = stage_dir / "installer.nsi"
    staged_nsi.write_text("\n".join(rewritten) + "\n", encoding="utf-8-sig", newline="\n")
    return sorted(set(payload_exes)), sorted(set(plugin_dlls)), out_file


def build_signing_kit(
    *,
    nsis_dir: Path,
    cli_zip: Path,
    desktop_installer_name: str,
    arch: str,
    version_metadata_file: Path,
    package_basename_file: Path,
    commit: str,
    output_dir: Path,
) -> SigningKitResult:
    if arch not in SUPPORTED_ARCHS:
        raise ValueError(f"unsupported Windows architecture: {arch!r}")
    if not _SHA40_RE.fullmatch(commit):
        raise ValueError(f"commit must be a 40-character hex SHA, got {commit!r}")
    if Path(desktop_installer_name).name != desktop_installer_name or not desktop_installer_name.endswith(
        f"-windows-{arch}.exe"
    ):
        raise ValueError(f"unexpected desktop installer filename: {desktop_installer_name!r}")

    version = version_metadata.read(version_metadata_file)
    package_basename = release_metadata.read_package_basename(package_basename_file)
    source_identity = package_basename.removeprefix("axklib-")
    identity = version.semantic_version if version.is_release else source_identity

    verify_cli_zip(cli_zip, arch)

    output_dir.mkdir(parents=True, exist_ok=True)
    nsis_kit_name = f"axklib-{identity}-windows-{arch}-nsis-kit.zip"
    nsis_kit_path = output_dir / nsis_kit_name
    cli_archive_path = output_dir / cli_zip.name

    with tempfile.TemporaryDirectory(prefix=f"axklib-nsis-kit-{arch}-") as tmp:
        stage_dir = Path(tmp) / "nsis"
        payload_exes, plugin_dlls, out_file = _relocate_installer_nsi(nsis_dir, stage_dir)
        missing_exes = [exe for exe in REQUIRED_PAYLOAD_EXES if exe not in payload_exes]
        if missing_exes:
            raise ValueError(
                f"NSIS signing kit is missing required payload executable(s): {missing_exes}"
            )
        for rel_exe in payload_exes:
            verify_pe_file(stage_dir / rel_exe, arch)

        rebuild_meta = {
            "schema": 1,
            "architecture": arch,
            "identity": identity,
            "semantic_version": version.semantic_version,
            "desktop_installer_name": desktop_installer_name,
            "cli_archive_name": cli_zip.name,
            "nsis_script": "installer.nsi",
            "out_file": out_file,
            "payload_exes": payload_exes,
            "plugin_dlls": plugin_dlls,
        }
        (stage_dir / "nsis-rebuild.json").write_text(
            json.dumps(rebuild_meta, indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
            newline="\n",
        )

        with zipfile.ZipFile(nsis_kit_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for item in sorted(stage_dir.rglob("*")):
                if item.is_file():
                    archive.write(item, item.relative_to(stage_dir).as_posix())

    if cli_zip.resolve() != cli_archive_path.resolve():
        shutil.copy2(cli_zip, cli_archive_path)

    manifest = {
        "schema": 1,
        "platform": f"windows-{arch}",
        "debug": False,
        "identity": identity,
        "semantic_version": version.semantic_version,
        "sha": commit.lower(),
        "desktop_installer_name": desktop_installer_name,
        "cli_archive_name": cli_archive_path.name,
        "nsis_kit_name": nsis_kit_path.name,
        "files": {
            nsis_kit_path.name: sha256_file(nsis_kit_path),
            cli_archive_path.name: sha256_file(cli_archive_path),
        },
    }
    manifest_path = output_dir / "build-manifest.json"
    manifest_path.write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    return SigningKitResult(
        output_dir=output_dir,
        manifest_path=manifest_path,
        nsis_kit_path=nsis_kit_path,
        cli_archive_path=cli_archive_path,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nsis-dir", type=Path, required=True)
    parser.add_argument("--cli-zip", type=Path, required=True)
    parser.add_argument("--desktop-installer-name", required=True)
    parser.add_argument("--arch", choices=SUPPORTED_ARCHS, required=True)
    parser.add_argument("--version-metadata-file", type=Path, required=True)
    parser.add_argument("--package-basename-file", type=Path, required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args(argv)
    result = build_signing_kit(
        nsis_dir=args.nsis_dir,
        cli_zip=args.cli_zip,
        desktop_installer_name=args.desktop_installer_name,
        arch=args.arch,
        version_metadata_file=args.version_metadata_file,
        package_basename_file=args.package_basename_file,
        commit=args.commit,
        output_dir=args.output_dir,
    )
    print(
        json.dumps(
            {
                "manifest": str(result.manifest_path),
                "nsis_kit": str(result.nsis_kit_path),
                "cli_archive": str(result.cli_archive_path),
            },
            sort_keys=True,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
