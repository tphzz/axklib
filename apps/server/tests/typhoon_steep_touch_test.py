"""Verify steep Typhoon touch zones after conversion and strict image reopen."""

from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from typhoon_key_scaling_test import chunk, disk, run, wave_file


def fixture(endpoint, change=""):
    version = bytes.fromhex("00000001")
    info = chunk(b"VInf", bytes(12) + version)

    def ref(name):
        return name.ljust(8, b"\0") + version + bytes(8)

    g = bytearray.fromhex(
        "1860007f000103003f7fff003205fe0100000300000700007f7f7f7f0000ff0003ff"
    ) + bytearray(30)
    g[9] = endpoint
    for name, field, value in (("filter", 10, 12), ("level", 7, 1), ("gate", 2, 16)):
        if change == name:
            g[field] = value
    rows = [bytes(6)] * 8
    if change == "mod":
        rows[0] = bytes((0, 0, 0, 0, 1, 0))
    split = chunk(b"Splt", chunk(b"Wave", ref(b"TONE")))

    def group(parm):
        return chunk(
            b"Grop",
            chunk(b"Parm", parm) + b"".join(chunk(b"Mod ", r) for r in rows) + split,
        )

    if change in ("capacity", "bank-capacity"):
        # 19 Banks of 120 members pass the per-Bank limit but not the load budget.
        # The one-Bank case would require 130 members, above its native maximum.
        count = 12 if change == "capacity" else 13
        regions = b"".join(
            group(bytes((key, key)) + g[2:]) for key in range(24, 24 + count)
        )
    else:
        regions = group(g) * (2 if change == "overlap" else 1)
    voice = chunk(b"FORM", b"TYPV" + info + regions)
    e = bytearray.fromhex("0000006c0000030000070200")
    e[4] = 12 if endpoint == 103 else 0
    if change == "entry-level":
        e[1] = 7
    files = [("TONE.A01", wave_file((60, 0, 127), True))]
    for index in range(19 if change == "capacity" else 1):
        name = f"VOICE{index}"
        entry = chunk(b"Entr", chunk(b"Parm", e) + chunk(b"Voic", ref(name.encode())))
        perf = chunk(
            b"FORM",
            b"TYPP"
            + info
            + chunk(b"Parm", bytes.fromhex("00ff0400"))
            + entry * (2 if change == "layer" else 1),
        )
        files += [(name + ".O01", voice), (f"TOUCH{index}.P01", perf)]
    return disk(files)


def check(cli, root, endpoint, change="", *, media="sfs", strict=False):
    suffix = f"{endpoint}-{change or media}{'-strict' if strict else ''}"
    image = root / (suffix + ".img")
    dest = root / (suffix + (".hds" if media == "sfs" else "-a3.img"))
    image.write_bytes(fixture(endpoint, change))
    options = dict(mode="HIERARCHY", volumeName="TOUCH")
    if media == "sfs":
        options.update(partitionCount=1, partitionIndex=0, sizeBytes=8 * 1024**2)
    args = [
        cli,
        "convert",
        "--profile",
        f"nuedge.typhoon-to-a-series.{media}",
        "--source",
        image,
        "--options",
        json.dumps(options),
    ]
    if strict:
        args.append("--strict")
    prepared = subprocess.run(args, capture_output=True, text=True, timeout=20)
    assert prepared.stdout, prepared.stderr
    report = json.loads(prepared.stdout)
    samples = [a for a in report["actions"] if a["kind"] == "sample"]
    bands = any(i["code"] == "typhoon.velocity-bands" for i in report["issues"])
    if strict:
        assert not report["executable"] and not bands
        return
    assert report["executable"], report
    if media == "floppy" or change in ("capacity", "bank-capacity"):
        assert not bands and len(samples) == {"capacity": 228, "bank-capacity": 13}.get(
            change, 1
        )
        assert sum(a["kind"] == "wave-data" for a in report["actions"]) == 1
        assert all(
            ("Velocity sensitivity", "127 (approximate)")
            in {(d["label"], d["value"]) for d in a["details"]}
            for a in samples
        )
        assert any(
            "A compact Sample velocity curve" in i["message"] for i in report["issues"]
        )
        if change == "capacity":
            # Exercise the same retry through the existing-volume planner.
            run([*args, "--output", dest], stdin="APPLY\n")
            saved = dest.read_bytes()
            existing = json.loads(
                run(
                    [
                        cli,
                        "convert",
                        "--profile",
                        "nuedge.typhoon-to-a-series",
                        "--source",
                        image,
                        "--destination",
                        dest,
                        "--selection",
                        json.dumps(
                            dict(
                                partitionIndex=0,
                                kind="CREATE_VOLUME",
                                volumeName="TOUCH 2",
                            )
                        ),
                        "--options",
                        json.dumps(dict(mode="HIERARCHY")),
                    ]
                )
            )
            assert existing["executable"]
            assert sum(a["kind"] == "sample" for a in existing["actions"]) == 228
            assert any(
                "A compact Sample velocity curve" in i["message"]
                for i in existing["issues"]
            )
            assert dest.read_bytes() == saved
        return
    if change:
        assert not bands
        assert len(samples) == (2 if change == "overlap" else 1)
        assert all(
            not any(d["label"] == "Velocity sensitivity" for d in a["details"])
            for a in samples
        )
        return
    expected = 10 if endpoint == 96 else 9
    assert bands and len(samples) == expected, report
    assert sum(a["kind"] == "wave-data" for a in report["actions"]) == 1
    assert json.loads(run([*args, "--output", dest], stdin="APPLY\n")) == report
    catalog = root / (suffix + "-catalog")
    run([cli, "objects", dest, "--strict", "-o", catalog])
    rows = json.loads((catalog / "objects.json").read_bytes())
    assert Counter(r["object_type"] for r in rows) == dict(
        PROG=1, SBAC=1, SMPL=1, SBNK=expected
    )
    native = dest.read_bytes()
    velocity_counts = Counter()
    geometry = set()
    tuples = []
    for r in rows:
        if r["object_type"] != "SBNK":
            continue
        i = r["payload_offset"]
        s = native[i : i + r["payload_size"]]
        geometry.add(s[0xA0:0x116])
        low, high = s[0x11B], s[0x11A]
        velocity_counts.update(range(low, high + 1))
        tuples.append(
            (
                low,
                high,
                s[0x116],
                s[0x120],
                int.from_bytes(s[0x119:0x11A], "big", signed=True),
            )
        )
    assert len(geometry) == 1 and velocity_counts == dict.fromkeys(range(1, 128), 1)
    assert min(tuples) == (
        (1, 16, 29, 73, 12) if endpoint == 96 else (1, 18, 29, 73, 12)
    )
    assert max(tuples) == ((94 if endpoint == 96 else 100), 127, 127, 0, 0)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="typhoon-steep-touch-") as d:
        root, cli = Path(d), Path(sys.argv[1]).resolve()
        for endpoint in (96, 103):
            check(cli, root, endpoint)
        for change in (
            "filter",
            "level",
            "gate",
            "mod",
            "overlap",
            "entry-level",
            "layer",
        ):
            check(cli, root, 96, change)
        check(cli, root, 96, strict=True)
        check(cli, root, 96, media="floppy")
        check(cli, root, 96, "bank-capacity")
        check(cli, root, 96, "capacity")
