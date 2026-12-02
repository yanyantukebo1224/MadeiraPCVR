#!/usr/bin/env python3
"""Apply the OpenXR DXMT export patch using verified EOF anchors.

The upstream pinned files are byte-for-byte equivalent in content but their
hunk metadata/whitespace has drifted. Avoid fuzzy patch placement: only append
the exports when the expected namespace/export-table anchors are present.
"""
from pathlib import Path
import re
import sys


def main():
    if len(sys.argv) not in (3, 4):
        raise SystemExit("usage: apply-openxr-export.py DXMT_ROOT PATCH_FILE [--revert]")
    root, patch_path = Path(sys.argv[1]), Path(sys.argv[2])
    revert = len(sys.argv) == 4 and sys.argv[3] == "--revert"
    patch = patch_path.read_text()
    sections = re.split(r"(?=^diff --git )", patch, flags=re.M)
    changed = []
    for section in sections:
        if not section.startswith("diff --git "):
            continue
        match = re.search(r"^\+\+\+ b/(.+)$", section, re.M)
        if not match:
            raise SystemExit("patch section has no destination path")
        relative = match.group(1)
        additions = [line[1:] for line in section.splitlines()
                     if line.startswith("+") and not line.startswith("+++")]
        if not additions:
            continue
        path = root / relative
        text = path.read_text()
        marker = ("madeira_dxmt_get_metal_texture_handle"
                  if relative.endswith("d3d11_texture_device.cpp")
                  else "madeira_dxmt_get_shared_event_info")
        if relative.endswith("d3d11_texture_device.cpp"):
            anchor = "} // namespace dxmt"
        elif relative.endswith("d3d11.def"):
            anchor = "D3D11On12CreateDevice @24"
        else:
            raise SystemExit(f"unexpected OpenXR export target: {relative}")
        payload = "\n".join(additions)
        if revert:
            if marker not in text:
                continue
            if not text.rstrip().endswith(payload):
                raise SystemExit(f"refusing to revert {relative}: export block is not at EOF")
            path.write_text(text.rstrip()[:-len(payload)].rstrip() + "\n")
            changed.append(relative)
            continue
        if marker in text:
            continue
        if not text.rstrip().endswith(anchor):
            raise SystemExit(f"refusing to patch {relative}: expected EOF anchor not found")
        path.write_text(text.rstrip() + "\n" + payload + "\n")
        changed.append(relative)
    if not changed:
        print("DXMT OpenXR exports already in requested state")
    else:
        action = "Reverted" if revert else "Applied"
        print(action + " DXMT OpenXR exports: " + ", ".join(changed))


if __name__ == "__main__":
    main()
