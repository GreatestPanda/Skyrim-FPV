#!/usr/bin/env python3
"""
Builds SkyrimFPV.esp (ESL-flagged) without the Creation Kit.

Records (MGEF + SPEL per spell; the effects do nothing themselves, the SKSE plugin listens for the cast):
  01000800 / 01000801  FPV Teleport   (original IDs, so existing saves keep the spell)
  01000804 / 01000805  FPV Kamikaze
  01000806 / 01000807  FPV Blaster
  01000802 and 01000803 were used by earlier builds; don't reuse them.

Layouts follow the UESP Skyrim mod file format pages (form version 44 / SSE).
Usage:  python3 make_esp.py [output_path]
"""
import struct
import sys

FORM_VERSION = 44
MASTER = "Skyrim.esm"
MGEF_ID = 0x01000800
SPEL_ID = 0x01000801
NPC_ID = 0x01000802     # SlowBlink
GLOB_ID = 0x01000803    # SkyrimFPVSlowBlinkPlaced (saved in the savegame)
KHAJIIT_RACE = 0x00013745
TEMPLATE_NPC = 0x0001B1D1  # Ma'dran: male Khajiit with FaceGen, used for looks + voice only
ETYP_EITHER_HAND = 0x00013F44  # Skyrim.esm EitherHand equip slot

# (key, mgef id, spel id, name, description)
SPELLS = [
    ("SlowBlinkFPV", 0x01000800, 0x01000801, "FPV Teleport",
     "Bind a storm spirit and fly it with a far-speaker's rod. You travel with it, and wherever it "
     "strikes, there you stand."),
    ("Kamikaze", 0x01000804, 0x01000805, "FPV Kamikaze",
     "Fly a doomed spirit up to 300 meters. It erupts in a Fire Storm on impact, on your trigger, or "
     "when it leaves its range."),
    ("Blaster", 0x01000806, 0x01000807, "FPV Blaster",
     "Fly an armed spirit up to 300 meters. Your trigger fires the spell in your other hand, or Ice "
     "Spike if that spell is no use in flight."),
]
MAGICKA_COST = 0


def zstr(s: str) -> bytes:
    return s.encode("cp1252") + b"\x00"


def sub(tag: str, data: bytes) -> bytes:
    assert len(tag) == 4 and len(data) < 0x10000
    return tag.encode("ascii") + struct.pack("<H", len(data)) + data


def record(tag: str, form_id: int, payload: bytes, flags: int = 0) -> bytes:
    # type, dataSize, flags, formID, vcInfo, formVersion, unknown
    return (tag.encode("ascii") + struct.pack("<IIIIHH", len(payload), flags, form_id, 0, FORM_VERSION, 0)
            + payload)


def group(label: str, records: bytes) -> bytes:
    # GRUP, groupSize (incl. 24-byte header), label, groupType 0 (top), stamp, unk, version, unk
    return b"GRUP" + struct.pack("<I", 24 + len(records)) + label.encode("ascii") + \
        struct.pack("<iHHHH", 0, 0, 0, 0, 0) + records


def mgef(form_id, key, name, desc) -> bytes:
    flags = 0x200 | 0x400 | 0x800  # No Duration | No Magnitude | No Area
    data = struct.pack(
        "<IfIiiHHIfIIIIffffIiIIIIiIIIfIfIIIIIIIff",
        flags,      # 0   flags
        0.0,        # 4   base cost
        0,          # 8   related ID
        19,         # 12  magic skill: Conjuration
        -1,         # 16  resist value
        0, 0,       # 20  counter effect count, pad
        0,          # 24  casting light
        0.0,        # 28  taper weight
        0,          # 32  hit shader
        0,          # 36  enchant shader
        0,          # 40  minimum skill level
        0,          # 44  spellmaking area
        0.0,        # 48  spellmaking casting time
        0.0,        # 52  taper curve
        0.0,        # 56  taper duration
        0.0,        # 60  second AV weight
        1,          # 64  archetype: Script
        -1,         # 68  actor value
        0,          # 72  projectile
        0,          # 76  explosion
        1,          # 80  casting type: Fire and Forget
        0,          # 84  delivery: Self
        -1,         # 88  second actor value
        0,          # 92  casting art
        0,          # 96  hit effect art
        0,          # 100 impact data set
        0.0,        # 104 skill usage mult
        0,          # 108 dual casting art
        1.0,        # 112 dual casting scale
        0,          # 116 enchant art
        0,          # 120 hit visuals
        0,          # 124 enchant visuals
        0,          # 128 equip ability
        0,          # 132 image space modifier
        0,          # 136 perk to apply
        0,          # 140 casting sound level
        0.0,        # 144 script AI data score
        0.0,        # 148 script AI delay time
    )
    assert len(data) == 152, len(data)
    body = (sub("EDID", zstr(f"SkyrimFPV{key}Effect"))
            + sub("FULL", zstr(name))
            + sub("MDOB", struct.pack("<I", 0))
            + sub("DATA", data)
            + sub("DNAM", zstr(desc)))
    return record("MGEF", form_id, body)


def spel(form_id, mgef_id, key, name, desc) -> bytes:
    spit = struct.pack(
        "<IIIfIIffI",
        MAGICKA_COST,  # cost
        0x00000001,    # flags: manual cost calc
        0,             # type: Spell
        0.5,           # charge time
        1,             # cast type: Fire and Forget
        0,             # delivery: Self
        0.0,           # cast duration
        0.0,           # range
        0,             # half-cost perk
    )
    assert len(spit) == 36
    body = (sub("EDID", zstr(f"SkyrimFPV{key}Spell"))
            + sub("OBND", b"\x00" * 12)
            + sub("FULL", zstr(name))
            + sub("MDOB", struct.pack("<I", 0))
            + sub("ETYP", struct.pack("<I", ETYP_EITHER_HAND))
            + sub("DESC", zstr(desc))
            + sub("SPIT", spit)
            + sub("EFID", struct.pack("<I", mgef_id))
            + sub("EFIT", struct.pack("<fII", 0.0, 0, 0)))
    return record("SPEL", form_id, body)


def glob() -> bytes:
    body = (sub("EDID", zstr("SkyrimFPVSlowBlinkPlaced"))
            + sub("FNAM", b"s")
            + sub("FLTV", struct.pack("<f", 0.0)))
    return record("GLOB", GLOB_ID, body)


def npc() -> bytes:
    # ACBS: flags, magicka off, stamina off, level, calcMin, calcMax, speedMult, disposition,
    #       template flags, health off, bleedout override
    acbs_flags = 0x02 | 0x20          # Essential | Unique
    template_flags = 0x0001 | 0x0002 | 0x0100  # Use Traits (face/voice/race) | Use Stats | Use Inventory
    acbs = struct.pack("<IhhhHHHhHhH", acbs_flags, 0, 0, 5, 1, 0, 100, 50, template_flags, 0, 0)
    assert len(acbs) == 24
    # AIDT: aggression 0 (unaggressive), confidence 2 (average), energy 50, morality 3 (none),
    #       mood 0, assistance 0, aggro radius off, pad, warn, warn/attack, attack
    aidt = struct.pack("<BBBBBBBBIII", 0, 2, 50, 3, 0, 0, 0, 0, 0, 0, 0)
    assert len(aidt) == 20
    dnam = b"\x00" * 52  # skills/health come from the template (Use Stats)
    body = (sub("EDID", zstr("SkyrimFPVSlowBlink"))
            + sub("OBND", struct.pack("<6h", -22, -14, 0, 22, 14, 128))
            + sub("ACBS", acbs)
            + sub("TPLT", struct.pack("<I", TEMPLATE_NPC))
            + sub("RNAM", struct.pack("<I", KHAJIIT_RACE))
            + sub("AIDT", aidt)
            + sub("FULL", zstr("SlowBlink"))
            + sub("SHRT", zstr("SlowBlink"))
            + sub("DATA", b"")
            + sub("DNAM", dnam)
            + sub("NAM6", struct.pack("<f", 1.0))
            + sub("NAM7", struct.pack("<f", 40.0))
            + sub("NAM8", struct.pack("<I", 2)))
    return record("NPC_", NPC_ID, body)


def tes4(num_records: int, next_id: int) -> bytes:
    body = (sub("HEDR", struct.pack("<fII", 1.71, num_records, next_id))
            + sub("CNAM", zstr("Riley"))
            + sub("SNAM", zstr("SlowBlinkFPV - fly through Skyrim FPV-style with an ELRS radio. Requires SkyrimFPV.dll (SKSE)."))
            + sub("MAST", zstr(MASTER))
            + sub("DATA", struct.pack("<Q", 0)))
    return record("TES4", 0, body, flags=0x200)  # 0x200 = ESL (light plugin)


def build() -> bytes:
    # Top-level groups must follow Bethesda's order: GLOB, ..., MGEF, ..., SPEL, ..., NPC_
    mgefs = b"".join(mgef(m, k, n, d) for k, m, s_, n, d in SPELLS)
    spels = b"".join(spel(s_, m, k, n, d) for k, m, s_, n, d in SPELLS)
    groups = group("MGEF", mgefs) + group("SPEL", spels)
    return tes4(num_records=2 * len(SPELLS) + 2, next_id=0x808) + groups  # records + the 2 groups


def dump(data: bytes) -> None:
    """Re-parses the file to make sure every size field adds up."""
    def walk(buf, off, end, depth):
        while off < end:
            tag = buf[off:off + 4].decode()
            if tag == "GRUP":
                size, label = struct.unpack_from("<I4s", buf, off + 4)
                print("  " * depth + f"GRUP {label.decode()} ({size} bytes)")
                walk(buf, off + 24, off + size, depth + 1)
                off += size
            else:
                size, flags, fid = struct.unpack_from("<III", buf, off + 4)
                print("  " * depth + f"{tag} {fid:08X} flags={flags:#x} ({size} bytes)")
                p, pend = off + 24, off + 24 + size
                while p < pend:
                    st, ss = struct.unpack_from("<4sH", buf, p)
                    print("  " * (depth + 1) + f"{st.decode()} {ss}")
                    p += 6 + ss
                assert p == pend, "subrecord sizes do not add up"
                off = pend
        assert off == end, "group sizes do not add up"
    walk(data, 0, len(data), 0)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "SkyrimFPV.esp"
    data = build()
    with open(out, "wb") as f:
        f.write(data)
    dump(data)
    print(f"wrote {out} ({len(data)} bytes)")
