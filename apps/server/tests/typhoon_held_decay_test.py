"""Check the held Group decay in the conversion report and reopened A-series Samples."""

import json
from pathlib import Path
import struct
import sys
import tempfile

from typhoon_key_scaling_test import chunk, disk, run, wave_file


def exercise(cli, root):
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
            rate = cases[(key - 12) // 2][1]
            actual = payload[
                0x13C:0x142
            ]  # Attack, Decay, Release, two native defaults, Sustain.
            wanted = bytes(
                (
                    127,
                    rate if rate is not None else 127,
                    126,
                    8,
                    127,
                    0 if rate is not None else 127,
                )
            )
            assert actual == wanted, (key, actual.hex(), wanted.hex())
            details = actions[obj["object_name"]]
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


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="typhoon-decay-") as tmp:
        exercise(Path(sys.argv[1]).resolve(), Path(tmp))
