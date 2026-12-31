#!/usr/bin/env python3
"""
PS3 240p / 288p Native Homebrew Package Builder
Compiles the PPU executable and packages it into a signed retail PS3 .pkg installer.
"""

import argparse
import hashlib
import json
import os
import sys
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
CONTENT_ID = "UP0001-PS240P001_00-PS3240PSWITCH001"
TITLE = "CRT Toolset"
APP_ID = "PS240P001"
APP_VERSION = "01.43"

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()

def main(sdk_path: str, experimental_hd540=False, pid_compatibility=False, display_presets=False, audio_diagnostic=False, xga_presets=False, hdmi_custom=False, sd_timing_fix=False):
    if xga_presets:
        display_presets = True
    if sd_timing_fix:
        # dev5 carries the SD-timing-gate fix on the dev4 (HDMI custom) feature set.
        hdmi_custom = True
    sdk = Path(sdk_path).resolve()
    if not sdk.exists():
        raise FileNotFoundError(f"PS3DK SDK not found at {sdk}")

    build_dir = ROOT / "build"
    app_build_dir = ROOT / "app" / "build"
    staging_dir = build_dir / "staging"
    deliverables_dir = ROOT / "deliverables"
    if experimental_hd540 or pid_compatibility or display_presets or audio_diagnostic or hdmi_custom:
        build_dir = ROOT / "build" / ("hdmi-custom" if hdmi_custom else "hd540" if experimental_hd540 else "audio-diagnostic" if audio_diagnostic else "xga-presets" if xga_presets else "display-presets" if display_presets else "pid-compat")
        app_build_dir = build_dir / "app"
        staging_dir = build_dir / "staging"
        deliverables_dir = build_dir / "deliverables"
    helper = (ROOT / "build/hd540/plugin/vsh_240p.sprx") if experimental_hd540 else (ROOT / "plugin/vsh_240p.sprx")
    version = "01.68" if experimental_hd540 else APP_VERSION
    if pid_compatibility:
        helper = ROOT / "build/pid-compat/plugin/vsh_240p.sprx"
        version = "01.44"
    if audio_diagnostic:
        helper = ROOT / "build/audio-diagnostic/plugin/vsh_240p.sprx"
        version = "01.45"
    if display_presets or hdmi_custom:
        helper = ROOT / "build/pid-compat/plugin/vsh_240p.sprx"
        version = "01.90" if sd_timing_fix else "01.73" if hdmi_custom else "01.71" if xga_presets else "01.70"
        probe = ROOT / ("build/hdmi-custom/plugin/vsh_240p.sprx" if hdmi_custom else "build/xga-probe/plugin/vsh_240p.sprx" if xga_presets else "build/display-probe/plugin/vsh_240p.sprx")
        if not probe.exists():
            raise FileNotFoundError(f"Build the matching preset helper first: {probe}")
    if not helper.exists():
        raise FileNotFoundError(f"Build the matching helper first: {helper}")

    build_dir.mkdir(parents=True, exist_ok=True)
    staging_dir.mkdir(parents=True, exist_ok=True)
    deliverables_dir.mkdir(exist_ok=True)

    # Set up SDK Environment
    env = os.environ.copy()
    env.update({
        "PS3DK": str(sdk),
        "PS3DEV": sdk.as_posix(),
        "PSL1GHT": sdk.as_posix(),
        "PYTHONDONTWRITEBYTECODE": "1"
    })
    env["PATH"] = f"{sdk / 'bin'}{os.pathsep}{sdk / 'ppu' / 'bin'}{os.pathsep}{env.get('PATH', '')}"

    def run(*cmd, cwd=ROOT):
        print(f"[*] Executing: {' '.join(str(c) for c in cmd)}")
        subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, check=True)

    # 1. CMake Configure & Build
    print("\n=== [1/5] Building PPU Executable with CMake ===")
    toolchain_cmake = sdk / "cmake" / "ps3-ppu-toolchain.cmake"
    run("cmake", "-S", ROOT / "app", "-B", app_build_dir, "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain_cmake}",
        f"-DCRT_ENABLE_HD540={'ON' if experimental_hd540 else 'OFF'}",
        f"-DCRT_APP_VERSION={'1.7.0' if sd_timing_fix else '1.6.0-dev4' if hdmi_custom else '1.4.4-rc2' if audio_diagnostic else '1.6.0-dev2' if xga_presets else '1.6.0-dev1' if display_presets else '1.4.4-rc1' if pid_compatibility else ''}",
        f"-DCRT_ENABLE_PRESETS={'ON' if display_presets else 'OFF'}",
        f"-DCRT_ENABLE_XGA={'ON' if xga_presets else 'OFF'}",
        f"-DCRT_ENABLE_CUSTOM_HDMI={'ON' if hdmi_custom else 'OFF'}")
    run("cmake", "--build", app_build_dir, "--target", "ps3-240p-app")

    elf_file = app_build_dir / "ps3-240p-app.elf"
    if not elf_file.exists():
        raise FileNotFoundError(f"Compiled ELF not found at {elf_file}")

    # 2. Prepare PKG Staging Hierarchy
    print("\n=== [2/5] Staging Package Directory Structure ===")
    if staging_dir.exists():
        target = staging_dir.resolve()
        if target.parent != build_dir.resolve() or ROOT.resolve() not in target.parents:
            raise RuntimeError(f"Refusing staging cleanup outside this workspace: {target}")
        shutil.rmtree(staging_dir)
    usr_dir = staging_dir / "USRDIR"
    usr_dir.mkdir(parents=True, exist_ok=True)

    eboot_dst = usr_dir / "EBOOT.BIN"
    sfo_dst = staging_dir / "PARAM.SFO"
    icon_src = ROOT / "app" / "assets" / "ICON0.PNG"
    icon_dst = staging_dir / "ICON0.PNG"

    # 3. Create NPDRM EBOOT.BIN
    print("\n=== [3/5] Packaging NPDRM Signed EBOOT.BIN ===")
    make_self = sdk / "bin" / "make_self_npdrm.exe"
    run(make_self, elf_file, eboot_dst, CONTENT_ID)

    # 4. Generate PARAM.SFO
    print("\n=== [4/5] Generating PARAM.SFO ===")
    sfo_tool = sdk / "bin" / "sfo.exe"
    sfo_xml = sdk / "bin" / "sfo.xml"
    run(sfo_tool, "--title", TITLE, "--appid", APP_ID, "-f", sfo_xml, sfo_dst)
    run(sfo_tool, "set", sfo_dst, f"APP_VER={version}", "--out", sfo_dst)
    run(sfo_tool, "validate", sfo_dst)

    # Copy Icon & Extras
    if icon_src.exists():
        shutil.copyfile(icon_src, icon_dst)
    shutil.copyfile(ROOT / "app" / "BuzzBridge-LICENSE", usr_dir / "BuzzBridge-LICENSE.txt")
    shutil.copyfile(helper, usr_dir / "vsh_240p.sprx")
    # Third-party SCART RGB DVD plugin (WeebLabs, MIT), shipped unmodified.
    weeb = ROOT / "app" / "assets" / "third_party" / "weeblabs"
    shutil.copyfile(weeb / "disc_rgb_fix.sprx", usr_dir / "disc_rgb_fix.sprx")
    shutil.copyfile(weeb / "LICENSE.txt", usr_dir / "WeebLabs-LICENSE.txt")
    # PS1 240p/480i switcher (docs/PS1_MODE_SWITCH.md), built from this tree.
    run(sys.executable, "-B", ROOT / "experiments/ps1_switch/build.py", "--auto")
    shutil.copyfile(ROOT / "build/ps1-auto/plugin/crt_ps1_auto.sprx", usr_dir / "crt_ps1_auto.sprx")
    if display_presets or hdmi_custom:
        probe_name = "crt_hdmi_custom.sprx" if hdmi_custom else "crt_xga_probe.sprx" if xga_presets else "crt_display_probe.sprx"
        shutil.copyfile(probe, usr_dir / probe_name)

    # 5. Build and Finalize PKG
    print("\n=== [5/5] Building & Finalizing PS3 PKG ===")
    pkg_tool = sdk / "bin" / "pkg.exe"
    finalize_tool = sdk / "bin" / "package_finalize.exe"
    out_pkg = deliverables_dir / ("CRT-Toolset-1.5.0-dev19.pkg" if experimental_hd540 else "CRT-Toolset.pkg")
    if pid_compatibility:
        out_pkg = deliverables_dir / "CRT-Toolset-1.4.4-rc1.pkg"
    if audio_diagnostic:
        out_pkg = deliverables_dir / "CRT-Toolset-1.4.4-rc2.pkg"

    if display_presets:
        out_pkg = deliverables_dir / ("CRT-Toolset-1.6.0-dev2.pkg" if xga_presets else "CRT-Toolset-1.6.0-dev1.pkg")
    if hdmi_custom:
        out_pkg = deliverables_dir / "CRT-Toolset-1.6.0-dev4.pkg"
    if sd_timing_fix:
        out_pkg = deliverables_dir / "CRT-Toolset-1.7.0.pkg"

    run(pkg_tool, "--contentid", CONTENT_ID, f"{staging_dir}/", out_pkg)
    run(finalize_tool, out_pkg)

    # 6. Verify PKG Acceptance
    from pkg_inspect import members
    packaged = members(out_pkg)
    assert "USRDIR/EBOOT.BIN" in packaged
    assert "PARAM.SFO" in packaged
    assert "ICON0.PNG" in packaged
    assert "USRDIR/BuzzBridge-LICENSE.txt" in packaged
    assert "USRDIR/vsh_240p.sprx" in packaged
    if display_presets or hdmi_custom:
        assert packaged["USRDIR/" + probe_name] == probe.read_bytes()
    for name, data in packaged.items():
        original = (staging_dir / name).read_bytes()
        if name == "USRDIR/EBOOT.BIN":
            # PS3DK packaging/finalization can append zero padding to SELF.
            # Require the complete original executable and a zero-only tail.
            assert data.startswith(original)
            assert not any(data[len(original):])
        else:
            assert data == original, f"Packaged content differs: {name}"
    print(f"[*] Package acceptance verified: {len(packaged)} files decrypted cleanly")

    # Copy raw deliverables
    shutil.copyfile(elf_file, deliverables_dir / "ps3-240p-app.elf")
    (deliverables_dir / "EBOOT.BIN").write_bytes(packaged["USRDIR/EBOOT.BIN"])

    # Generate Manifest
    pkg_sha = sha256_file(out_pkg)
    pkg_size = out_pkg.stat().st_size
    manifest = {
        "title": TITLE,
        "content_id": CONTENT_ID,
        "app_id": APP_ID,
        "app_version": version,
        "experimental_hd540": experimental_hd540,
        "pid_compatibility": pid_compatibility,
        "display_presets": display_presets,
        "xga_presets": xga_presets,
        "hdmi_custom": hdmi_custom,
        "audio_diagnostic": audio_diagnostic,
        "validation": "Host/package checks only; experimental HDMI 540p waveform and recovery unverified" if experimental_hd540 else "Proportional 240p/288p typography with non-overlapping line spacing and CRT overscan margins",
        "package": out_pkg.name,
        "size_bytes": pkg_size,
        "sha256": pkg_sha,
        "files": [
            {"file": name, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            for name, data in sorted(packaged.items())
        ]
    }
    if pid_compatibility:
        manifest["validation"] = "Bounded sysmgr discovery host/private-firmware checks; external CECH-2004A compatibility unverified"
    if audio_diagnostic:
        manifest["validation"] = "SD PID-compatible diagnostic with read-only bounded PS1 config logger; host/loader/package checks only, no verified audio fix"

    if display_presets:
        manifest["validation"] = "Timed HDMI preset development build; XGA uses guarded CFW RAM patches" if xga_presets else "Timed native HDMI preset development build; verify menu and receiver behavior separately"
    if hdmi_custom:
        manifest["validation"] = "Session HDMI confirmation/enforcement edition; package checks do not establish live controller, mode or game compatibility"

    manifest_path = deliverables_dir / "package_manifest.json"
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)

    print("\n" + "=" * 60)
    print("  PS3 240p / 288p Switcher PKG Built Successfully!")
    print("=" * 60)
    print(f"Deliverable : {out_pkg}")
    print(f"Package Size: {pkg_size:,} bytes")
    print(f"SHA-256     : {pkg_sha}")
    print(f"Manifest    : {manifest_path}")
    print("=" * 60)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Build PS3 240p Application PKG")
    parser.add_argument("--sdk", default=os.environ.get("PS3DK", r"E:\tools\ps3dk\ps3-sdk-v0.26.0-windows-x86_64"),
                        help="Path to PS3DK root directory")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--experimental-hd540", action="store_true",
                        help="Build a separate development package under build/hd540 without replacing release assets")
    variants.add_argument("--pid-compatibility", action="store_true",
                          help="Build SD-only v1.4.4-rc1 under build/pid-compat without replacing release assets")
    variants.add_argument("--display-presets", action="store_true", help="Build isolated timed PC preset menu under build/display-presets")
    variants.add_argument("--xga-presets", action="store_true", help="Build isolated CFW XGA plus native PC preset menu under build/xga-presets")
    variants.add_argument("--hdmi-custom", action="store_true", help="Build unified HDMI confirmation/enforcement development app")
    variants.add_argument("--audio-diagnostic", action="store_true", help="Build isolated SD v1.4.4-rc2 with bounded read-only PS1 audio diagnostics")
    variants.add_argument("--sd-timing-fix", action="store_true", help="Build the current release (all features, relaxed single-SD-family timing gate)")
    args = parser.parse_args()
    main(args.sdk, args.experimental_hd540, args.pid_compatibility, args.display_presets, args.audio_diagnostic, args.xga_presets, args.hdmi_custom, args.sd_timing_fix)
