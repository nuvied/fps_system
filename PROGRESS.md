# FPS Engine & Minimal Editor — Project Progress

**Status:** Phases 1–11 Complete (Clean MSVC C++20 Release Builds + Android APK Verified)  
**Architecture:** C++20 · SDL3 · OpenGL 3.3 Core / OpenGL ES 3.0 · GLM · Jolt Physics · Recast & Detour · cgltf · ufbx · stb_image · nlohmann/json · Dear ImGui + ImGuizmo (PC Editor only)

---

## Completed Phases

### Core Specification (Phases 1–5)
- [x] **Phase 1: Core & Mobile Parity**
  - CMake C++20 project (`EngineCore`, `GameRuntime`, `MinimalEditor` separation) + `android/` Gradle/NDK build.
  - SDL3 window/GL 3.3 Core & GLES 3.0 context, 120Hz `FixedTimestep` with render interpolation, action-based PC + dual-zone mobile touch input, basic forward renderer, Jolt `CharacterVirtual` swept capsule controller, FPS camera.
- [x] **Phase 2: Shooting Sandbox**
  - `WeaponStateMachine` (`Idle`, `Firing`, `Reloading`, `Equipping`, `Unequipping`, `ADS`), JSON weapon configs (`pistol_m9`, `rifle_m4`, `sniper_m24`), hitscan + pooled projectile ballistics, dedicated `Hitbox` physics layer (`Head: 2.0x`, `Torso: 1.0x`, `Limb: 0.75x`), spring-damper `RecoilSpring`, dual-pass viewmodel rendering, dynamic spread crosshair & hitmarkers.
- [x] **Phase 3: Minimal Editor**
  - PC-only `MinimalEditor` (Dear ImGui `docking` + ImGuizmo) with zero ImGui in `EngineCore` or `GameRuntime`.
  - Docked 3D Viewport (offscreen `Framebuffer`, fly-camera, Play-in-Editor toggle), ImGuizmo Translate/Rotate/Scale with grid snapping, Entity Inspector, Live Weapon Tuner (edits live in PIE & saves to JSON), and one-click `"FPSB"` binary archive packer with auto-sync to `GameRuntime`.
- [x] **Phase 4: Combat Loop & Feedback**
  - Type-safe `EventBus` (`WeaponFired`, `WeaponReloaded`, `HitConfirmed`, `EntityDamaged`, `EntityKilled`).
  - SDL3 spatial `AudioSystem` (24-voice zero-allocation mixer, stereo panning, distance attenuation, pitch randomization).
  - Object-pooled `VfxSystem` (tracers, muzzle flashes, tumbling shell casings, impact decals).
  - `CombatSystem` with `HealthComponent`, dynamic moving hitboxes, enemy AI (`Idle`, `Patrol`, `Engage`), floating enemy health bars, and respawn cycle.
- [x] **Phase 5: Mobile Polish & Optimization**
  - Mobile Touch HUD layout, `SDL_SENSOR_GYRO` fine-aiming, `AimAssist` (crosshair slowdown, cone magnetism, optional auto-fire).
  - 6-plane `Frustum` culling, baked lightmap support, PC BC1/DXT1 & Mobile ASTC 4x4 texture compression in the binary packer, and GPU-instanced draw-call batching (`glDrawElementsInstanced`).

### Extended Roadmap (Custom Assets + Phases 6–10)
- [x] **Custom Asset Loading (FBX + glTF 2.0 + Skeletal Animation)**
  - `cgltf` (`.gltf`/`.glb`), `ufbx` (binary/ASCII `.fbx`), and `stb_image` (PNG/JPG external & embedded textures).
  - `Skeleton`, `Animator`, `SkinnedMesh`, `Model`, `ModelManager`, and cross-platform `uBones[64]` GPU skinning shader.
  - Sample animated glTF assets (`Assets/Models/animated_drone.gltf`, `Assets/Models/drone_tall.gltf`).
- [x] **Phase 6: Animation Blending, State Machine & Retargeting**
  - Zero-allocation `AnimationBlender` (`SkeletonPose`, cross-fade `BlendPoses`, subtree-masked `BlendPosesMasked`, `BlendSpace1D`).
  - `AnimStateMachine` (`Idle`, `Walk`, `Run`, `Jump`, `Fire`, `Reload`, `Death`) with upper-body masked overlay layer.
  - `HumanoidRigMap` (20 canonical slots, Mixamo/Rigify/UE/Unity auto-mapping, `.rigmap.json` save/load) and `AnimationRetargeter` (bind-pose delta rotation transfer + hip-height translation scaling).
  - Docked **Animation & Retargeting** panel in `MinimalEditor`.
- [x] **Phase 7: Materials & Textures Editor (PBR-Lite)**
  - `MaterialAsset` (Albedo, Normal, ORM, Emissive, Base Color, Metallic, Roughness, UV Tiling, Alpha Mode) + `MaterialManager`.
  - Mobile PBR-Lite GGX microfacet specular + fragment-derivative tangent-space normal mapping (`dFdx`/`dFdy`) in `ForwardRenderer`.
  - Docked **Material & Texture Editor** panel with live ImGui texture thumbnails, presets (`concrete_tile`, `brushed_metal`, `hazard_orange`), and `"FPSB"` v4 material packing.
- [x] **Phase 8: Game UI System, Anchoring & Visual Layout Editor**
  - Zero-ImGui anchored `UILayout` + `UIRenderer` with built-in 5x7 ASCII bitmap font atlas, 9-point + stretch anchor presets, 720p uniform scaling, mobile `SafeAreaInsets`, and 13 live telemetry `UIBinding`s.
  - Touch HUD button hitbox synchronization from `UILayout` (`SyncTouchButtonsFromLayout`) and `"FPSB"` v5 UI packing.
  - Docked WYSIWYG **UI Layout Editor** panel with device aspect presets (`16:9 PC`, `20:9 Mobile + Safe Area`, `4:3 Tablet`), interactive click-drag & corner-resize canvas, and visual anchor crosshairs.
- [x] **Phase 9: Pathfinding, NavMesh & Tactical AI**
  - Recast & Detour (`v1.6.0`) NavMesh baker (`NavMesh::BuildFromLevel`), `"FPSB"` v6 binary NavMesh tile serialization (`LoadFromBinary`), zero-allocation funnel `FindPath`, and 3D Viewport debug overlay.
  - Upgraded `CombatSystem` AI (`Idle`, `Patrol`, `Engage`, `SeekCover` using `CoverNode` entities + pairwise local agent separation).
  - Docked **Navigation (NavMesh)** panel in `MinimalEditor`.
- [x] **Phase 10: Core FPS Gameplay Features**
  - Smooth **Crouch** (`Ctrl`/`C`), **Tactical Slide** (`Shift + Ctrl`), **Waist-High Cover Mantle** (`Space`), and grounded footstep audio.
  - Weapon `reserveAmmo` pools, object-pooled **Frag Grenades** (`G`, Jolt bounce, 2.2s fuse, wall-occluded radial splash damage, camera shake), and **Quick Melee** (`V`).
  - `SDL_LoadWAV` custom audio clip loader + procedural `Explosion`, `Pickup`, `MeleeSwing`, and `Footstep` SFX.
  - Interactive `GameplaySystem` (`AmmoPickup` supply crates + `TriggerVolume` zones) and zero-ImGui **Main Menu -> Playing -> Paused (`Esc`) -> Victory -> Restart (`Enter`)** match loop in `GameRuntime`.

- [x] **Phase 11: Editor Workflow, Shadows & Final Mobile Polish**
  - Docked **Asset Browser** panel in `MinimalEditor` (`All`, `Models`, `Textures`, `Materials`, `Weapons`, `UI`, `Levels`, `Packed`) with live texture thumbnails, search filtering, and one-click Spawn/Assign/Load actions.
  - Cross-platform **Directional Shadow Mapping** (2048px PC / 1024px GLES 3.0 depth FBO, instanced + skinned shadow casters, 3x3 PCF soft shadows with slope-scaled bias) and **Offline CPU Lightmap Baker** (`LightmapBaker` raytraced directional shadows + Fibonacci hemisphere AO + 3x3 Gaussian denoise, live viewport preview, `"FPSB"` v11 world-space lightmap packing).
  - Zero-ImGui in-game **`F3` Profiler Overlay** (`UIRenderer::RenderProfilerOverlay`) showing live FPS, frame time (ms), draw calls (Shadow / World / Viewmodel), frustum culling ratio, and active/capacity counts for VFX, Projectiles, Grenades, and Audio voice pools in both `GameRuntime` and PIE.
  - Verified full Android NDK (`arm64-v8a` + `armeabi-v7a`, GLES 3.0) Gradle APK build (`android/app/build/outputs/apk/debug/app-debug.apk`) and clean PC Release builds (`GameRuntime.exe`, `MinimalEditor.exe`).

---

## Quick Build & Run Commands

**PC (Windows — Visual Studio 2026 x64):**
```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DFPS_BUILD_EDITOR=ON
cmake --build build --config Release --target GameRuntime MinimalEditor --parallel

# Run Editor
.\build\MinimalEditor\Release\MinimalEditor.exe

# Run GameRuntime
.\build\GameRuntime\Release\GameRuntime.exe
```

**VS Code:** Open `e:\Work\dev\fps_system` and press `F5` (preconfigured in `.vscode/launch.json` and `.vscode/tasks.json`).

**Android (Gradle / NDK):**
```powershell
cd android
gradle assembleDebug installDebug
```
