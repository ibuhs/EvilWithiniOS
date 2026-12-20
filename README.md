# EvilWithiniOS

**The Evil Within for Xbox 360, statically recompiled to native ARM64 for iOS with direct Metal rendering.**

ReXGlue translates the game's executable. The app reads levels, movies and sound from the player's own disc image. This repository contains the build scripts, host code and patches. Keep the image, generated sources, compiled app, signing material and shader recordings private.

The game is also in [Xenith](https://github.com/ibuhs/Xenith), one app for all of these ports. On the Mac it was started there twice with Assassin's Creed III in between, and all three ended cleanly.

## Contents

[Status](#status) · [How it works](#how-it-works) · [What you need](#what-you-need) · [Build](#build) · [Install and run](#install-and-run) · [Controls](#controls-hud-and-settings) · [Performance](#performance) · [Technical notes](#technical-notes) · [Repository layout](#repository-layout) · [License](#license)

## Status

| Area | Observed behavior |
| --- | --- |
| macOS | Title, menus, New Game into the opening, and a checkpoint save continued after a relaunch. 13 chapters were opened by a script that moves through each one and starts its enemies and cutscenes; chapter 12 was opened by hand |
| iPhone Duo | One session of 100 seconds with version 1, from launch into play: 28.0 to 29.9 FPS, no crash, but scenery flickered. Version 2 changes the [visibility queries](#visibility-queries) behind that; the fix was measured on the Mac |
| Disc | The executable's hash verified |

### Known issues

- One unattended Mac session crashed in the engine's [job queue](#job-queue) a few seconds after the title had loaded. Memory barriers were added there afterwards. The crash was seen once, so the cause is inferred from the code.
- The story has not been played through. Chapters were opened by command, not completed.
- Memory on the Mac is about 2.7 GB in a chapter and grows by about 50 MB with each further chapter in the same session; five or six chapters in a row peaked at 3.6 to 3.8 GB. Closing and reopening the app between long sessions frees it.

## How it works

```mermaid
flowchart LR
  ISO[Disc image] --> V[Verify and stage]
  V --> X[default.xex]
  X --> R[ReXGlue] --> C[C++] --> A[ARM64 app]
  ISO --> A
  A --> M[XeniOS Metal renderer]
```

| Component | Role |
| --- | --- |
| CPU | ReXGlue 0.13.1 translates PowerPC functions ahead of time |
| GPU | The Metal driver translates Xbox 360 shaders and records pipelines |
| System | The patched runtime handles guest memory, files and input. RemoteIO plays sound on iOS |

## What you need

Use an Apple Silicon Mac with Xcode, the iPhoneOS SDK, CMake 3.25 or later, Ninja, Python 3, the ReXGlue 0.13.1 ARM64 SDK, MoltenVK and a Release Ninja build of XeniOS. The Metal driver requires iOS 26 or later. Use your own development signing identity and provisioning profile.

### Verified disc revision

| Title ID | Media ID | Version | Disc |
| --- | --- | --- | --- |
| 425307F4 | 32232F34 | 0.0.0.1 | 1 of 1 |

[disc-manifest.json](disc-manifest.json) pins the executable hash.

## Build

Run from the project root. Use a private working directory under `local/`.

### 1. Translate the game code

```sh
rexglue_sdk='/path/to/extracted/rexglue-sdk'
iso='/path/to/The Evil Within.iso'
python3 stage.py "$iso"
(cd local && "$rexglue_sdk/bin/rexglue" codegen evilwithin_manifest.toml)
python3 fix_generated.py
```

`stage.py` verifies the disc and extracts `default.xex`. Codegen translates 78,249 functions. `fix_generated.py` then writes out the 64-bit byte-reversed loads and stores that ReXGlue 0.13.1 leaves unimplemented and adds four memory barriers to the game's [job queue](#job-queue). It stops if any other unimplemented instruction is left. Run it after every codegen.

### 2. Build the iOS runtime

The released ReXGlue 0.13.1 libraries target macOS, so the runtime is built from source with the [runtime patches](runtime-patches) applied. Set `moltenvk_ios` to the full path of `static/MoltenVK.xcframework/ios-arm64/libMoltenVK.a` in the MoltenVK package.

```sh
git clone --branch v0.13.1 --recurse-submodules \
  https://github.com/rexglue/rexglue-sdk.git local/rexglue-source
for patch in runtime-patches/*.patch; do
  git -C local/rexglue-source apply "$PWD/$patch" || exit 1
done
moltenvk_ios='/path/to/ios-arm64/libMoltenVK.a'
ios_sdk=$(xcrun --sdk iphoneos --show-sdk-path)
cmake -S local/rexglue-source -B local/rexglue-source/out/build/ios-arm64 -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_MACOSX_BUNDLE=OFF \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF \
  -DIconv_IS_BUILT_IN=OFF -DIconv_LIBRARY="$ios_sdk/usr/lib/libiconv.tbd" \
  -DREXGLUE_IOS_MOLTENVK_LIBRARY="$moltenvk_ios"
cmake --build local/rexglue-source/out/build/ios-arm64 --parallel 8 --target \
  rexapp rexxam rexxbdm rexfilesystem rexapu rexhid rexui rexgpu-xenos-vulkan \
  rexapu-sdl3 rexhid-sdl3 rexui-sdl3
```

The app expects the finished `.dylib` files in `local/rexglue-source/out/ios-arm64`.

### 3. Build the Metal driver

Build XeniOS for iOS first. The driver applies the [renderer patches](metal-driver/patches) to local copies of the affected source files. When Xcode has replaced the SDK version the XeniOS build was configured with, the scripts use the installed SDK.

```sh
XENIOS_SOURCE='/path/to/XeniOS' \
XENIOS_BUILD='/path/to/XeniOS/ios-release-build' \
REXGLUE_SDK="$rexglue_sdk" \
  metal-driver/build-ios.sh
```

The result is `local/xenios-gpu/ios/librexgpu-xenos-metal.dylib`.

### 4. Build the app

```sh
cmake -S ios-app -B local/build-ios -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -DREXGLUE_SDK="$rexglue_sdk" -DREXGLUE_IOS_SOURCE="$PWD/local/rexglue-source" \
  -DEVILWITHIN_METAL_DRIVER="$PWD/local/xenios-gpu/ios/librexgpu-xenos-metal.dylib"
cmake --build local/build-ios --parallel 8
```

Place your own recorded `425307F4.xsh` and `425307F4.metal.xpso` in `local/shader-store/` before configuring to bundle them. Without recordings the app builds each pipeline on first use. See [Shader compilation](#shader-compilation).

### Windowed macOS build for testing

Build XeniOS for macOS with Ninja and LTO disabled. Set `XENIOS_SOURCE` and `XENIOS_BUILD` to the source and Mac build directories, respectively.

```sh
REXGLUE_SDK="$rexglue_sdk" sh metal-driver/build-mac.sh
cmake -S local -B local/build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -Drexglue_DIR="$rexglue_sdk/lib/cmake/rexglue"
cmake --build local/build-mac --parallel 8
cp local/xenios-gpu/librexgpu-xenos-metal.dylib local/build-mac/
local/build-mac/evilwithin --app.root="$PWD/local/mac-run" --title.game_root="$iso" \
  --gpu.driver=metal --apu.mute=true --ui.fullscreen=false --hid.shared_pads=true --kernel.headless=true --runtime.title_memory_mb=0
```

`EVILWITHIN_INPUT=<file>` attaches a scripted gamepad that plays the commands written to that file ([input_script.cpp](mac-app/input_script.cpp)). The Mac build also accepts test commands there, such as `cmd omap root/chapter/remnants` and `cmd teleport <entity>` ([test_commands.cpp](mac-app/test_commands.cpp)).

## Install and run

Sign the libraries in `local/build-ios/evilwithin.app/Frameworks` first. Embed a development profile for `org.evilwithinrecomp.ios` and sign the app with matching entitlements. Install the signed app on the provisioned device. Use Finder file sharing to put the disc in the app's Documents folder as `The Evil Within.iso`. Preserve the spaces.

## Controls, HUD and settings

Use a gamepad or the touch controls. Press any button at the title, then choose New Game, Continue or Load Game. The left stick moves, the right stick looks, the left trigger aims and the right trigger fires. Holding B skips a cutscene. The game saves at its checkpoints. It draws in a wide 2.35:1 frame with black bars above and below, as on the console. The overlay includes a movable control layout, Fit and Fill modes, frame rate, memory and thermal status.

In Settings, **Background shader compilation** takes effect after fully closing and reopening the game. It defaults to off. Turning it on can reduce pauses when new effects appear, but some draws still have to wait and effects can briefly look wrong. Both modes prebuild recorded pipelines at launch.

## Performance

The game runs at 30 frames per second on the console and is held to that here.

| Device | Conditions | Result |
| --- | --- | --- |
| Apple Silicon Mac | 531 windows of 300 frames, 13 chapters driven by a script, with about a dozen other games and builds running at the same time | 103 windows at the 30 FPS cap; GPU at most 14% busy |
| iPhone Duo | Version 1, first launch, 8 windows of 300 frames from the title into play, thermal state 1 | 28.0 to 29.9 FPS, mean 29.2; GPU up to 76% busy; 1.8 GB of memory at most, 2.1 GB left; recorded shaders built in 7.0 s |

The Mac was overloaded throughout, so the windows below the cap say nothing about the game's own speed. Version 1 on the phone guessed its visibility queries; version 2 waits for them, which can cost some speed.

## Technical notes

The [manifest](evilwithin_manifest.toml) names `setjmp` and `longjmp` and translates `vexptefp` exactly. [game_fixes.cpp](game_fixes.cpp) holds the hooks into the game's code.

### No install at the first start

On a console that runs the game from the disc, the first start copies its chapter packages, 4.8 GB, to the hard disk. The game decides this by asking for its deployment type. The app answers "installed on the hard disk", so the copy is skipped and the packages are read from the disc image.

### Saving

After writing a save, the game opens the finished container once more to confirm it, through a system call the runtime does not implement (`XamContentResolve`). The save was complete, but the game reported an error. The hook confirms that one check. A save written in one session loaded with Continue after a restart on the Mac.

### Waiting for the GPU

The Direct3D library in the game checks whether the GPU has caught up with `sub_8263D1A8` and calls it again at once while the answer is "not yet". The hook yields to other threads for the first millisecond of a wait and then sleeps 0.1 ms between checks.

### Visibility queries

The engine asks the GPU which parts of a scene are visible and draws only those. The renderer's default on iOS answers with a guess and corrects it later, so on the phone buildings, cars and the player vanished for single frames. The app now passes `--occlusion_query=strict`, which waits for the real answer. On the Mac, 20 to 24 pictures were taken in each of two chapters, standing still and turning. With guessed answers up to 14,799 of 57,600 pixels blinked between neighbouring pictures; with real ones at most 240.

### Job queue

The engine hands work to its job threads through a ring of 32 slots: the sender fills a slot and raises a counter, the thread reads the counter and takes the slot. These are plain loads and stores without barriers. The console's processor kept them in order, Apple's may not, and a thread can then take an empty slot. `fix_generated.py` adds the barriers to `sub_82634240` and `sub_826338E0`.

### Memory limit

The runtime limits a title to 480 MiB by default. Two Mac sessions ran into that limit while loading chapters, so both hosts pass `--runtime.title_memory_mb=0`. The sessions after that logged no refused allocation.

### Shader compilation

The driver compiles each new shader before its first draw and builds every recorded pipeline at launch behind a **Preparing shaders** screen. The private recording made on the Mac holds 347 shaders and 806 pipelines. A second pass through five chapters on foot added 14, so most places share the same ones. An effect that was not recorded pauses the game once, the first time it appears.

### Opening any chapter

The shipped executable still contains the engine's command system. The Mac test build passes commands to it, which open a chapter, move the player to any of the map's entities (1,000 to 3,500 of them) and start its spawns and cutscenes. This is how shaders were recorded across the game. The phone build does not contain these commands.

### Leaving the app

On iOS the app asks the Metal driver to finish its work and stop (`RexMetalSetPaused`) when it loses the foreground, and resumes it on return. On the Mac the scripted gamepad makes the same call: pauses of 5 s, 0.2 s, 0.1 s and 45 s each reported the GPU idle, and play went on afterwards.

### Runtime patches

| Patch | Purpose |
| --- | --- |
| [0001](runtime-patches/0001-darwin-vm-region.patch) | Memory region queries on Darwin |
| [0002](runtime-patches/0002-ios-runtime-build.patch) | Build the runtime libraries for iPhoneOS |
| [0003](runtime-patches/0003-ios-metal-presentation.patch) | Present through the UIKit window's Metal layer |
| [0004](runtime-patches/0004-ios-guest-memory.patch) | Guest memory backing on iOS |
| [0005](runtime-patches/0005-stream-large-disc-images.patch) | Read large disc images in chunks when a whole-file mapping fails |
| [0006](runtime-patches/0006-ios-gpu-timing.patch) | GPU timing for the HUD |
| [0007](runtime-patches/0007-sdl-display-pixel-density.patch) | Selectable output pixel density |
| [0008](runtime-patches/0008-integer-resolve-destinations.patch) | Correct integer-format render-target copies |
| [0009](runtime-patches/0009-readback-size-limit.patch) | `gpu.xenos.readback_resolve_max_kb` |
| [0010](runtime-patches/0010-idle-yield-sleep.patch) | Idle workers sleep instead of spinning |
| [0011](runtime-patches/0011-guest-memory-uploads-at-submission-start.patch) | `gpu.vulkan.upload_guest_memory_at_submission_start` |
| [0012](runtime-patches/0012-pause-gpu-while-inactive.patch) | Stop GPU work while the app is not active |
| [0013](runtime-patches/0013-resolve-to-texture.patch) | `gpu.xenos.resolve_to_texture` |
| [0014](runtime-patches/0014-no-placeholder-pipelines.patch) | No render-thread stalls for shader compilation |
| [0015](runtime-patches/0015-reset-gpu-ring-on-initialization.patch) | Reset both GPU ring positions when a ring is initialized again |
| [0016](runtime-patches/0016-memexport-readback-changed-words.patch) | Copy back only the words a shader export changed |
| [0017](runtime-patches/0017-stream-large-packages.patch) | Read large STFS packages in chunks when a whole-file mapping fails |

Patches 0008, 0009 and 0011–0016 apply to the Vulkan fallback. On Metal, the app calls `RexMetalSetPaused` when it loses foreground access.

## Repository layout

| Path | Contents |
| --- | --- |
| `ios-app/`, `ios-cpu/` | UIKit host, controls, audio and CPU build |
| `mac-app/` | Windowed test host and scripted SDL gamepad |
| `metal-driver/` | Renderer adapter, patches and build scripts |
| `tools/`, `templates/` | Disc verification, shader merging and registration template |
| `local/` | Ignored private build files |

## License

The runtime patches and registration template retain the [ReXGlue license](third-party/ReXGlue-LICENSE). The driver headers mirror XeniOS and Xenia interfaces and retain their [license notice](third-party/XeniOS-LICENSE). The game and its assets belong to their respective owners.
