"""Reproducible build of the VSH resident 240p enforcer plugin.

Offline only: compiles, packs and signs plugin/vsh_240p.sprx. It never
contacts a console.

The linker script and the PRX packer/signer are reused read-only from the
sibling project (buzz-pad-bridge/ps3/plugin), which owns the proven
implementation of the native PRX container and the VSH self-signing.
"""
import argparse
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
PLUGIN = ROOT / "plugin"
SIBLING = pathlib.Path(r"C:\Users\remus\buzz-pad-bridge\ps3\plugin")
SDK = pathlib.Path(os.environ.get("PS3DK", r"E:\Tools\ps3dk\ps3-sdk-v0.26.0-windows-x86_64"))

SOURCE = PLUGIN / "vsh_240p.c"
ELF = PLUGIN / "vsh_240p.elf"
PRX = PLUGIN / "vsh_240p.prx"
SPRX = PLUGIN / "vsh_240p.sprx"

# Module-info version byte. The packer's generic fallback is 4, but the only
# VSH plugin proven to load on this console/toolchain (the sibling helper
# ps3buzz_vsh) uses 3. Match the proven value instead of the untested one.
MODULE_INFO_MINOR = 3

# Same flags as the verified build: strict warnings, no unwind tables, and a
# 16-byte page size so the native PRX packer's segment layout stays valid.
CFLAGS = [
    "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
    "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
]


def run(*args, env=None):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True, env=env)


def sha256(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def main():
    global ELF, PRX, SPRX, SOURCE
    parser = argparse.ArgumentParser()
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--experimental-hd540", action="store_true",
                        help="Build experimental helper under build/hd540; preserve the release helper")
    variants.add_argument("--hd540-component", action="store_true",
                          help="Build isolated component (AV MULTI) 540p helper crt_hd540c under build/hd540-component")
    variants.add_argument("--pid-compatibility", action="store_true",
                          help="Build the SD PID compatibility helper under build/pid-compat")
    variants.add_argument("--audio-diagnostic", action="store_true",
                          help="Build SD-only bounded PS1 audio logger under build/audio-diagnostic")
    variants.add_argument("--display-probe", action="store_true",
                          help="Build standalone timed native PC-mode probe under build/display-probe")
    variants.add_argument("--xga-probe", action="store_true", help="Build isolated CFW-only fixed-clock XGA/scaler probe")
    variants.add_argument("--xga70-probe", action="store_true", help="XGA probe plus untested profile 10, 1024x768 at ~69.4 Hz (docs/VGA_70HZ.md)")
    variants.add_argument("--hdmi-custom", action="store_true", help="Build session HDMI confirmation/enforcement helper")
    parser.add_argument("--diag-hd-wrapper", action="store_true", help="With --hdmi-custom: use the dev19 540p cache wrapper; XGA cache profiles refused")
    variants.add_argument("--hdmi-lowline", action="store_true",
                          help="Build isolated stock SD HDMI controls under build/hdmi-lowline")
    variants.add_argument("--scart-probe", action="store_true",
                          help="Build isolated SCART RGB DVD colour-space probe under build/scart-probe")
    parser.add_argument("--name", default="vsh_240p")
    parser.add_argument("--keep-elf", action="store_true",
                        help="Keep the intermediate ELF (default: keep it, it is the packer input)")
    args = parser.parse_args()
    args.xga_probe |= args.xga70_probe
    component = args.hd540_component
    if component:
        args.experimental_hd540 = True
        if args.name == "vsh_240p":
            args.name = "crt_hd540c"
    if args.hdmi_lowline:
        directory = ROOT / "build/hdmi-lowline/plugin"
        directory.mkdir(parents=True, exist_ok=True)
        ELF, PRX, SPRX = (directory / ("vsh_240p" + suffix) for suffix in (".elf", ".prx", ".sprx"))
        SOURCE = ROOT / "experiments/hdmi_lowline/plugin.c"
        if args.name == "vsh_240p":
            args.name = "crt_lowline"
    if args.scart_probe:
        directory = ROOT / "build/scart-probe/plugin"
        directory.mkdir(parents=True, exist_ok=True)
        ELF, PRX, SPRX = (directory / ("vsh_240p" + suffix) for suffix in (".elf", ".prx", ".sprx"))
        SOURCE = ROOT / "experiments/scart_rgb/plugin.c"
        if args.name == "vsh_240p":
            args.name = "crt_scart_probe"
    if args.experimental_hd540:
        from build_hd540_cache import build
        build()
    if args.xga_probe:
        from build_xga_cache import build
        build()
    if args.hdmi_custom:
        from build_xga_cache import build
        build(custom=True)
        if args.diag_hd_wrapper:
            from build_hd540_cache import build as build_hd
            build_hd()
        directory = ROOT / "build/hdmi-custom/plugin"
        directory.mkdir(parents=True, exist_ok=True)
        ELF, PRX, SPRX = (directory / ("vsh_240p" + suffix) for suffix in (".elf", ".prx", ".sprx"))
        SOURCE = ROOT / "experiments/hdmi_custom/plugin.c"
        if args.name == "vsh_240p":
            args.name = "crt_hdmi_custom"
    if args.experimental_hd540 or args.pid_compatibility or args.display_probe or args.xga_probe or args.audio_diagnostic:
        directory = ROOT / "build" / ("hd540-component" if component else "hd540" if args.experimental_hd540 else "audio-diagnostic" if args.audio_diagnostic else "xga70-probe" if args.xga70_probe else "xga-probe" if args.xga_probe else "display-probe" if args.display_probe else "pid-compat") / "plugin"
        directory.mkdir(parents=True, exist_ok=True)
        ELF, PRX, SPRX = (directory / ("vsh_240p" + suffix) for suffix in (".elf", ".prx", ".sprx"))
    if args.display_probe or args.xga_probe:
        SOURCE = ROOT / "experiments/display_probe/plugin.c"
        if args.name == "vsh_240p":
            args.name = "crt_xga_probe" if args.xga_probe else "crt_display_probe"

    gcc = SDK / "ppu" / "bin" / "ppu-gcc.exe"
    linker = SIBLING / "game" / "native-prx.ld"
    for required in (gcc, linker, SDK / "ppu" / "lib" / "lv2-prx.specs",
                     SDK / "ppu" / "lib" / "lv2-prx-crt.o", SOURCE):
        if not required.exists():
            sys.exit(f"missing build input: {required}")

    compile_cmd = [
        gcc, *CFLAGS,
        f"-specs={SDK / 'ppu' / 'lib' / 'lv2-prx.specs'}",
        "-nostartfiles",
        "-Wl,-q", "-Wl,-z,max-page-size=16",
        f"-Wl,-T,{linker.as_posix()}",
        "-Wl,--gc-sections",
        SOURCE,
        PLUGIN / "vsh_video.c",
        PLUGIN / "vsh_gamma.c",
        ROOT / "app/source/sysmgr.c",
        PLUGIN / "gamma_service.c",
        SDK / "ppu" / "lib" / "lv2-prx-crt.o",
        "-lio",
        "-o", ELF,
    ]
    if args.display_probe or args.xga_probe:
        for old in (PLUGIN / "vsh_gamma.c", ROOT / "app/source/sysmgr.c", PLUGIN / "gamma_service.c"):
            compile_cmd.remove(old)
        compile_cmd += [ROOT / "experiments/display_probe/native.c", ROOT / "experiments/display_probe/service.c"]
    if args.xga_probe:
        compile_cmd[1:1] = ["-DCRT_XGA_PROBE=1"] + (["-DCRT_XGA_70HZ=1"] if args.xga70_probe else [])
        compile_cmd += [ROOT / "experiments/display_probe/xga_patch.c", ROOT / "experiments/display_probe/xga_source.c", ROOT / "app/source/sysmgr.c", ROOT / "app/source/lv1_patch.c", ROOT / "app/source/hd540_cache.c"]
    if args.hdmi_custom:
        compile_cmd[1:1] = ["-DCRT_CUSTOM_HDMI=1", "-DCRT_XGA_PROBE=1"] + (["-DCRT_DIAG_HD_WRAPPER=1"] if args.diag_hd_wrapper else [])
        for old in (PLUGIN / "vsh_gamma.c", PLUGIN / "gamma_service.c"):
            compile_cmd.remove(old)
        compile_cmd += [ROOT / ("experiments/hdmi_custom/" + name + ".c") for name in ("service", "backend", "input", "confirm", "video")]
        compile_cmd += [ROOT / ("experiments/display_probe/" + name + ".c") for name in ("native", "service", "xga_patch", "xga_source")]
        compile_cmd += [PLUGIN / "vsh_hd540.c", PLUGIN / "hd540_service.c"]
        compile_cmd += [ROOT / ("app/source/" + name + ".c") for name in ("lv1_patch", "hd540_cache", "hd540_patch", "hd540_hdmi", "hd540_scale")]
    if args.hdmi_lowline:
        for old in (PLUGIN / "vsh_gamma.c", PLUGIN / "gamma_service.c"):
            compile_cmd.remove(old)
        compile_cmd += [ROOT / "experiments/hdmi_lowline/native.c",
                        ROOT / "experiments/hdmi_lowline/service.c",
                        ROOT / "app/source/hdmi_low_tables.c", ROOT / "app/source/lv1_patch.c",
                        ROOT / "app/source/hd540_scale.c", ROOT / "app/source/hd540_cache.c"]
    if args.scart_probe:
        for old in (PLUGIN / "vsh_video.c", PLUGIN / "vsh_gamma.c", PLUGIN / "gamma_service.c"):
            compile_cmd.remove(old)
        # sysmgr.c stays (LV1 discovery); add the LV1 AV-context resolver.
        compile_cmd += [ROOT / "app/source/lv1_patch.c"]
    if args.audio_diagnostic:
        compile_cmd[1:1] = ["-DCRT_PS1_AUDIO_DIAGNOSTIC=1"]
        compile_cmd += [PLUGIN / "ps1_audio_log.c", PLUGIN / "vsh_ps1_audio_log.c"]
    if args.experimental_hd540:
        compile_cmd[1:1] = ["-DCRT_ENABLE_HD540=1"] + (["-DCRT_HD540_COMPONENT=1"] if component else [])
        compile_cmd += [PLUGIN / "vsh_hd540.c", PLUGIN / "hd540_service.c",
                        ROOT / "app/source/hd540_patch.c", ROOT / "app/source/hd540_hdmi.c", ROOT / "app/source/hd540_scale.c", ROOT / "app/source/hd540_cache.c",
                        ROOT / "app/source/lv1_patch.c"]
    print("compiling:", " ".join(str(c) for c in compile_cmd))
    # The SDK's specs file resolves its own include paths from PS3DK.
    env = dict(os.environ)
    env["PS3DK"] = str(SDK)
    run(*compile_cmd, env=env)

    run(sys.executable, "-B", SIBLING / "tools" / "native_prx.py",
        ELF, PRX, "--name", args.name,
        "--start", "module_start", "--stop", "module_stop")

    # Align the module-info version byte with the proven VSH helper.
    layout = json.loads(pathlib.Path(str(PRX) + ".layout.json").read_text())
    info = layout["module_info_file_offset"]
    prx = bytearray(PRX.read_bytes())
    if prx[info + 3] != MODULE_INFO_MINOR:
        prx[info + 3] = MODULE_INFO_MINOR
        PRX.write_bytes(bytes(prx))
        print(f"module-info minor version set to {MODULE_INFO_MINOR}")
    else:
        print(f"module-info minor version already {MODULE_INFO_MINOR}")

    run(sys.executable, "-B", SIBLING / "tools" / "sign_native_self.py", PRX, SPRX, "--vsh")

    print()
    print("=" * 60)
    print(f"VSH plugin built: {SPRX}")
    print(f"Bytes  : {SPRX.stat().st_size}")
    print(f"SHA-256: {sha256(SPRX)}")
    print("=" * 60)


if __name__ == "__main__":
    main()
