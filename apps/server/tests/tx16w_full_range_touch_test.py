"""Qualify stock velocity bands, compact fallback, and direct native readback."""

import json
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

from server_native_set_test import disk, native_bytes, run

PROFILE = "yamaha.tx16w-to-a-series"
REFERENCE_FILTER = bytes.fromhex("7f006309096363636363323232321e000004003c0000000000000000000000")


def fixture(*, voices=1, regions=1, volume=99, overlap=False, mixed=False, filter_slot=0):
    wave = native_bytes(32)
    wave[22:25] = bytes((0x49, 2, 58))
    wave[27] = 6
    wave.extend(bytes.fromhex("7ff080123eff") * 16)
    files = [("TONE.W01", wave)]
    voices_per_set = 16 if mixed else 32
    for first in range(0, voices, voices_per_set):
        setup, bank, perfs, filters = (native_bytes(n) for n in (1536, 8704, 5120, 1536))
        setup[0xF7:0xFB] = b"TONE"
        filters[16 : 16 + len(REFERENCE_FILTER)] = REFERENCE_FILTER
        for vi in range(min(voices - first, voices_per_set)):
            at = 16 + vi * 146
            for index in range(32):
                bank[at + 4 * index : at + 4 * index + 4] = bytes((0, 255, 255, 0))
            for index in range(regions):
                key = 76 + 4 * (0 if overlap else index)
                bank[at + 4 * index : at + 4 * index + 4] = bytes((index, key, key, 0))
                base = 0x1250 + 56 * index
                bank[base : base + 3] = bytes((0, key, filter_slot))
                bank[base + 12 : base + 18] = bytes([99] * 6)
                bank[base + 26 : base + 34] = bytes((volume, 1, 0, 50, 50, 99, 99, 0))
                bank[base + 46 : base + 56] = f"T{index}".encode().ljust(10)
            bank[at + 134 : at + 144] = f"V{first + vi}".encode().ljust(10)
            if mixed:
                at = 16 + vi * 292
            perfs[at + 2 : at + 18] = bytes([16] * 16)
            perfs[at + 18 : at + 34] = bytes([vi] * 16)
            perfs[at + 50 : at + 66] = bytes([3] * 16)
            perfs[at + 66 : at + 82] = bytes([99] * 16)
            perfs[at + 114 : at + 120] = bytes((35, 0, 0, 1, 0, 0))
            perfs[at + 120 : at + 140] = f"P{first + vi}".encode().ljust(20)
            if mixed:
                # Second Program shares the Voice but transposes it.
                other = at + 146
                perfs[other : other + 146] = perfs[at : at + 146]
                perfs[other + 98] = 12
                perfs[other + 120 : other + 140] = f"OTHER{first + vi}".encode().ljust(20)
        files.extend(
            (f"SET{first}.{suffix}", value)
            for suffix, value in (("S01", setup), ("V01", bank), ("U01", perfs), ("F01", filters))
        )
    return disk(files)


def args_for(cli, image, media):
    options = dict(mode="HIERARCHY", volumeName="TOUCH")
    if media == "sfs":
        options.update(partitionCount=1, partitionIndex=0, sizeBytes=32 * 1024**2)
    return [
        cli,
        "convert",
        "--profile",
        f"{PROFILE}.{media}",
        "--source",
        image,
        "--options",
        json.dumps(options),
    ]


def verify_report(report, count, notice):
    assert report["executable"], report["issues"]
    assert sum(a["kind"] == "wave-data" for a in report["actions"]) == 1
    samples = [a for a in report["actions"] if a["kind"] == "sample"]
    assert len(samples) == count, (len(samples), count, report["issues"][:12])
    actual = {i["code"] for i in report["issues"] if i["code"].startswith("tx16w.timbre_touch_")}
    assert actual == ({f"tx16w.timbre_touch_{notice}"} if notice else set())
    return samples


def test_native(cli, root):
    image = root / "normal.img"
    image.write_bytes(fixture())
    args = args_for(cli, image, "sfs")
    report = json.loads(run(args))
    samples = verify_report(report, 2, "bands")
    assert len({row["sourceObject"] for row in samples}) == 1
    assert {
        next(d["value"] for d in row["details"] if d["label"] == "Velocity range")
        for row in samples
    } == {"1..52", "53..127"}
    dest = root / "banded.hds"
    assert json.loads(run([*args, "--output", dest], stdin="APPLY\n")) == report
    catalog = root / "objects"
    run([cli, "objects", dest, "--strict", "-o", catalog])
    rows = json.loads((catalog / "objects.json").read_bytes())
    assert Counter(row["object_type"] for row in rows) == dict(PROG=1, SBAC=1, SMPL=1, SBNK=2)
    raw = dest.read_bytes()
    controls, unchanged = [], set()
    for row in rows:
        if row["object_type"] != "SBNK":
            continue
        off = row["payload_offset"]
        sample = raw[off : off + row["payload_size"]]
        controls.append(tuple(sample[i] for i in (0x11B, 0x11A, 0x116, 0x120, 0x118, 0x119)))
        unchanged.add(sample[0xA8:0x116] + sample[0x121:0x164])
    assert sorted(controls) == [(1, 52, 66, 53, 0, 22), (53, 127, 127, 120, 0, 253)]
    assert len(unchanged) == 1
    strict = subprocess.run([*args, "--strict"], capture_output=True, text=True, timeout=20)
    assert strict.returncode == 2 and not json.loads(strict.stdout)["executable"]
    verify_report(json.loads(run(args_for(cli, image, "floppy"))), 1, "compact")


def test_capacity(cli, root):
    image = root / "capacity.img"
    # One Sample per region fits the default A4000/A5000 load budget; two do not.
    image.write_bytes(fixture(voices=112, regions=9))
    args = args_for(cli, image, "sfs")
    verify_report(json.loads(run(args)), 1008, "compact")
    dest = root / "capacity.hds"
    run([*args, "--output", dest], stdin="APPLY\n")
    existing = [
        cli,
        "convert",
        "--profile",
        PROFILE,
        "--source",
        image,
        "--destination",
        dest,
        "--selection",
        json.dumps(dict(kind="CREATE_VOLUME", partitionIndex=0, volumeName="SECOND")),
        "--options",
        json.dumps(dict(mode="HIERARCHY")),
    ]
    saved = dest.read_bytes()
    verify_report(json.loads(run(existing)), 1008, "compact")
    assert dest.read_bytes() == saved


def test_mixed_owners(cli, root):
    image = root / "mixed.img"
    image.write_bytes(fixture(mixed=True))
    args = args_for(cli, image, "sfs")
    report = json.loads(run(args))
    verify_report(report, 3, "bands")
    dest = root / "mixed.hds"
    run([*args, "--output", dest], stdin="APPLY\n")
    catalog = root / "mixed-objects"
    run([cli, "objects", dest, "--strict", "-o", catalog])
    rows = json.loads((catalog / "objects.json").read_bytes())
    assert Counter(row["object_type"] for row in rows) == dict(PROG=2, SBAC=2, SMPL=1, SBNK=3)
    relationships = root / "mixed-relationships"
    run([cli, "relationships", dest, "-o", relationships])
    by_key = {row["object_key"]: row for row in rows}
    linked = {}
    for edge in json.loads((relationships / "relationships.json").read_bytes()):
        a, b = (by_key.get(edge[key]) for key in ("source_key", "target_key"))
        if a is not None and b is not None:
            linked.setdefault(a["object_name"], []).append(b)
    raw = dest.read_bytes()
    bank_members = []
    shared_waves = set()
    for number in ("001", "002"):
        (b,) = [r for r in linked[number] if r["object_type"] == "SBAC"]
        members = [r for r in linked[b["object_name"]] if r["object_type"] == "SBNK"]
        bank_members.append(
            sorted(
                (raw[m["payload_offset"] + 0x11B], raw[m["payload_offset"] + 0x11A])
                for m in members
            )
        )
        for member in members:
            (w,) = [r for r in linked[member["object_name"]] if r["object_type"] == "SMPL"]
            shared_waves.add(w["object_key"])
    assert bank_members == [[(1, 52), (53, 127)], [(0, 127)]]
    assert len(shared_waves) == 1
    verify_report(json.loads(run(args_for(cli, image, "floppy"))), 1, None)

    image = root / "too-many-variants.img"
    image.write_bytes(fixture(voices=60, regions=13, mixed=True))
    verify_report(json.loads(run(args_for(cli, image, "sfs"))), 780, None)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="tx16w-touch-") as scratch:
        cli, root = Path(sys.argv[1]).resolve(), Path(scratch)
        test_native(cli, root)
        for label, changes, count in (
            ("quiet", {"volume": 95}, 1),
            ("filter", {"filter_slot": 1}, 1),
            ("overlap", {"regions": 2, "overlap": True}, 2),
        ):
            path = root / f"{label}.img"
            path.write_bytes(fixture(**changes))
            verify_report(json.loads(run(args_for(cli, path, "sfs"))), count, None)
        test_mixed_owners(cli, root)
        test_capacity(cli, root)
