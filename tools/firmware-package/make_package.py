#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Make a Windows firmware driver package (INF + payload, optional catalog)
from a firmware release file. Runs on Linux and on a Windows CI runner.

  make_package.py --board tspi3m --version 0.7.0 --payload TaishanPi3M-emmc-edk2-0.7.0.img --out pkg
  ... --sign-pfx test.pfx   (Windows only: Inf2Cat + signtool; the key never goes into the repository)
"""
import argparse, datetime, hashlib, json, os, re, shutil, struct, subprocess, sys, uuid

HERE = os.path.dirname(os.path.abspath(__file__))


class Refused(Exception):
    pass


def load_boards(path=None):
    with open(path or os.path.join(HERE, "boards.json"), encoding="utf-8") as f:
        boards = json.load(f)["boards"]
    for bid, b in boards.items():
        if b["fw_class"] == "AUTO":
            b["fw_class"] = str(uuid.uuid5(uuid.NAMESPACE_DNS, "firmware.%s.rockchip.gahingwoo.com" % bid))
        b["fw_class"] = b["fw_class"].lower()
    return boards


def version_u32(text):
    """0.7.0 -> 0x00070000, 0.7.1-rc2 -> 0x00070102. A release without rc counts as build 255."""
    m = re.fullmatch(r"v?(\d+)\.(\d+)\.(\d+)(?:-rc(\d+))?", text)
    if not m:
        raise Refused("version '%s' is not like 0.7.0 or 0.7.0-rc2" % text)
    major, minor, patch = (int(m.group(i)) for i in (1, 2, 3))
    build = int(m.group(4)) if m.group(4) else 255
    if major > 255 or minor > 255 or patch > 255 or not 0 < build <= 255:
        raise Refused("version '%s' does not fit into 32 bits" % text)
    return major << 24 | minor << 16 | patch << 8 | build, "%d.%d.%d.%d" % (major, minor, patch, build)


def capsule_guid(data):
    """GUID of an EFI_CAPSULE_HEADER if the file starts with one, else None."""
    if len(data) < 28:
        return None
    header_size, _flags, image_size = struct.unpack_from("<III", data, 16)
    if header_size < 28 or header_size > 4096 or image_size != len(data):
        return None
    return str(uuid.UUID(bytes_le=bytes(data[:16])))


def check_fits(boards, board_id, payload_path, data):
    """Refuse a payload that is not for this board."""
    if board_id not in boards:
        raise Refused("unknown board '%s' (known: %s)" % (board_id, ", ".join(sorted(boards))))
    me = boards[board_id]
    name = os.path.basename(payload_path)
    for other_id, other in boards.items():
        if other_id != board_id and name.startswith(other["asset_prefix"]):
            raise Refused("%s is a file for %s, not for %s" % (name, other["name"], me["name"]))
    guid = capsule_guid(data)
    if guid is not None:
        if guid != me["fw_class"]:
            raise Refused("the capsule is for firmware class {%s}, %s has {%s}" % (guid, me["name"], me["fw_class"]))
        return "capsule"
    if not name.startswith(me["asset_prefix"]):
        raise Refused("%s does not look like a release file for %s (%s...)" % (name, me["name"], me["asset_prefix"]))
    for other_id, other in boards.items():
        if other_id != board_id and other["stamp"].encode() in data and me["stamp"].encode() not in data:
            raise Refused("the image carries the build stamp of %s" % other["name"])
    if me["stamp"].encode() not in data:
        raise Refused("the image carries no build stamp of %s (%s)" % (me["name"], me["stamp"]))
    return "image"


def make(board_id, version, payload_path, out_dir, boards=None, date=None):
    boards = boards or load_boards()
    with open(payload_path, "rb") as f:
        data = f.read()
    kind = check_fits(boards, board_id, payload_path, data)
    u32, dotted = version_u32(version)
    b = boards[board_id]
    base = "rkfw-%s" % board_id
    payload = "%s-%s.bin" % (base, version.lstrip("v"))
    os.makedirs(out_dir, exist_ok=True)
    shutil.copyfile(payload_path, os.path.join(out_dir, payload))
    with open(os.path.join(HERE, "firmware.inf.in"), encoding="utf-8") as f:
        inf = f.read()
    subst = {
        "BOARD_NAME": b["name"], "FW_CLASS": b["fw_class"], "BASENAME": base, "PAYLOAD": payload,
        "DRIVER_DATE": (date or datetime.date.today()).strftime("%m/%d/%Y"), "DRIVER_VER": dotted,
        "FW_VERSION_HEX": "0x%08X" % u32,
    }
    for k, v in subst.items():
        inf = inf.replace("@%s@" % k, v)
    left = re.findall(r"@[A-Z_]+@", inf)
    if left:
        raise Refused("template fields not filled: %s" % left)
    inf_path = os.path.join(out_dir, base + ".inf")
    with open(inf_path, "w", encoding="utf-8", newline="\r\n") as f:
        f.write(inf)
    info = {"board": board_id, "fw_class": b["fw_class"], "hardware_id": "UEFI\\RES_{%s}" % b["fw_class"],
            "version": version.lstrip("v"), "version_u32": u32, "payload": payload, "payload_kind": kind,
            "sha256": hashlib.sha256(data).hexdigest(), "inf": base + ".inf", "catalog": base + ".cat"}
    with open(os.path.join(out_dir, "package.json"), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=2)
    return info


def sign(out_dir, info, pfx, password_env):
    """Windows runner only. The pfx comes from a CI secret or is made on the runner."""
    if os.name != "nt":
        raise Refused("the catalog can only be made on Windows (Inf2Cat, signtool)")
    subprocess.check_call(["Inf2Cat", "/driver:" + out_dir, "/os:10_VB_ARM64,10_CO_ARM64", "/uselocaltime"])
    cmd = ["signtool", "sign", "/fd", "SHA256", "/f", pfx]
    if os.environ.get(password_env):
        cmd += ["/p", os.environ[password_env]]
    subprocess.check_call(cmd + [os.path.join(out_dir, info["catalog"])])


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--board", required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--payload", required=True, help="release image or capsule file")
    p.add_argument("--out", required=True)
    p.add_argument("--sign-pfx", help="test certificate, Windows only")
    p.add_argument("--pfx-password-env", default="FW_PFX_PASSWORD")
    a = p.parse_args(argv)
    try:
        info = make(a.board, a.version, a.payload, a.out)
        if a.sign_pfx:
            sign(a.out, info, a.sign_pfx, a.pfx_password_env)
    except Refused as e:
        print("refused: %s" % e, file=sys.stderr)
        return 2
    print("%s %s -> %s (%s)" % (info["board"], info["version"], os.path.join(a.out, info["inf"]), info["hardware_id"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
