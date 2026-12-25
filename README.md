# WorldBox-Native-Mod

Native (IL2CPP) mod spike for **WorldBox 0.51.4 (725)** —
`com.mkarpenko.worldbox`, Unity IL2CPP.

This repo exists because the Morphe bundle
(`rahmanjimmy504-code/WorldBox-Morphe-Patches` v0.1.0) hit a wall on device:
a re-signed/patched build shows the game's anti-sideload popup —

> **"Thanks for testing! Thank you for testing WorldBox! To unlock the full
> game: delete this APK & download WorldBox from Google Play!"**

That check lives in native C# (it reads Unity's
`Application.installerName`, backed by
`Application_Bindings::GetApplicationInfo().GetInstallerName` → JNI
`PackageManager.getInstallerPackageName` inside `libunity.so`). While that
gate stands, the Java-layer billing fake behind it can't be judged. The
native route bypasses the gate itself, then hooks the premium entitlement
directly (which also sidesteps Unity IAP receipt validation —
`GooglePlayTangle` ships in this build).

## Status

Scaffold / spike stage. Milestones, in order:

1. **CI dump** — Il2CppDumper against the verified 0.51.4 `libil2cpp.so` +
   `global-metadata.dat`, with a strings fallback (the metadata header is
   non-standard — see `docs/FEASIBILITY.md`). Confirms exact signatures:
   installer-check callsite, premium entitlement getter/field,
   `PurchaseListener` validation path, premium SKU ids.
2. **Spike APK** — one hook only: `UnityEngine.Application::get_installerName`
   → `"com.android.vending"`, resolved at runtime by class+method name
   (no RVAs, no dump dependency). Device test: is the popup gone?
3. **Premium hook** — force the entitlement check true (exact target from
   step 1). Device test: premium powers unlocked with the gate bypassed?
4. **No-ads** — follow the premium flag natively, or keep the Morphe
   bundle's SDK load/show neutering (that part of the Morphe bundle works
   regardless).

## Layout

| Path | What |
|---|---|
| `.github/workflows/dump-il2cpp.yml` | Verify inputs (push/PR) + manual dump job |
| `.github/workflows/build-spike.yml` | Manual: NDK-build `libworldboxnative.so`, apktool-patch base APK, repackage + sign a sideload `.apks` release |
| `scripts/extract-inputs.py` | Pull `libil2cpp.so` + `global-metadata.dat` (+ base APK) out of the APKM, SHA-256 verified |
| `mod/` | Native hook library (CMake + Dobby + runtime IL2CPP resolution) |
| `tools/strings-dump.py` | Metadata string-heap dump (works even if the dumper refuses the header) |
| `docs/FEASIBILITY.md` | Full diagnosis and hook plan |
| `input/` | Drop the APKM here as an alternative to the workflow URL input |

## Getting the dump (first step)

1. Push this repo to GitHub.
2. **Actions → "Dump IL2CPP (WorldBox 0.51.4 spike)" → Run workflow**,
   paste a direct-download (`dl=1`) link to the 0.51.4 APKM in `apks_url`
   (or commit the APKM under `input/` — it's ~190 MB, the URL route is
   preferred).
3. Download the `il2cpp-dump-0.51.4` artifact (or the
   `worldbox-strings-0.51.4` fallback artifact) and share `dump.cs` /
   the log back for signature confirmation.

The workflow verifies the APKM SHA-256
(`62db0491bcdac06e52af9be60aab848178f13a9d6059e8878b72e78b1bec2373`)
before extracting anything, so a wrong re-upload fails loudly instead
of silently dumping the wrong build.

## Input hashes (0.51.4 / 725, arm64)

| File | Size | SHA-256 |
|---|---|---|
| APKM bundle | 190,320,343 | `62db0491bcdac06e52af9be60aab848178f13a9d6059e8878b72e78b1bec2373` |
| `base.apk` | 157,156,117 | `ab7c6bab7d2233c26a9e18426aa58dd60fa0ae0ad9be6fa0b2a6673dd8f89c3f` |
| split arm64 | 31,069,381 | `33da19dfcf190b38092cd716836a3d85224d0d3a1fb70eb2c55ba0e471a0edb8` |
| `libil2cpp.so` | 68,093,088 | `1d644b98fec97a35630495c695515861acd2c18209beaae6471a650db65def87` |
| `global-metadata.dat` | 12,878,248 | `0c843e9807d351f193580e178f4826845534cdcd86563e634ca8a48ad3b7bc88` |

## Notes

- Version-locked to this exact build. Any game update invalidates
  signatures until re-dumped.
- The sideload APK is re-signed: it replaces the Play Store install
  (uninstall the original first; saves under
  `Android/data/com.mkarpenko.worldbox/` survive if you don't clear them).
- No tamper-protection libs (no `libpglarmor`) were observed in the arm64
  split, so re-signing tolerance looks better than Vector 2.10.2 — but
  that's only proven on device.
