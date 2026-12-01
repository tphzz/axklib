"""Read back Performance entry limits and transposition, including layered Voices."""

import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile

from typhoon_key_scaling_test import chunk, disk, run, wave_file


def exercise(cli, root, scaling):
    version = struct.pack(">I", 1)
    info = chunk(b"VInf", bytes(12) + version)

    def ref(name):
        return name.ljust(8, b"\0") + version + bytes(8)

    # Two Waves make a wrong split audible even when the pitch appears right.
    groups = b""
    for name, bot, top, scale in zip(
        (b"LOW", b"HIGH"), (0, 48), (47, 108), scaling, strict=True
    ):
        group = bytes((bot, top, 0, 127, 0, 0, scale)) + bytes(7) + b"\xfe" + bytes(49)
        groups += chunk(
            b"Grop", chunk(b"Parm", group) + chunk(b"Splt", chunk(b"Wave", ref(name)))
        )
    voice = chunk(b"FORM", b"TYPV" + info + groups)
    cases = [
        (0, 108, 0),
        (0, 108, 12),
        (0, 108, -12),
        (29, 68, 7),
        (29, 68, -5),
        (48, 48, 24),
        (0, 108, -128),
    ]
    parts = b""
    fine = (0, -11, 11, -127, 127, -128, 0)
    for channel, (low, high, transpose) in enumerate(cases):
        raw = struct.pack(">BBBBbb6x", channel, 11, low, high, transpose, fine[channel])
        parts += chunk(b"Entr", chunk(b"Parm", raw) + chunk(b"Voic", ref(b"SPLIT")))
    source, output = root / "layer.img", root / "layer.hds"
    source.write_bytes(
        disk(
            [
                ("LOW.A01", wave_file((48, 0, 127), False)),
                ("HIGH.A01", wave_file((72, 0, 127), False)),
                ("SPLIT.O01", voice),
                ("LAYER.P01", chunk(b"FORM", b"TYPP" + info + parts)),
            ]
        )
    )
    options = dict(
        mode="HIERARCHY",
        volumeName="Layers",
        sizeBytes=8 * 1024**2,
        partitionCount=1,
        partitionIndex=0,
    )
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
                json.dumps(options),
                "--output",
                output,
            ],
            stdin="APPLY\n",
        )
    )
    assert report["executable"], report["issues"]
    assert [
        i["impact"]
        for i in report["issues"]
        if i["code"] == "typhoon.entry-detune-range"
    ] == ["LOSS"]
    run([cli, "objects", output, "--strict", "-o", root / "catalog"])
    objects = json.loads((root / "catalog/objects.json").read_bytes())
    zones, banks = {}, {}

    def name(raw):
        return raw.rstrip(b" \0").decode("ascii")

    with output.open("rb") as stream:
        for obj in objects:
            stream.seek(obj["payload_offset"])
            blob = stream.read(obj["payload_size"])
            if obj["object_type"] == "PROG":
                prog = blob
            elif obj["object_type"] == "SBNK":
                zones[obj["object_name"]] = (blob[0xE3], blob[0xE2], blob[0xD6])
                assert bool(blob[0xD1] & 0x10) == (
                    scaling[obj["object_name"] == "HIGH"] == 0
                )
            elif obj["object_type"] == "SBAC":
                banks[obj["object_name"]] = [
                    name(blob[p : p + 16])
                    for p in range(0x14C, 0x14C + 20 * blob[0x144], 20)
                ]
    assert zones == {"LOW": (12, 59, 48), "HIGH": (60, 120, 72)}
    # The -128 entry cannot address a single source key and must not wrap to +127.
    assert len(banks) == len(set(scaling))
    assert sorted(n for members in banks.values() for n in members) == sorted(zones)
    count = int.from_bytes(prog[0x96:0x98], "big")
    assert count == (len(cases) - 1) * len(banks)
    rows = [prog[0x120 + i * 0x38 : 0x158 + i * 0x38] for i in range(count)]
    for channel, (bottom, top, transpose) in enumerate(cases[:-1]):
        layers = [r for r in rows if r[0x14:0x16] == bytes((0x11, channel))]
        assert len(layers) == len(banks)
        assert all(
            struct.unpack_from("b", row, 0x1A)[0] == max(-127, fine[channel])
            for row in layers
        )
        for key in range(128):
            slot = key - 12 + transpose
            expected = []
            if bottom <= key - 12 <= top and 0 <= slot <= 108:
                label, original = ("LOW", 48) if slot < 48 else ("HIGH", 72)
                expected.append(
                    (label, slot + 12 - original if scaling[slot >= 48] else 0)
                )
            target = []
            for row in layers:
                hi, lo, shift = struct.unpack_from(">BBb", row, 0x1E)
                (coarse,) = struct.unpack_from("b", row, 0x1C)
                for label in banks[name(row[:16])]:
                    low, high, original = zones[label]
                    if lo <= key <= hi and low + shift <= key <= high + shift:
                        tracked = scaling[label == "HIGH"] != 0
                        target.append(
                            (label, (key - original if tracked else 0) - shift + coarse)
                        )
            assert target == expected, (channel, key, expected, target)


def part_volume(cli, root, mixed):
    version = struct.pack(">I", 1)
    info = chunk(b"VInf", bytes(12) + version)

    def reference(name):
        return name.ljust(8, b"\0") + version + bytes(8)

    groups = []
    for name, lo, hi, level in ((b"LOW", 0, 47, 0), (b"HIGH", 48, 108, 25)):
        p = bytearray(64)
        p[:8] = bytes((lo, hi, 0, 127, 0, 0, 3, level))
        p[14] = 0xFE
        groups.append(
            chunk(
                b"Grop",
                chunk(b"Parm", p) + chunk(b"Splt", chunk(b"Wave", reference(name))),
            )
        )
    volumes = (0, 1, 9, 12, 126, 127) if mixed else (0, 0)
    entries = b"".join(
        chunk(
            b"Entr",
            chunk(b"Parm", bytes((ch, e, 0, 108)) + bytes(8))
            + chunk(b"Voic", reference(b"SPLIT")),
        )
        for ch, e in enumerate(volumes)
    )
    source, image = root / "gain.img", root / "gain.hds"
    source.write_bytes(
        disk(
            [
                ("LOW.A01", wave_file((48, 0, 127), False)),
                ("HIGH.A01", wave_file((72, 0, 127), False)),
                ("SPLIT.O01", chunk(b"FORM", b"TYPV" + info + b"".join(groups))),
                ("LAYERS.P01", chunk(b"FORM", b"TYPP" + info + entries)),
            ]
        )
    )
    options = dict(
        mode="HIERARCHY",
        volumeName="Gain",
        sizeBytes=8 * 1024**2,
        partitionCount=1,
        partitionIndex=0,
    )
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
                json.dumps(options),
                "--output",
                image,
            ],
            stdin="APPLY\n",
        )
    )
    assert report["executable"], report["issues"]

    def readback(path, generation):
        catalog = root / f"gain-catalog-{generation}"
        run([cli, "objects", path, "--strict", "-o", catalog])
        banks, samples, waves, programs, operations = {}, {}, {}, [], []
        with path.open("rb") as stream:
            for obj in json.loads((catalog / "objects.json").read_bytes()):
                key, name = obj["object_type"], obj["object_name"]
                stream.seek(obj["payload_offset"])
                p = stream.read(obj["payload_size"])
                sha = hashlib.sha256(p).hexdigest()
                if key == "SMPL":
                    assert name not in waves
                    waves[name] = sha
                    continue
                assert int.from_bytes(p[0x14:0x18], "big") == generation
                if key == "SBNK":
                    assert name not in samples
                    samples[name] = p[0xA8 + 0x6E]
                elif key == "SBAC":
                    assert name not in banks
                    assert p[0x134:0x140] == bytes(12)
                    count = p[0x144]
                    banks[name] = [
                        p[i : i + 16].rstrip(b" \0").decode("ascii")
                        for i in range(0x14C, 0x14C + count * 20, 20)
                    ]
                elif key == "PROG":
                    programs.append(p)
                else:
                    raise AssertionError(key)
                selector = {
                    "PROG": "program_number",
                    "SBNK": "sample_name",
                    "SBAC": "sample_bank_name",
                }[key]
                operations.append(
                    dict(
                        id=f"{key}-{len(operations)}",
                        type=f"convert_{key.lower()}_format",
                        partition_index=0,
                        volume_name="Gain",
                        expected_payload_sha256=sha,
                        target_format="a3000" if key == "PROG" else "a3000_188",
                        **{selector: int(name) if key == "PROG" else name},
                    )
                )
        assert len(waves) == 2
        assert samples == {"LOW": 127, "HIGH": 71}
        assert len(banks) == (2 if mixed else 1)
        assert sorted(n for members in banks.values() for n in members) == [
            "HIGH",
            "LOW",
        ]
        (prog,) = programs
        count = int.from_bytes(prog[0x96:0x98], "big")
        assert count == len(volumes) * len(banks)
        targets = {
            0: (127, 71),
            1: (122, 71),
            9: (100, 61),
            12: (96, 56),
            126: (8, 2),
            127: (2, 2),
        }
        for channel, entry in enumerate(volumes):
            heard = {}
            for i in range(0x120, 0x120 + 56 * count, 56):
                if prog[i + 0x15] != channel:
                    continue
                assert prog[i + 0x14] == 0x11
                name = prog[i : i + 16].rstrip(b" \0").decode("ascii")
                offset = struct.unpack_from("b", prog, i + 0x16)[0]
                for member in banks[name]:
                    assert member not in heard
                    heard[member] = samples[member] + offset
            assert (heard["LOW"], heard["HIGH"]) == targets[entry], (
                channel,
                entry,
                heard,
            )
        return waves, operations

    waves, ops = readback(image, 4)
    manifest, native = root / "a3.json", root / "native.hds"
    manifest.write_text(json.dumps({"schema_version": "1.0", "operations": ops}))
    run([cli, "alter", "hds", image, manifest, "-o", native])
    native_waves, _ = readback(native, 2)
    assert native_waves == waves


def part_routing(cli, root):
    version = struct.pack(">I", 1)
    info = chunk(b"VInf", bytes(12) + version)

    def ref(name):
        return name.ljust(8, b"\0") + version + bytes(8)

    group = bytearray(64)
    group[:8] = bytes((0, 108, 0, 127, 0, 0, 3, 0))
    group[14:22] = bytes((254, 1, 0, 0, 3, 0, 0, 7))
    voice = chunk(
        b"FORM",
        b"TYPV"
        + info
        + chunk(
            b"Grop",
            chunk(b"Parm", group) + chunk(b"Splt", chunk(b"Wave", ref(b"WAVE"))),
        ),
    )

    def performance(*routes, unsupported=False, endpoints=((0, 7), (0, 0))):
        payload = info + chunk(b"Parm", bytes((0, 255, 4, 0)))
        for i, route in enumerate(routes):
            raw = struct.pack(
                ">BBBBbb6B",
                255,
                0,
                0,
                108,
                0,
                i * 5,
                route,
                int(unsupported),
                *endpoints[i],
                2,
                0,
            )
            payload += chunk(
                b"Entr", chunk(b"Parm", raw) + chunk(b"Voic", ref(b"VOICE"))
            )
        return chunk(b"FORM", b"TYPP" + payload)

    source, output = root / "routing.img", root / "routing.hds"
    source.write_bytes(
        disk(
            [
                ("WAVE.A01", wave_file((60, 0, 127), False)),
                ("VOICE.O01", voice),
                ("CENTER.P01", performance(3)),
                ("CHORUS.P01", performance(1, 2)),
                ("SWAPPED.P01", performance(2, 1)),
                ("WIDE.P01", performance(1, 2, endpoints=((6, 7), (4, 5)))),
                ("REVERSE.P01", performance(1, 2, endpoints=((7, 6), (0, 7)))),
                ("TOOHIGH.P01", performance(1, 2, endpoints=((0, 8), (0, 0)))),
                ("UNKNOWN.P01", performance(1, 2, unsupported=True)),
            ]
        )
    )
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
                        volumeName="Routes",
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
    assert report["executable"], report["issues"]
    sample_details = [a["details"] for a in report["actions"] if a["kind"] == "sample"]
    assert len(sample_details) == 2 and sample_details[0] == sample_details[1]
    run([cli, "objects", output, "--strict", "-o", root / "catalog"])
    catalog = json.loads((root / "catalog/objects.json").read_bytes())
    names = {
        a["details"][0]["value"]: a["name"]
        for a in report["actions"]
        if a["kind"] == "program"
    }
    routes = {}
    kinds = {}
    with output.open("rb") as stream:
        for obj in catalog:
            kind = obj["object_type"]
            kinds[kind] = kinds.get(kind, 0) + 1
            if kind != "PROG":
                continue
            stream.seek(obj["payload_offset"])
            payload = stream.read(obj["payload_size"])
            count = int.from_bytes(payload[0x96:0x98], "big")
            rows = [payload[0x120 + 56 * i : 0x158 + 56 * i] for i in range(count)]
            routes[names[str(int(obj["object_name"]))]] = [
                (
                    r[:16].rstrip(b"\0 ").decode("ascii"),
                    *[struct.unpack_from("b", r, j)[0] for j in (0x18, 0x1A, 0x2F)],
                )
                for r in rows
            ]
    assert [(p, f, g) for _, p, f, g in routes["CHORUS"]] == [
        (-63, 0, -20),
        (63, 5, -20),
    ]
    assert [(p, f, g) for _, p, f, g in routes["SWAPPED"]] == [
        (63, 0, -20),
        (-63, 5, -20),
    ]
    assert [r[0] for r in routes["CHORUS"]] == [r[0] for r in routes["SWAPPED"]]
    assert len({r[0] for r in routes["CHORUS"]}) == 2
    assert routes["WIDE"] == routes["CHORUS"]
    assert [r[1:] for r in routes["CENTER"]] == [(0, 0, 0)]
    for name in ("UNKNOWN", "REVERSE", "TOOHIGH"):
        assert [r[1:] for r in routes[name]] == [(0, 0, 0), (0, 5, 0)]
    assert kinds == {"PROG": 7, "SBAC": 2, "SBNK": 2, "SMPL": 1}


if __name__ == "__main__":
    for scales in ((3, 3), (0, 0), (0, 3)):
        with tempfile.TemporaryDirectory(prefix="typhoon-performance-keys-") as tmp:
            exercise(Path(sys.argv[1]).resolve(), Path(tmp), scales)
    for mixed in (False, True):
        with tempfile.TemporaryDirectory(prefix="typhoon-performance-gain-") as tmp:
            part_volume(Path(sys.argv[1]).resolve(), Path(tmp), mixed)
    with tempfile.TemporaryDirectory(prefix="typhoon-performance-routing-") as tmp:
        part_routing(Path(sys.argv[1]).resolve(), Path(tmp))
