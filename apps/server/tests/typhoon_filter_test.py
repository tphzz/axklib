"""Plan a mixed filter disk without assigning an invented destination filter."""

import json
from pathlib import Path
import struct
import sys
import tempfile

from typhoon_key_scaling_test import chunk, disk, run, wave_file


def convert(cli, root, all_bypassed):
    root.mkdir()
    version = struct.pack(">I", 1)
    info = chunk(b"VInf", bytes(12) + version)
    split = chunk(b"Splt", chunk(b"Wave", b"TONE".ljust(8, b"\0") + version + bytes(8)))
    voices = {
        "DRY": [(48, 255, 1, 50, 9)],
        "MIXED": [(49, 255, 0, 42, 7), (50, 12, 0, 50, 9), (51, 0, 1, 99, 0)],
        "UNKNOWN": [(52, 254, 250, 201, 199)],
    }
    files = [("TONE.A01", wave_file((60, 0, 127), True))]
    expected = {}
    for name, regions in voices.items():
        voice = b"TYPV" + info
        for key, slot, axis, dyn, fix in regions:
            if all_bypassed:
                slot = 255
            parm = bytearray(64)
            parm[:4] = bytes([key, key, 0, 127])
            parm[10:15] = bytes([slot, axis, dyn, fix, 254])
            voice += chunk(b"Grop", chunk(b"Parm", parm) + split)
            state = "bypass" if slot == 255 else "not transferred"
            expected[key + 12] = (
                name,
                f"Slot {slot} ({state}), Axis {axis}, Dyn {dyn}, Fix {fix}",
            )
        files.append((name + ".O01", chunk(b"FORM", voice)))
    source, output = root / "test.img", root / "test.hds"
    source.write_bytes(disk(files))
    report = json.loads(
        run(
            [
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
                        volumeName="TEST",
                        sizeBytes=8 * 1024**2,
                        partitionCount=1,
                        partitionIndex=0,
                    )
                ),
                "--output",
                output,
            ],
            stdin="APPLY\n",
        )
    )
    assert report["executable"]
    ids = {r["id"]: r["name"] for r in report["sourceObjects"] if r["kind"] == "voice"}
    lost = [
        ids[i["sourceObject"]]
        for i in report["issues"]
        if i["code"] == "typhoon.filter-unmapped" and i["impact"] == "LOSS"
    ]
    assert sorted(lost) == ([] if all_bypassed else ["MIXED", "UNKNOWN"]), lost
    assert all(
        "filter" not in i["message"].lower()
        for i in report["issues"]
        if i["code"] == "typhoon.voice-controls"
    )
    details = {}
    for a in report["actions"]:
        if a["kind"] == "sample":
            values = {d["label"]: d["value"] for d in a["details"]}
            lo, hi = map(int, values["Key range"].split(".."))
            assert lo == hi and lo not in details
            details[lo] = (ids[a["sourceObject"]], values["Source Group filter"])
    assert details == expected, details
    run([cli, "objects", output, "--strict", "-o", root / "catalog"])
    payloads = {}
    with output.open("rb") as stream:
        for o in json.loads((root / "catalog/objects.json").read_bytes()):
            k = (o["object_type"], o["object_name"])
            assert k not in payloads
            stream.seek(o["payload_offset"])
            payloads[k] = stream.read(o["payload_size"])
    return payloads


if __name__ == "__main__":
    cli = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="typhoon-filter-") as tmp:
        root = Path(tmp)
        assert convert(cli, root / "assigned", False) == convert(
            cli, root / "bypassed", True
        )
