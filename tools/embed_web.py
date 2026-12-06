# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert
# PlatformIO-Pre-Script:
#  1. Packt die Web-Oberfläche (data/*.html|css|js) gzip-komprimiert in die Firmware
#     (include/web_assets.h, wird automatisch erzeugt). Dadurch gibt es nur noch EINE
#     Datei für Installation und Update – kein separates LittleFS-Abbild mehr nötig.
#  2. Setzt die Firmware-Version (FW_VERSION) aus der Umgebungsvariable FW_VERSION
#     (GitHub Action: Tag-Name) oder aus "git describe".
import gzip
import os
import subprocess

Import("env")  # noqa: F821 – von PlatformIO bereitgestellt

PROJECT_DIR = env.subst("$PROJECT_DIR")  # noqa: F821
DATA_DIR = os.path.join(PROJECT_DIR, "data")
OUT_FILE = os.path.join(PROJECT_DIR, "include", "web_assets.h")

CONTENT_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".svg": "image/svg+xml",
    ".json": "application/json",
}


def firmware_version():
    v = os.environ.get("FW_VERSION", "").strip()
    if v:
        return v
    try:
        return subprocess.check_output(
            ["git", "describe", "--tags", "--always", "--dirty"],
            cwd=PROJECT_DIR, stderr=subprocess.DEVNULL, text=True).strip()
    except Exception:
        return "dev"


def c_ident(name):
    return "asset_" + "".join(ch if ch.isalnum() else "_" for ch in name)


def build_header():
    files = sorted(f for f in os.listdir(DATA_DIR)
                   if os.path.splitext(f)[1] in CONTENT_TYPES)
    lines = [
        "// AUTOMATISCH ERZEUGT von tools/embed_web.py – nicht von Hand bearbeiten!",
        "#pragma once",
        "#include <Arduino.h>",
        "",
        "struct WebAsset {",
        "  const char* path;",
        "  const char* contentType;",
        "  const uint8_t* data;",
        "  size_t size;",
        "};",
        "",
    ]
    entries = []
    for name in files:
        with open(os.path.join(DATA_DIR, name), "rb") as fh:
            raw = fh.read()
        # mtime=0 -> identische Ausgabe bei identischem Inhalt (keine unnötigen Neukompilierungen)
        packed = gzip.compress(raw, compresslevel=9, mtime=0)
        ident = c_ident(name)
        body = ",".join(str(b) for b in packed)
        lines.append(f"// {name}: {len(raw)} Byte -> {len(packed)} Byte gzip")
        lines.append(f"static const uint8_t {ident}[] PROGMEM = {{{body}}};")
        entries.append(f'  {{"/{name}", "{CONTENT_TYPES[os.path.splitext(name)[1]]}", {ident}, sizeof({ident})}},')
    lines.append("")
    lines.append("static const WebAsset WEB_ASSETS[] = {")
    lines.extend(entries)
    lines.append("};")
    lines.append(f"static constexpr size_t WEB_ASSET_COUNT = {len(entries)};")
    lines.append("")
    return "\n".join(lines)


content = build_header()
old = None
if os.path.exists(OUT_FILE):
    with open(OUT_FILE, "r", encoding="utf-8") as fh:
        old = fh.read()
if content != old:
    with open(OUT_FILE, "w", encoding="utf-8") as fh:
        fh.write(content)
    print("[embed_web] include/web_assets.h aktualisiert")

version = firmware_version()
env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(version))])  # noqa: F821
print(f"[embed_web] Firmware-Version: {version}")
