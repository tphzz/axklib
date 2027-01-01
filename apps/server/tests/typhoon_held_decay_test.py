"""Check the held Group decay in the conversion report and reopened A-series Samples."""

import json
from pathlib import Path
import struct
import sys
import tempfile

from typhoon_key_scaling_test import chunk, disk, run, wave_file


RELEASE_LUT = {
    32 + i: dial
    for i, dial in enumerate(
        (
            33, 34, 35, 37, 38, 39, 40, 41, 42, 42, 43, 45, 46, 46, 48, 49, 49,
            50, 52, 52, 54, 55, 56, 56, 56, 58, 59, 60, 61, 63, 64, 64, 64, 66,
            67, 68, 69, 70, 71, 72, 72, 73, 74, 74, 75, 76, 76, 77, 77,
        )
    )
}


def exercise(cli, root, release_witness=False, unlooped_witness=False):
    cases = []

    def add(d2, expected=None, trigger=254, loop=True, **edits):
        envelope = dict(l1=0, l2=63, attack=127, d1=13, d2=d2, release=45)
        cases.append((bytes((envelope | edits).values()), expected, trigger, loop))

    for d2, rate in [
        (19, 21),
        (26, 27),
        (37, 39),
        (38, 40),
        (39, 41),
        (40, 41),
        (53, 55),
        (54, 56),
        (56, 57),
    ]:
        add(d2, rate)
    for d2 in (18, 20, 25, 27, 55, 57, 127):
        add(d2)
    for other in [
        dict(l1=1),
        dict(l2=62),
        dict(attack=126),
        dict(d1=12),
        dict(release=46),
        dict(trigger=255),
        dict(loop=False),
    ]:
        add(26, **other)
    for release in (40, 50, 56, 51, 63, 65):
        add(20, release=release)
    add(127, release=64, l2=0)
    # A partial two-stage fall has a bounded one-stage approximation.
    for trigger, loop in ((254, True), (255, True), (254, False)):
        add(
            51,
            24 if trigger == 254 and loop else None,
            release=64,
            l1=25,
            d1=23,
            trigger=trigger,
            loop=loop,
        )
    for d1, d2, expected in (
        (22, 36, 24),
        (22, 38, 24),
        (23, 45, 24),
        (24, 38, 26),
        (26, 38, 28),
        (27, 38, 28),
        (28, 127, 28),
        (31, 127, 36),
        (33, 127, 36),
        (31, 38, None),
        (25, 38, None),
    ):
        add(d2, expected, release=64, l1=25, d1=d1)
    for override in (dict(l1=24), dict(l2=62), dict(attack=126), dict(release=65)):
        add(51, **(dict(l1=25, d1=23, release=64) | override))
    for attack, l1, l2, loop in [(24, 0, 0, True), (24, 8, 0, True), (24, 0, 0, False)]:
        add(20, attack=attack, l1=l1, l2=l2, loop=loop)

    mods = {}
    if release_witness:
        cases.clear()
        for release in (31, 32, 38, 41, 51, 67, 77, 80, 81):
            add(127, release=release, l2=0)
        for edit in (
            dict(l1=3),
            dict(l2=3),
            dict(attack=126),
            dict(loop=False),
            dict(trigger=255),
        ):
            add(127, **(dict(release=54, l2=0) | edit))
        for mod in (bytes((4, 5, 0, 0, 1, 0)), b"?"):
            mods[len(cases)] = chunk(b"Mod ", mod)
            add(127, release=41, l2=0)
        moving = dict(d1=127, release=41)
        add(37, 39, **moving)
        for edit in (
            dict(l1=1),
            dict(l2=62),
            dict(attack=126),
            dict(d1=126),
            dict(release=42),
            dict(loop=False),
            dict(trigger=255),
        ):
            add(37, **(moving | edit))
        for d2 in (36, 38):
            add(d2, **moving)
        for mod in (bytes((4, 5, 0, 0, 1, 0)), b"?"):
            mods[len(cases)] = chunk(b"Mod ", mod)
            add(37, **moving)
        rising = dict(l1=0, l2=0, attack=32, d1=127, release=51)
        for edit in (
            {},
            dict(l1=1),
            dict(l2=1),
            dict(attack=33),
            dict(d1=126),
            dict(release=52),
            dict(trigger=255),
            dict(loop=False),
        ):
            add(127, **(rising | edit))
        add(126, **rising)
        for mod in (bytes((4, 5, 0, 0, 1, 0)), b"?"):
            mods[len(cases)] = chunk(b"Mod ", mod)
            add(127, **rising)
        steady_51 = dict(l1=0, l2=0, attack=127, d1=127, release=51)
        for edit in (
            {},
            dict(l1=1),
            dict(l2=1),
            dict(attack=126),
            dict(d1=126),
            dict(loop=False),
            dict(trigger=255),
        ):
            add(127, **(steady_51 | edit))
        add(126, **steady_51)
        for mod in (bytes((4, 5, 0, 0, 1, 0)), b"?"):
            mods[len(cases)] = chunk(b"Mod ", mod)
            add(127, **steady_51)
        for attack in (57, 58, 59):
            add(127, **(rising | dict(attack=attack)))
        add(126, **(rising | dict(attack=58)))
        mods[len(cases)] = chunk(b"Mod ", b"?")
        add(127, **(rising | dict(attack=58)))
    if unlooped_witness:
        cases.clear()
        unlooped = dict(l1=0, l2=0, attack=127, d1=127, loop=False)
        for release in (31, 32, 41, 45, 46, 51, 54, 56, 64, 77, 80, 81):
            add(127, release=release, **unlooped)
        for rate in (41, 51):
            for edit in (
                dict(l1=1),
                dict(l2=1),
                dict(attack=126),
                dict(d1=126),
                dict(trigger=255),
            ):
                add(127, release=rate, **(unlooped | edit))
            add(126, release=rate, **unlooped)
            for mod in (bytes((4, 5, 0, 0, 1, 0)), b"?"):
                mods[len(cases)] = chunk(b"Mod ", mod)
                add(127, release=rate, **unlooped)
    version = struct.pack(">I", 1)
    voice = b"TYPV" + chunk(b"VInf", bytes(12) + version)
    for i, (envelope, _, trigger, loop) in enumerate(cases):
        parm = bytearray(64)
        parm[:4] = bytes((2 * i, 2 * i + 1, 0, 127))
        parm[14] = trigger
        parm[22:28] = envelope
        name = b"LOOP" if loop else b"PLAIN"
        ref = chunk(b"Wave", name.ljust(8, b"\0") + version + bytes(8))
        voice += chunk(
            b"Grop",
            chunk(b"Parm", parm)
            + mods.get(i, b"")
            + chunk(b"Splt", ref)
            + chunk(b"Splt", chunk(b"Parm", bytes((2 * i + 1, 0))) + ref),
        )
    source, output = root / "inputs.img", root / "converted.hds"
    source.write_bytes(
        disk(
            [
                ("LOOP.A01", wave_file((60, 0, 127), True)),
                ("PLAIN.A01", wave_file((60, 0, 127), False)),
                ("DECAY.O01", chunk(b"FORM", voice)),
            ]
        )
    )
    args = [
        cli,
        "convert",
        "--profile",
        "nuedge.typhoon-to-a-series.sfs",
        "--source",
        source,
        "--options",
        json.dumps(
            dict(
                mode="HIERARCHY",
                volumeName="Decay",
                sizeBytes=8 * 1024**2,
                partitionCount=1,
                partitionIndex=0,
            )
        ),
    ]
    report = json.loads(run([*args, "--output", output], stdin="APPLY\n"))
    run([cli, "objects", output, "--strict", "-o", root / "objects"])
    catalog = json.loads((root / "objects/objects.json").read_bytes())
    actions = {
        a["name"]: {d["label"]: d["value"] for d in a["details"]}
        for a in report["actions"]
        if a["kind"] == "sample"
    }
    seen = set()
    with output.open("rb") as f:
        for obj in catalog:
            if obj["object_type"] != "SBNK":
                continue
            f.seek(obj["payload_offset"])
            payload = f.read(obj["payload_size"])
            key = payload[0xE3]
            i = (key - 12) // 2
            envelope, rate, trigger, loop = cases[i]
            normal = loop and trigger == 254
            attack = 24 if normal and envelope[:3] == bytes([0, 0, 24]) else None
            if normal and envelope == bytes((0, 0, 32, 127, 127, 51)) and i not in mods:
                attack = 32
            if normal and envelope == bytes((0, 0, 58, 127, 127, 51)) and i not in mods:
                attack = 56
            release = None
            if normal and i not in mods:
                release = RELEASE_LUT.get(envelope[5])
            if (
                not loop
                and trigger == 254
                and envelope[:5] == bytes((0, 0, 127, 127, 127))
                and i not in mods
            ):
                release = RELEASE_LUT.get(envelope[5])
            if (
                normal
                and envelope == bytes((0, 63, 127, 127, 37, 41))
                and i not in mods
            ):
                release = 42
            if attack in (32, 56):
                release = 52
            actual = payload[
                0x13C:0x142
            ]  # Attack, Decay, Release, two native defaults, Sustain.
            wanted = bytes(
                (
                    attack if attack is not None else 127,
                    rate if rate is not None else 127,
                    release if release is not None else 126,
                    8,
                    127,
                    0 if rate is not None else 127,
                )
            )
            assert actual == wanted, (key, actual.hex(), wanted.hex())
            details = actions[obj["object_name"]]
            assert details.get("AEG Release Rate") == (
                str(release) if release is not None else None
            )
            assert details.get("AEG Attack Rate (mode 0)") == (
                str(attack) if attack is not None else None
            )
            assert details.get("AEG Decay Rate") == (
                str(rate) if rate is not None else None
            )
            assert details.get("AEG Sustain Level") == (
                "0" if rate is not None else None
            )
            seen.add(key)
    assert seen == set(range(12, 12 + 2 * len(cases)))
    assert any(
        i["code"] == "typhoon.voice-controls" and i["impact"] == "LOSS"
        for i in report["issues"]
    )
    expected_issue = (
        "typhoon.release-unmapped"
        if release_witness
        else "typhoon.held-stage-approximation"
    )
    if not unlooped_witness:
        assert any(
            i["code"] == expected_issue and i["impact"] == "LOSS"
            for i in report["issues"]
        )
    if release_witness:
        assert any(
            i["code"] == "typhoon.rising-envelope-approximation"
            and i["impact"] == "LOSS"
            for i in report["issues"]
        )


def exercise_release_sweep(cli, root):
    rates = list(range(32, 81))
    dials = [RELEASE_LUT[r] for r in rates]
    assert dials == sorted(dials), "Typhoon release LUT must be monotone non-decreasing"
    version = struct.pack(">I", 1)
    voice = b"TYPV" + chunk(b"VInf", bytes(12) + version)
    for i, r in enumerate(rates):
        parm = bytearray(64)
        parm[:4] = bytes((2 * i, 2 * i + 1, 0, 127))
        parm[14] = 254
        parm[22:28] = bytes((0, 0, 127, 127, 127, r))
        ref = chunk(b"Wave", b"LOOP".ljust(8, b"\0") + version + bytes(8))
        voice += chunk(
            b"Grop",
            chunk(b"Parm", parm)
            + chunk(b"Splt", ref)
            + chunk(b"Splt", chunk(b"Parm", bytes((2 * i + 1, 0))) + ref),
        )
    source, output = root / "sweep.img", root / "sweep.hds"
    source.write_bytes(
        disk([("LOOP.A01", wave_file((60, 0, 127), True)), ("SWEEP.O01", chunk(b"FORM", voice))])
    )
    args = [
        cli,
        "convert",
        "--profile",
        "nuedge.typhoon-to-a-series.sfs",
        "--source",
        source,
        "--options",
        json.dumps(
            dict(
                mode="HIERARCHY",
                volumeName="Sweep",
                sizeBytes=8 * 1024**2,
                partitionCount=1,
                partitionIndex=0,
            )
        ),
    ]
    report = json.loads(run([*args, "--output", output], stdin="APPLY\n"))
    assert not any(i["code"] == "typhoon.release-unmapped" for i in report["issues"])
    run([cli, "objects", output, "--strict", "-o", root / "objects"])
    catalog = json.loads((root / "objects/objects.json").read_bytes())
    seen = {}
    with output.open("rb") as f:
        for obj in catalog:
            if obj["object_type"] != "SBNK":
                continue
            f.seek(obj["payload_offset"])
            payload = f.read(obj["payload_size"])
            i = (payload[0xE3] - 12) // 2
            seen[rates[i]] = payload[0x13E]
    assert seen == RELEASE_LUT, seen


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="typhoon-decay-") as tmp:
        exercise(Path(sys.argv[1]).resolve(), Path(tmp))
    with tempfile.TemporaryDirectory(prefix="typhoon-release-") as tmp:
        exercise(Path(sys.argv[1]).resolve(), Path(tmp), release_witness=True)
    with tempfile.TemporaryDirectory(prefix="typhoon-unlooped-release-") as tmp:
        exercise(Path(sys.argv[1]).resolve(), Path(tmp), unlooped_witness=True)
    with tempfile.TemporaryDirectory(prefix="typhoon-release-sweep-") as tmp:
        exercise_release_sweep(Path(sys.argv[1]).resolve(), Path(tmp))
