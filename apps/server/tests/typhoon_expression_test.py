"""Reopen native Samples and distinguish fitted velocity gain from the MIDI gate and wheel."""

import json
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

from typhoon_key_scaling_test import chunk, disk, run, wave_file


def exercise(cli, root):
    # sensitivity, endpoint, group volume, trigger, routes, expected sensitivity
    def mod(src, dest, high, low):
        return bytes((src, dest, 0, 0, high, low))

    wheel = mod(4, 7, 0, 100)
    pitch_lfo = mod(11, 0, 2, 0)
    cases = [
        (31, 96, 0, 254, [], 127),
        (32, 96, 0, 254, [wheel, pitch_lfo], 116),
        (32, 95, 0, 254, [], 0),
        (63, 109, 0, 254, [], 127),
        (30, 96, 0, 254, [], 0),
        (31, 96, 1, 254, [], 0),
        (32, 96, 0, 255, [], 0),
        (32, 96, 0, 254, [mod(0, 1, 0, 3)], 0),
        (32, 96, 0, 254, [mod(0, 0, 2, 0)], 0),
        (32, 96, 0, 254, [mod(3, 4, 0, 2)], 0),
        (32, 96, 0, 254, [b"?"], 0),
        (32, 96, 0, 254, [bytes(6)] * 9, 0),
        (63, 108, 0, 254, [], 0),
        (31, 96, 0, 254, [], 80),
        (32, 96, 0, 254, [], 80),
        (63, 109, 0, 254, [], 0),
    ]
    gates = {1: (1, 127), 13: (12, 127), 14: (0, 110), 15: (12, 110)}
    for sens, groups, expected in [
        (31, (7, 8, 9, 25, 50), 127),
        (32, (5, 6, 7, 8, 12, 14, 25, 50), 116),
        (31, (5, 6, 12, 14, 24, 26), 0),
        (32, (9, 13, 49, 51), 0),
    ]:
        for group in groups:
            cases.append((sens, 96, group, 254, [], expected))
    gates[len(cases)] = (12, 110)
    cases.extend(
        [
            (31, 96, 25, 254, [], 0),
            (63, 109, 25, 254, [], 0),
            (31, 96, 9, 254, [mod(3, 4, 0, 2)], 0),
            (32, 96, 5, 254, [mod(0, 0, 2, 0)], 0),
        ]
    )
    # An unrelated wheel/LFO route does not change the PBend range; a
    # second bend, held-only bend, fractional amount, or Freeze does.
    bends = {}
    for rows, expected in [
        *[([wheel, pitch_lfo, mod(5, 0, n, 0)], n) for n in (1, 2, 4, 12)],
        ([mod(5, 0, 12, 1)], None),
        ([mod(5, 0, 12, 0)] * 2, None),
        ([mod(6, 0, 12, 0)], None),
        ([bytes((5, 0, 1, 0, 12, 0))], None),
        ([mod(5, 0, 12, 0), mod(5, 1, 0, 4)], None),
        ([mod(5, 0, 3, 0)], None),
        ([mod(5, 0, 244, 0)], None),
    ]:
        bends[len(cases)] = expected
        cases.append((0, 96, 0, 254, rows, 0))
    wheel_rows = list(
        map(
            bytes.fromhex,
            (
                "0500000f0200",
                "0407000f0064",
                "0d07000f0000",
                "0b00000f0200",
                "0b01000f0000",
                "0205010f0000",
                "0004010f0000",
                "0c03000f0000",
            ),
        )
    )
    wheel_groups = {}
    for field, byte, mask in [
        ("none", 0, 0),
        ("lfo", 1, 1),
        ("lfo", 4, 1),
        ("trigger", 0, 1),
        ("bend", 0, 1),
        ("bend", 0, 12),
        ("bend", 0, 4),
        (1, 5, 100),
        (3, 4, 2),
        (1, 3, 1),
        (1, 2, 2),
        (5, 4, 1),
        ("short", 0, 0),
    ]:
        rows, lfo = wheel_rows.copy(), bytearray.fromhex("0000ff0003ff")
        if field == "lfo":
            lfo[byte] ^= mask
        if field == "bend":
            rows[0] = bytes((5, 0, 0, 15, mask, 0))
        if isinstance(field, int):
            changed = bytearray(rows[field])
            changed[byte] ^= mask
            rows[field] = bytes(changed)
        if field == "short":
            rows.pop()
        idx = len(cases)
        wheel_groups[idx] = (
            bytes(lfo),
            field == "none" or (field == "bend" and mask in (1, 12)),
        )
        cases.append((0, 96, 0, 255 if field == "trigger" else 254, rows, 0))
        if field != "trigger":
            bends[idx] = mask if field == "bend" else 2
    v = struct.pack(">I", 1)
    split = chunk(b"Splt", chunk(b"Wave", b"TONE".ljust(8, b"\0") + v + bytes(8)))
    voice = b"TYPV" + chunk(b"VInf", bytes(12) + v)
    for i, (sens, endpoint, level, trigger, routes, _) in enumerate(cases):
        parm = bytearray(64)
        low, high = gates.get(i, (0, 127))
        parm[:4] = bytes((i, i, low, high))
        parm[7:10] = bytes((level, sens, endpoint))
        parm[14] = trigger
        if i in wheel_groups:
            parm[28:34] = wheel_groups[i][0]
        voice += chunk(
            b"Grop",
            chunk(b"Parm", parm) + b"".join(chunk(b"Mod ", m) for m in routes) + split,
        )
    image, output = root / "expression.img", root / "converted.hds"
    image.write_bytes(
        disk(
            [
                ("TONE.A01", wave_file((60, 0, 127), True)),
                ("TOUCH.O01", chunk(b"FORM", voice)),
            ]
        )
    )
    options = dict(
        mode="HIERARCHY",
        volumeName="Expression",
        sizeBytes=8 * 1024**2,
        partitionCount=1,
        partitionIndex=0,
    )
    args = [
        cli,
        "convert",
        "--profile",
        "nuedge.typhoon-to-a-series.sfs",
        "--source",
        image,
        "--options",
        json.dumps(options),
    ]
    report = json.loads(run([*args, "--output", output], stdin="APPLY\n"))
    run([cli, "objects", output, "--strict", "-o", root / "objects"])
    objects = json.loads((root / "objects/objects.json").read_bytes())
    actions = {
        a["name"]: dict((d["label"], d["value"]) for d in a["details"])
        for a in report["actions"]
        if a["kind"] == "sample"
    }
    seen = set()
    default_controls = bytes.fromhex("4a04012047050120490b01e0480c01e00000000000000000")
    default_lfo = bytes.fromhex("01270001000000")
    with output.open("rb") as f:
        for obj in objects:
            if obj["object_type"] != "SBNK":
                continue
            f.seek(obj["payload_offset"])
            sample = f.read(obj["payload_size"])
            i = sample[0xE3] - 12
            seen.add(i)
            assert sample[0x11A:0x11C] == bytes(reversed(gates.get(i, (0, 127))))
            low, offset = (
                {31: (15, 22), 32: (13, 17), 63: (23, -12)}[cases[i][0]]
                if cases[i][-1] in (116, 127)
                else (0, 0)
            )
            assert sample[0x118:0x11A] == struct.pack("Bb", low, offset)
            assert sample[0x120] == cases[i][-1], (i, sample[0x120])
            assert ("Velocity sensitivity" in actions[obj["object_name"]]) == (cases[i][-1] != 0)
            if cases[i][-1]:
                assert actions[obj["object_name"]]["Velocity low limit"] == str(low)
                assert actions[obj["object_name"]]["Velocity offset"] == str(offset)
            bend = bends.get(i)
            assert sample[0xD3:0xD5] == bytes((0, bend if bend is not None else 2))
            assert actions[obj["object_name"]].get("Normal pitch bend range") == (
                None if bend is None else str(bend)
            )
            mapped = wheel_groups.get(i, (None, False))[1]
            controls = sample[0xA8:0xC0]
            lfo = sample[0x146:0x14D]
            if mapped:
                assert controls[16:20] == bytes((1, 1, 0, 11))
                assert lfo == bytes((1, 73, 0, 1, 0, 0, 0))
            assert ("Modulation wheel" in actions[obj["object_name"]]) == mapped
            if not mapped:
                assert controls == default_controls and lfo == default_lfo
            else:
                assert (
                    controls[:16] == default_controls[:16]
                    and controls[20:] == default_controls[20:]
                )
    assert seen == set(range(len(cases)))
    assert (
        sum(
            x["code"] == "typhoon.wheel-vibrato-approximation" and x["impact"] == "LOSS"
            for x in report["issues"]
        )
        == 1
    )
    assert (
        sum(
            x["code"] == "typhoon.velocity-approximation" and x["impact"] == "LOSS"
            for x in report["issues"]
        )
        == 1
    )
    assert (
        sum(
            x["code"] == "typhoon.velocity-unmapped" and x["impact"] == "LOSS"
            for x in report["issues"]
        )
        == 1
    )
    assert (
        sum(
            x["code"] == "typhoon.pitch-bend-approximation" and x["impact"] == "LOSS"
            for x in report["issues"]
        )
        == 1
    )


def unity_touch(cli, root):
    version = struct.pack(">I", 1)
    vinf = chunk(b"VInf", bytes(12) + version)

    def ref(name):
        return name.encode().ljust(8, b"\0") + version + bytes(8)

    opts = dict(
        mode="HIERARCHY",
        volumeName="TOUCH",
        partitionCount=1,
        partitionIndex=0,
        sizeBytes=8 * 1024**2,
    )
    for case in (
        "ok",
        "floppy",
        "bank-capacity",
        "strict",
        "no-owner",
        "shared-layer",
        "group-overlap",
        "entry-gain",
        "entry-output",
        "entry-key",
        "entry-transpose",
        "performance",
        "velocity-gate",
        "group-gain",
        "group-output",
        "fixed-pitch",
        "other-mod",
        "envelope",
        "filter",
        "split-option",
    ):
        g = bytearray.fromhex(
            "1860007f000103003f7fff003205fe0100000300000700007f7f7f7f0000ff0003ff"
        ) + bytearray(30)
        for what, pos in (
            ("velocity-gate", 2),
            ("group-gain", 7),
            ("group-output", 18),
            ("fixed-pitch", 6),
            ("filter", 10),
            ("envelope", 27),
        ):
            if case == what:
                g[pos] = 1 if pos != 2 else 72
        rows = [
            bytes.fromhex(r)
            for r in (
                "0500000f0200",
                "0407000f0064",
                "0d07000f0000",
                "0b00000f0200",
                "0b01000f0000",
                "0205010f0000",
                "0004010f0000",
                "0c03000f0000",
            )
        ]
        if case == "other-mod":
            rows[6] = bytes.fromhex("0004010f0100")
        split = chunk(
            b"Splt",
            (chunk(b"Parm", bytes(2)) if case == "split-option" else b"")
            + chunk(b"Wave", ref("TONE")),
        )
        suffix = b"".join(chunk(b"Mod ", r) for r in rows) + split
        parameters = (
            [bytes((key, key)) + g[2:] for key in range(24, 39)]
            if case == "bank-capacity"
            else [g] * (2 if case == "group-overlap" else 1)
        )
        groups = b"".join(chunk(b"Grop", chunk(b"Parm", parm) + suffix) for parm in parameters)
        files = [
            ("TONE.A01", wave_file((60, 0, 127), True)),
            (
                "VOICE.O01",
                chunk(
                    b"FORM",
                    b"TYPV" + vinf + groups,
                ),
            ),
        ]
        e = bytearray.fromhex("0000006c0000030000070200")
        for what, pos in (("entry-gain", 1), ("entry-output", 6), ("entry-key", 2)):
            if case == what:
                e[pos] = 1
        if case == "entry-transpose":
            e[4] = 12
        entry = chunk(b"Entr", chunk(b"Parm", e) + chunk(b"Voic", ref("VOICE")))
        perf = (
            b"TYPP"
            + vinf
            + chunk(
                b"Parm",
                bytes.fromhex("01ff0400" if case == "performance" else "00ff0400"),
            )
        )
        if case != "no-owner":
            files.append(("NORMAL.P01", chunk(b"FORM", perf + entry)))
        if case == "shared-layer":
            files.append(("SECOND.P01", chunk(b"FORM", perf + entry + entry)))
        image = root / (case + ".img")
        image.write_bytes(disk(files))
        args = [
            cli,
            "convert",
            "--profile",
            "nuedge.typhoon-to-a-series.floppy"
            if case == "floppy"
            else "nuedge.typhoon-to-a-series.sfs",
            "--source",
            image,
            "--options",
            json.dumps(dict(mode="HIERARCHY", volumeName="TOUCH") if case == "floppy" else opts),
        ]
        if case == "strict":
            args.append("--strict")
        result = subprocess.run(args, capture_output=True, text=True, timeout=20)
        rp = json.loads(result.stdout)
        assert rp["executable"] == (case != "strict"), (case, result.stderr)
        matches = [
            d["value"]
            for a in rp["actions"]
            if a["kind"] == "sample"
            for d in a["details"]
            if d["label"] == "Velocity sensitivity"
        ]
        expected = {
            "ok": [f"{s} (approximate)" for s in (123, 57, 57, 57, 57, 57, 23, 7, 96)],
            "floppy": ["127 (approximate)"],
            "bank-capacity": ["127 (approximate)"] * 15,
        }
        assert matches == expected.get(case, []), (
            case,
            matches,
        )
        code = (
            "typhoon.velocity-bands"
            if case == "ok"
            else (
                "typhoon.velocity-approximation"
                if case in ("floppy", "bank-capacity")
                else "typhoon.velocity-unmapped"
            )
        )
        assert any(i["code"] == code and i["impact"] == "LOSS" for i in rp["issues"]), case
        if case == "ok":
            verify_unity_bands(cli, root, args)
        if case == "strict":
            refused = root / "strict.hds"
            result = subprocess.run(
                [*args, "--output", refused],
                input="APPLY\n",
                capture_output=True,
                text=True,
                timeout=20,
            )
            assert result.returncode != 0 and not refused.exists()


def verify_unity_bands(cli, root, args):
    dest = root / "banded.hds"
    run([*args, "--output", dest], stdin="APPLY\n")
    catalog = root / "banded-catalog"
    run([cli, "objects", dest, "--strict", "-o", catalog])
    rows = json.loads((catalog / "objects.json").read_bytes())
    assert Counter(r["object_type"] for r in rows) == dict(PROG=1, SBAC=1, SMPL=1, SBNK=9)
    raw = dest.read_bytes()
    tuples, controls = [], set()
    fields = (0x11B, 0x11A, 0x116, 0x120, 0x118, 0x119)
    for r in rows:
        if r["object_type"] != "SBNK":
            continue
        i = r["payload_offset"]
        s = raw[i : i + r["payload_size"]]
        tuples.append(tuple(s[o] for o in fields))
        controls.add(bytes(b for o, b in enumerate(s[0xA0:0x164], 0xA0) if o not in fields))
    assert len(controls) == 1
    assert sorted(tuples) == [
        (1, 15, 30, 123, 2, 32),
        (16, 31, 32, 57, 18, 252),
        (32, 47, 45, 57, 34, 236),
        (48, 63, 64, 57, 50, 220),
        (64, 79, 90, 57, 66, 204),
        (80, 95, 127, 57, 82, 188),
        (96, 111, 127, 23, 99, 161),
        (112, 119, 127, 7, 0, 142),
        (120, 127, 127, 96, 0, 252),
    ]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="typhoon-expression-") as tmp:
        exercise(Path(sys.argv[1]).resolve(), Path(tmp))
        unity_touch(Path(sys.argv[1]).resolve(), Path(tmp))
