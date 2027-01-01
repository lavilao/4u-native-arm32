# The 32-bit (armeabi-v7a) build

This fork runs the native app on 32-bit Android phones: the Redmi 9A (Helio G25, a 32-bit
userspace, Vulkan 1.1) that the port was made for, and any armv7 phone with a Vulkan 1.1 driver.

```
ANDROID_ABI=armeabi-v7a sh scripts/build_sdl3.sh
ANDROID_ABI=armeabi-v7a sh scripts/build_apk.sh
```

Run "The Android APKs" GitHub Actions workflow to build the armeabi-v7a APK. The on-phone builder
works there too: run "The 32-bit builder's CPython" once (first time only), which builds CPython
for Android's arm with python.org's own recipe (python.org publishes Android builds for aarch64
and x86_64 only) and puts it on the `builder-tools` release; the APK workflow pins its SHA-256 into
the APK. Zig's armv7l wheel (PyPI, static musl: it runs on Android as the aarch64 one does) needs
no such step.

APK builds from `main` and `perf/arm32-before-upstream` are published on the
[Releases page](../../releases), with a separate prerelease for each commit:
`arm32-v<version>-<commit>`. Each app release contains that build's APK, and its
notes identify the branch, full commit and CI results. Re-running a commit updates
only its own release. Other branches keep their APK in the workflow's artifacts.
The `builder-tools` release is reserved for CPython and other builder dependencies.

## What differs from the arm64 build

The guest is 32-bit ARM either way — the recompiled C of the game's code is the same — so the port
is the host's side:

- **Guest memory** (`mh4n/native/include/mh4n/memory.h`): a 64-bit host reserves the guest's whole
  4 GiB address space; a 32-bit host has no 4 GiB to give, and reserves only the 1 GiB the 3DS
  kernel manages (the New 3DS limit) plus the 64 KiB guard. Nothing beyond that range can be
  mapped, and a stray guest address beyond it wraps the host's 32-bit pointer arithmetic to below
  the reservation and faults there, loudly.
- **Fibers** (`mh4n/port/src/fiber.cpp`, `fiber_arm32.S`): the same context switch for the AAPCS
  registers of a 32-bit thread (r4-r11, sp, lr, d8-d15). The icache needs no flush: the game's
  code is compiled ahead of time, not written at run time.
- **The code library's build** (`mh4n/tools/recomp/build.py`): the compiler target is
  `armv7a-linux-androideabi29` (clang) or `arm-linux-android -mcpu=cortex_a7+neon -mfpu=neon-vfpv4
  -mfloat-abi=softfp` (Zig 0.13, which has no armv7a triple and whose arm default predates ARMv7);
  the library check reads the ELF as Elf32/ARM, and Zig's compiler_rt rides along beside
  `-nostdlib`, so the u64 helpers of the host (`__aeabi_uldivmod` and friends) are in the library
  instead of imports. The phone's own architecture is picked from `uname` (a PC cross-building can
  `MH4N_ANDROID_ARCH=arm`). The Android app and its game-folder check accept this ELF32/ARM library on a 32-bit
  build; the 64-bit app continues to require ELF64/AArch64.
- **The builder's launchers** (`app_native/builder/toolrun.c`): the loader that runs Zig's static
  program in the app's address space reads a 32-bit ARM ELF, lays out the stack and the auxiliary
  vector with 32-bit words, and enters in ARM or Thumb mode as the entry says.
- **The GPU backend** (patches 24 and 26 of the vendored plume): the instance negotiates Vulkan
  1.2 when the loader supports it, and retries 1.1 if the driver refuses it. Core timeline
  semaphores require both the instance and the device to support 1.2, with valid entry points;
  the 1.1 path uses fences and SPIR-V 1.3. The allocator also respects the lower negotiated
  version, while newer drivers keep their supported 1.2 path.
- **libadrenotools** builds for armeabi-v7a, but its linker-namespace bypass currently supports only
  arm64: Android's 32-bit `dlopen` uses a compact PLT trampoline that the bypass's ARM64 code scan
  cannot resolve safely. On arm32 the bypass stays disabled, so custom GPU-driver hooks are
  unavailable; the app uses the system Vulkan driver instead. The constructor must not call through
  an unvalidated pointer. The bcenabler byte patch remains AArch64-only data that only an Adreno
  would read.
- **crash reports** read the fault's pc and lr from the 32-bit frame (`arm_pc`, `arm_lr`).

## Limits

For the Redmi 9A's black menus and 2D sprites, see the
[device findings and visually confirmed temporary probe](docs/debugging/black-2d-arm32.md).
The same conditional cheat is now built into the ARM32 app for USA 1.3.0 and runs automatically,
without a separate cheat file or changes to the renderer. The underlying cause is still under investigation.

A 32-bit phone is a slow one: the first on-phone build of the game's code library takes what its
eight little cores give, and the work folder's ~800 MB is what it is. The 4 GiB flat reservation
of the arm64 build would not fit in a 32-bit address space — hence the 1 GiB one — but no 3DS
process maps anything beyond that range, so nothing is lost.

The signing key of the CI APKs (`android/mh4u.keystore`) is in the repository: it says only who
signed these builds, and anyone can read it — fine for a personal port, not for anything that
needs a key to be secret.
