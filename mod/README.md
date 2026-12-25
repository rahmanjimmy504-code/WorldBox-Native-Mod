# mod/ — libworldboxnative.so

Native hook library, built with the Android NDK (arm64-v8a) via CMake.

Approach: **runtime IL2CPP resolution** — the library waits for
`libil2cpp.so`, resolves the `il2cpp_*` API by `dlsym`, finds classes by
name across loaded assemblies, and hooks methods by name with Dobby.
No RVAs, so no dump dependency and loud failures (logcat tag
`WorldBoxNative`) instead of wrong-offset crashes.

Current hook: `UnityEngine.Application::get_installerName` →
`"com.android.vending"` (the anti-sideload popup spike — see
`../docs/FEASIBILITY.md`).

Build (CI does this; locally needs NDK r26+):

```bash
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
cmake --build build -j
# -> build/libworldboxnative.so
```
