from __future__ import annotations

import json
import struct
import zipfile
from pathlib import Path

import pytest

import windows_signing_kit as kit

SAMPLE_COMMIT = "62a2f6399ddaf94979a8bdd87f44a03b522e7dc0"


def _minimal_pe(machine: int) -> bytes:
    buf = bytearray(256)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 60, 128)
    buf[128:132] = b"PE\0\0"
    struct.pack_into("<H", buf, 132, machine)
    return bytes(buf)


def _setup_fake_build(tmp_path: Path, *, arch: str, is_release: bool) -> dict[str, Path]:
    machine = kit.PE_MACHINES[arch]
    external = tmp_path / "external"
    nsis_dir = tmp_path / "target" / "release" / "nsis" / arch
    nsis_dir.mkdir(parents=True)
    (nsis_dir / "console.nsh").write_text("; console\n", encoding="utf-8")
    (nsis_dir / "English.nsh").write_text("; english\n", encoding="utf-8-sig")
    (nsis_dir / "nsis-output.exe").write_bytes(_minimal_pe(machine))

    plugin_dir = external / "tauri-plugins" / "x86-unicode"
    plugin_dir.mkdir(parents=True)
    (plugin_dir / "nsis_tauri_utils.dll").write_bytes(_minimal_pe(0x014C))

    hooks_dir = external / "src-tauri" / "windows"
    hooks_dir.mkdir(parents=True)
    (hooks_dir / "webview2-consent.nsh").write_text("; hook\n", encoding="utf-8")

    icons_dir = external / "src-tauri" / "icons"
    icons_dir.mkdir(parents=True)
    (icons_dir / "icon.ico").write_bytes(b"ICO")

    bins_dir = external / "bins"
    bins_dir.mkdir(parents=True)
    (bins_dir / "axkdeck.exe").write_bytes(_minimal_pe(machine))
    (bins_dir / "axklib-server.exe").write_bytes(_minimal_pe(machine))
    (bins_dir / "axklib_helper.exe").write_bytes(_minimal_pe(machine))

    res_dir = external / "resources"
    res_dir.mkdir(parents=True)
    (res_dir / "axkdeck.spdx.json").write_text("{}\n", encoding="utf-8")
    (res_dir / "LGPL-2.1-or-later.txt").write_text("LGPL\n", encoding="utf-8")

    nsi_text = "\n".join(
        [
            f'!addplugindir "{plugin_dir}"',
            '!include MUI2.nsh',
            f'!define TAURIDIR "{external / "src-tauri"}"',
            f'!include "{hooks_dir / "webview2-consent.nsh"}"',
            f'!define INSTALLERICON "{icons_dir / "icon.ico"}"',
            f'!define UNINSTALLERICON "{icons_dir / "icon.ico"}"',
            f'!define MAINBINARYSRCPATH "{bins_dir / "axkdeck.exe"}"',
            '!define OUTFILE "nsis-output.exe"',
            '!define UNINSTALLERSIGNCOMMAND ""',
            f'!include "{nsis_dir / "English.nsh"}"',
            '!include "console.nsh"',
            'OutFile "${OUTFILE}"',
            '!if "${UNINSTALLERSIGNCOMMAND}" != ""',
            "  !uninstfinalize '${UNINSTALLERSIGNCOMMAND}'",
            "!endif",
            'File "${MAINBINARYSRCPATH}"',
            f'File /a "/oname=axklib-server.exe" "{bins_dir / "axklib-server.exe"}"',
            f'File /a "/oname=axklib_helper.exe" "{bins_dir / "axklib_helper.exe"}"',
            f'File /a "/oname=licenses\\axkdeck.spdx.json" "{res_dir / "axkdeck.spdx.json"}"',
            f'File /a "/oname=licenses\\LGPL-2.1-or-later.txt" "{res_dir / "LGPL-2.1-or-later.txt"}"',
        ]
    )
    (nsis_dir / "installer.nsi").write_text(nsi_text + "\n", encoding="utf-8-sig")

    identity = "0.6.0" if is_release else "0.6.0-pre-62a2f63"
    cli_zip = tmp_path / f"axklib-cli-{identity}-windows-{arch}.zip"
    with zipfile.ZipFile(cli_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("bin/axklib.exe", _minimal_pe(machine))
        zf.writestr("LICENSE", "MPL-2.0\n")

    version_meta = tmp_path / "version_metadata.json"
    version_meta.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "semantic_version": "0.6.0" if is_release else "0.6.0-pre",
                "project_version": "0.6.0",
                "major": 0,
                "minor": 6,
                "patch": 0,
                "release_tag": "v0.6.0" if is_release else "",
                "is_release": is_release,
                "is_prerelease": not is_release,
            }
        ),
        encoding="utf-8",
    )
    pkg_base = tmp_path / "package_basename.txt"
    pkg_base.write_text(f"axklib-{identity}\n", encoding="utf-8")

    return {
        "nsis_dir": nsis_dir,
        "cli_zip": cli_zip,
        "version_meta": version_meta,
        "pkg_base": pkg_base,
        "output_dir": tmp_path / "out",
    }


@pytest.mark.parametrize("arch", ["x64", "arm64"])
def test_build_signing_kit_relocates_paths_and_records_manifest(tmp_path: Path, arch: str) -> None:
    paths = _setup_fake_build(tmp_path, arch=arch, is_release=True)
    result = kit.build_signing_kit(
        nsis_dir=paths["nsis_dir"],
        cli_zip=paths["cli_zip"],
        desktop_installer_name=f"axkdeck-0.6.0-windows-{arch}.exe",
        arch=arch,
        version_metadata_file=paths["version_meta"],
        package_basename_file=paths["pkg_base"],
        commit=SAMPLE_COMMIT,
        output_dir=paths["output_dir"],
    )

    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    assert manifest["schema"] == 1
    assert manifest["platform"] == f"windows-{arch}"
    assert manifest["identity"] == "0.6.0"
    assert manifest["sha"] == SAMPLE_COMMIT
    assert manifest["desktop_installer_name"] == f"axkdeck-0.6.0-windows-{arch}.exe"
    assert manifest["cli_archive_name"] == f"axklib-cli-0.6.0-windows-{arch}.zip"
    assert manifest["files"][result.nsis_kit_path.name] == kit.sha256_file(result.nsis_kit_path)
    assert manifest["files"][result.cli_archive_path.name] == kit.sha256_file(result.cli_archive_path)

    with zipfile.ZipFile(result.nsis_kit_path) as zf:
        names = set(zf.namelist())
        assert "installer.nsi" in names
        assert "nsis-output.exe" not in names
        assert "payload/axkdeck.exe" in names
        assert "payload/axklib-server.exe" in names
        assert "payload/axklib_helper.exe" in names
        assert "resources/licenses/axkdeck.spdx.json" in names
        assert "hooks/webview2-consent.nsh" in names
        assert "assets/icon.ico" in names
        assert "plugins/plugin-0/nsis_tauri_utils.dll" in names

        nsi = zf.read("installer.nsi").decode("utf-8-sig")
        assert str(tmp_path) not in nsi
        assert '!addplugindir "plugins\\plugin-0"' in nsi
        assert '!include "hooks\\webview2-consent.nsh"' in nsi
        assert '!include "English.nsh"' in nsi
        assert '!define MAINBINARYSRCPATH "payload\\axkdeck.exe"' in nsi
        assert 'File /a "/oname=axklib-server.exe" "payload\\axklib-server.exe"' in nsi
        assert 'File /a "/oname=axklib_helper.exe" "payload\\axklib_helper.exe"' in nsi
        assert 'File /a "/oname=licenses\\axkdeck.spdx.json" "resources\\licenses\\axkdeck.spdx.json"' in nsi

        rebuild = json.loads(zf.read("nsis-rebuild.json").decode("utf-8"))
        assert rebuild["architecture"] == arch
        assert rebuild["payload_exes"] == [
            "payload/axkdeck.exe",
            "payload/axklib-server.exe",
            "payload/axklib_helper.exe",
        ]
        assert rebuild["plugin_dlls"] == ["plugins/plugin-0/nsis_tauri_utils.dll"]


def test_build_signing_kit_rejects_unrelocated_windows_path(tmp_path: Path) -> None:
    paths = _setup_fake_build(tmp_path, arch="x64", is_release=False)
    nsi_path = paths["nsis_dir"] / "installer.nsi"
    nsi_path.write_text(
        nsi_path.read_text(encoding="utf-8-sig") + '\n!define UNKNOWN_PATH "C:\\runner\\secret.bin"\n',
        encoding="utf-8-sig",
    )
    with pytest.raises(ValueError, match="unrelocated absolute path"):
        kit.build_signing_kit(
            nsis_dir=paths["nsis_dir"],
            cli_zip=paths["cli_zip"],
            desktop_installer_name="axkdeck-0.6.0-pre-62a2f63-windows-x64.exe",
            arch="x64",
            version_metadata_file=paths["version_meta"],
            package_basename_file=paths["pkg_base"],
            commit=SAMPLE_COMMIT,
            output_dir=paths["output_dir"],
        )


def test_build_signing_kit_rejects_wrong_pe_architecture(tmp_path: Path) -> None:
    paths = _setup_fake_build(tmp_path, arch="arm64", is_release=True)
    # Replace bin/axklib.exe with an x64 PE inside the arm64 CLI zip.
    with zipfile.ZipFile(paths["cli_zip"], "w") as zf:
        zf.writestr("bin/axklib.exe", _minimal_pe(kit.PE_MACHINES["x64"]))
    with pytest.raises(ValueError, match="PE architecture mismatch"):
        kit.build_signing_kit(
            nsis_dir=paths["nsis_dir"],
            cli_zip=paths["cli_zip"],
            desktop_installer_name="axkdeck-0.6.0-windows-arm64.exe",
            arch="arm64",
            version_metadata_file=paths["version_meta"],
            package_basename_file=paths["pkg_base"],
            commit=SAMPLE_COMMIT,
            output_dir=paths["output_dir"],
        )
