# HEN status — December 2026

One-page update to the HEN investigation (`HEN_PORT_PLAN.md`,
`HEN_SUPPORT.md`, `HEN_ALTERNATIVE_PATHS.md`, `HEN_NATIVE_FEATURES.md`,
`HEN_DIAGNOSTIC.md`, `HEN_240P_PORT_ANALYSIS_2026-11-25.md`). Offline desk
review on 2026-12-24; no console contact. Claim labels: PROVEN (checked by me
in source/binary) / INFERRED / CLAIMED (a source says so) / UNKNOWN.

## What changed since November

The November verdict was "no 240p/288p route on ordinary HEN" because the
project needs LV1 read/write and plain HEN has no LV1 transport. That premise
changed on 2026-12 with a **software** LV1 exploit.

- **PROVEN (public source):** `sagemono/Frameshift` is an LV1 write primitive
  reachable from an unprivileged application through a bug in the hypervisor's
  periodic tracer. It installs LV1 peek/poke and exits; GPL-3.0; releases
  v1.0.0 (2026-12-05) and v1.1.0 (2026-12-09).
  <https://github.com/sagemono/Frameshift> — README: "An lv1 write primitive on
  the PlayStation 3, from an unprivileged application, through a bug in the
  hypervisor's periodic tracer." Write-up: <https://sage.derg.lol/2026/frameshift/>.
- **PROVEN (public source):** PS3HEN merged "Initial frameshift support"
  (PR #82, merged 2026-12-08) and later LV1 fixes through 2026-12-13. The HEN
  plugin runs the exploit on HEN enable via the XAI action
  `hen_lv1_run_exploit` when the toggle file
  `/dev_hdd0/hen/toggles/frameshift.on` exists, then sets an LV1 marker at real
  address `0x250 = 0xddccbbaa44332211` and detects it.
  <https://github.com/PS3Xploit/PS3HEN/pull/82>,
  `henplugin/main.c`, `payload/main.c` (`is_hen_lv1`, `BadWDSD_TryInstallHvcall`,
  `SYSCALL8_OPCODE_INSTALL_HEN_HVCALL 0x1340`).
- **Unchanged:** `aomsin2526/BadWDSD` is still a soldered RP2040 modchip (25xx,
  30xx, all 4xxx NOR; 4xxx eMMC supported with quirks) that installs qCFW
  (brick risk on a bad flash — flash/bootloader writes stay out of this project
  by rule, information only). WeebLabs `disc_rgb_fix` is still v2.1.3.
  <https://github.com/aomsin2526/BadWDSD>.

## Frameshift facts (PROVEN by reading README, write-up, header, HEN diff)

- **Firmware / console:** retail **CEX 4.93** with HEN (DEX needs a rebuild).
  Needs LV2 syscalls 6 and 7 open — that is what installs its hypercall route.
  Addresses are hardcoded for 4.93 and hold unchanged 4.55–4.93 (one retail LV1
  binary); below 4.55 the aim must be recomputed.
- **Install / start:** the repo build stops at a signed APP self and does not
  automate the NPDRM `.pkg`. PS3HEN has its own integration (toggle file above,
  run on HEN enable), merged in December 2026 after the 3.60 release commit of
  2026-09-17. **UNKNOWN:** which published HEN build contains it. **Must be re-run every
  boot.**
- **Persistence / flash:** none. "Nothing is written to storage and nothing
  survives a power cycle." No flash or bootloader write.
- **LV1 interface exposed:** LV1 peek/poke at hypercalls **182/183** (Cobra/CFW
  convention) **and 34/35** (HEN/BadWDSD convention), so tools of either
  convention work. PS3HEN wires these under syscall 8 PS3MAPI `0x1008/0x1009`
  and raw syscalls 8/9 — the same calls this project already issues.
- **Reliability / risk:** about two-thirds of launches succeed on retail 4.93
  (author's conditional estimate 65.5%). A failed launch either does nothing
  (retry) or **hangs** the console (LV1 livelock, "behaves exactly
  like a YLOD", power button to recover). README: "Nothing is damaged and nothing
  is written to storage". Not a permanent brick. **INFERRED:** a forced power-off
  still carries the usual risk for files being written at that moment.
- **Not for CFW:** a CFW console already runs a patched LV1 that answers
  182/183. Write-up: "On CFW there is no reason to run this at all."
- **Licence:** GPL-3.0. This project does **not** bundle or ship it; it is a
  separate third-party exploit the user runs at their own risk.

## Does the released app work on HEN?

- **PROVEN (source):** our LV1 transport is `read_mapi`/`write_mapi`
  (`lv2syscall3(8,0x7777,0x1008,a)` / `lv2syscall4(8,0x7777,0x1009,a,v)`,
  `app/source/main.c:158-161`) with a `read_cfw`/`write_cfw` syscall 8/9
  fallback (`:162-165`); the VSH helpers use the same `0x1008/0x1009`
  (`plugin/vsh_gamma.c:23`, `plugin/vsh_hd540.c:68,77`). Because `0x7777 & 3 ≠ 0`,
  the PS3MAPI call bypasses HEN's `tmp_lv1peek` fast path and lands in
  `PS3MAPI_OPCODE_LV1_PEEK → lv1_peekd` / `LV1_POKE → lv1_poked`. Those are
  the functions that use the hypercalls Frameshift installs. So on a Frameshift-active HEN
  console the `backend=1` (PS3MAPI) path functions with **no app change**.
- **PROVEN (source):** on plain HEN with no exploit, `lv1_peekd/lv1_poked`
  gate on `lv1_test_peekpoke()` (hvcalls not installed), so reads return 0,
  `sysmgr_discover` refuses ("LV1 process pointers all zero"), `inspect()`
  returns −1, and the app shows "Memory unavailable" with **no writes**. The
  app already degrades safely.
- **CLAIMED (one r/crtgaming user, ~2026-12-18):** CRT Toolset works on a HEN
  console after running Frameshift; 288p/PAL SNES content ran in RetroArch and
  RetroXMB. Console model, firmware and app version were not given. The same
  user confirms issue #7 (240p does not switch automatically for 480i games such
  as Tekken 3). Treat as one unverified report.

### Per-feature yes/no (Frameshift-active HEN, retail 4.93)

| Feature | HEN verdict | Basis |
|---|---|---|
| 240p / 288p SD timing + enforcer | **Likely yes** | PROVEN transport match; CLAIMED user report. Fingerprint caveat below. |
| 15 kHz SNES 256 width (7 `lv1.elf` core writes) | **Likely yes** | Frameshift 182/183 give arbitrary LV1 real write; CLAIMED PAL SNES. |
| HDMI 240p/288p low-line, stock 480i/576i, native gamma, geometry, shaders | **Likely yes** | Same LV1 transport as CFW. |
| Saved SD boot default | **No / unchanged** | Needs webMAN named-key `xregistry` (`DEBUG_XREGISTRY`), independent of LV1. |
| Plain HEN **without** Frameshift (or BadWDSD) | **No** | No LV1 transport; safe "Memory unavailable". November verdict still holds. |

- **Fingerprint caveat (UNKNOWN → now CLAIMED-working):** our `sysmgr_ss` and
  `lv1.elf` constants come from a private **CFW 4.93** binary. Retail LV1 is one
  binary from 4.55 to 4.93 (**CLAIMED**, Frameshift write-up). Whether the
  `sysmgr_ss` identity hash matches on a HEN console was untested. The user report is
  the first (CLAIMED) evidence it matches; still not independently verified.

## Guard / safety note (revises the November proposal)

- The earlier idea — detect HEN via syscall 8 `0x1337` and **refuse** before
  `inspect()` — is now **wrong** and must **not** be added: it would block
  Frameshift users, who are on HEN but do have LV1 access. Any gate must key on
  *LV1-access-present* (CFW Cobra, or the Frameshift/BadWDSD markers at LV1
  `0x250`/`0x240`), not on HEN identity.
- No hard guard is required: startup is already LV1-free ("UI ready; LV1
  inspection deferred until selected", `app/source/main.c`), every LV1 op is
  behind an explicit Test / Recheck choice, and the app fails safe to "Memory
  unavailable" when reads return 0.
- **INFERRED (benign):** the AGENTS caution that `lv1_peekd` runs a poke precheck
  (`lv1_badwdsd_poke64(0,0)`, hvcall 35) still applies, but PS3HEN's own
  `henplugin` issues `lv1_peek(0x240)`/`(0x250)` on every HEN enable without
  harming plain consoles, and slots 34–38 are stub slots the exploit repurposes.
  A conservative zero-LV1 gate, if still wanted, belongs in the isolated
  diagnostic, not as an app refusal. Optional UX-only improvement: when
  `inspect()` fails on HEN, say "HEN needs Frameshift active" in the status text.

## Steps for a HEN tester (no-LV1 diagnostic first)

1. On idle XMB (HEN enabled, nothing else running), install the public,
   zero-LV1 diagnostic and run it once; it returns by itself.
   - `build/hen-diagnostic-public/deliverables/CRT-Public-Video-Diagnostic-0.1.0.pkg`
     (`CRTHEN002`, 113120 bytes, SHA-256
     `7dd39575c1c90e4259c4a6cb6c825bf5099ac5accbd1381f57f18c1e52dcf10f`).
     Report: `/dev_hdd0/tmp/crt_hen_diagnostic_public.json`.
   - The identity-only build is
     `build/hen-diagnostic/deliverables/CRT-HEN-Diagnostic-0.1.0.pkg`
     (`CRTHEN001`, 114128 bytes, SHA-256
     `07c1081af1b0e3193c905d5262a96e649ea9f119862bb0d679a044db941b219b`),
     report `/dev_hdd0/tmp/crt_hen_diagnostic.json`. Both pass the host suite
     (`tests/test_hen_diagnostic.py`, `--public-only`,
     `experiments/hen_diagnostic/test_native_features.py`) and request zero LV1
     operations.
2. Only if the tester chooses to: run Frameshift (via the PS3HEN toggle) to make
   LV1 peek/poke live for that boot. This is a third-party exploit with a hang
   risk; it is the tester's own decision, not driven by this project.
3. With LV1 active, run CRT Toolset's 240p/288p test and keep the 15-second
   confirmation only if the picture is correct; save
   `/dev_hdd0/tmp/ps3_240p.log` and the `backend=`/`NTSC=`/`PAL=` lines.
4. Reboot clears both Frameshift and any RAM timing edits.
