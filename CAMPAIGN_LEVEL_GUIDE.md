# Campaign Story Level & Cutscene Creation Guide

This guide walks through building a complete, paced **Single-Player FPS Campaign Story Mission** in **MinimalEditor** — from graybox/environment setup and squad combat encounters to doors, checkpoints, radio comms, cutscenes, and final `"FPSB"` v39 packing for PC & Android.

---

## 1. Create or Configure a Campaign Scene

1. Open **MinimalEditor** (`build\MinimalEditor\Release\MinimalEditor.exe`).
2. In **Project & Scenes**, click **+ New Scene** (or open an existing scene like `CityBlocks` / `Arena_02`).
3. Set the scene's **Game Mode** to **`Campaign`**:
   - Open the Scene / Game Mode settings in the Inspector or Level toolbar.
   - Set **Game Mode Type** → `Campaign`.
   - Set **Par Time** (e.g., `150s`) for the Speed Star rating (`CampaignProgress` awards 3 stars: **Clear**, **Speed**, and **Marksman/Skill**).
4. Add your environment geometry (`StaticMesh` entities or imported `.gltf`/`.glb`/`.fbx` city blocks) and verify colliders (`ColliderMode::Auto`, `UBX_*`, or `COL_*`/`UCX_*`).

---

## 2. Place Core Gameplay Entities

Use the **Hierarchy** / **Asset Browser** to place the core building blocks of a story mission:

| Entity Type | Purpose | Recommended Setup |
| :--- | :--- | :--- |
| **`PlayerSpawn`** | Starting position of the player | Place 1 at the mission entry point, facing the first sightline. |
| **`EnemySpawn`** | Hostile or Allied soldiers | Assign **Archetype** (`Rifleman`, `Rusher`, `Heavy`, `Sniper`), **Behavior** (`Cover`, `StandAndShoot`, `Searcher`), **Team** (`Hostile` or `Friendly`), and **Spawn Mode** (`OneTime` for initial guards, `OnEvent` for scripted ambushes/reinforcements!). |
| **`CoverNode`** | Tactical cover spots for AI | Place along waist-high crates, walls, and pillars — AI automatically probes low vs. high cover and left/right peek corners. |
| **`ExplosiveBarrel`** | Shootable chain-reaction hazards | Cluster near choke points or enemy cover for satisfying tactical clears. |
| **`AmmoPickup`** | Supply Crates, Medkits, Armor Plates | Place between combat encounters (especially after tough fights for **Veteran** difficulty). |
| **`TriggerVolume`** | Invisible walk-in story triggers | Set `triggerOnce = true` and link an **Action List** ID to fire story beats as the player advances. |
| **`InteractionPoint`** | `[E]` usable terminals, switches, breach charges | Set **Prompt** (e.g., `"Hack Security Gate"`), **Radius** (`2.8m`), `interactOnce = true`, and link an **Action List** ID. |
| **`StaticMesh` (Door / Gate)** | Sliding blast door or swinging gate | Give it a clear name like `SectorA_Gate` so you can select it in a `ToggleDoor` action step. |
| **`LevelEnd`** | Extraction / Mission Complete zone | Place at the end of the level. In `Campaign` mode, it stays locked until an `ObjectiveComplete` step with `unlockLevelEnd = true` fires (or all objectives complete). |

---

## 3. Bake Navigation & Lighting

1. **NavMesh (`Window -> Navigation (NavMesh)`):**
   - Set **Geometry Source** to `Colliders Only (Physics)` (fast & clean) or `Visual + Colliders (Auto)`.
   - Optionally enable **Bake Area Bounds** around your playable street/interior.
   - Click **Bake NavMesh** and verify the blue walkable overlay covers all arenas, corridors, and cover nodes.
2. **Environment & Lightmaps (`Window -> Environment & Skybox`):**
   - Pick a Skybox preset (`Clear Day`, `Golden Sunset`, `Overcast`, `Night`) or HDR panorama.
   - Bake **Lightmaps** (with `xatlas` UV2 cache enabled so `Lightmaps/<level>_uv2.bin` is saved for instant runtime loading!) and bake **3D Light Probes** so the player's weapon and animated enemies match the lighting of indoors/outdoors.

---

## 4. Author Story Encounters with Action Lists

Open **`Window -> Action Lists (Sequencer)`**. Action Lists execute steps in order, supporting `waitTimeSec` delays and blocking gates (`WaitForAreaClear`, `PlayCutscene`).

### Example: Complete 3-Beat Story Mission Flow

#### Action List #1 — *Courtyard Ambush & Gate Breach* (Triggered by a `TriggerVolume` at Courtyard Entrance)
1. **`PlayRadioComms`** (`Wait: 0.0s`)
   - Speaker: `OVERWATCH`
   - Message: `"Hostile squad ahead! Clear the courtyard to unlock the blast gate."`
   - Duration: `4.5s`
2. **`ShowObjectiveText`** (`Wait: 0.0s`)
   - Title: `"CLEAR THE COURTYARD"`
   - Detail: `"Eliminate hostile forces blocking Sector A"`
   - Duration: `0.0s` *(Persistent)*
3. **`SpawnEnemies`** (`Wait: 0.2s`)
   - Filter: `Hostile` *(Spawns all `OnEvent` enemies in the courtyard — or target specific `EnemySpawn` IDs)*
4. **`WaitForAreaClear`** (`Wait: 0.0s`)
   - Team To Clear: `Hostile`
   - *Pauses the entire Action List until every matching enemy is eliminated!*
5. **`SetCheckpoint`** (`Wait: 0.5s`)
   - Toast Label: `"CHECKPOINT REACHED"`
   - *Saves player position, HP/armor, active objective, and trigger state so dying later reloads here instead of restarting the level.*
6. **`PlayRadioComms`** (`Wait: 0.2s`)
   - Speaker: `OVERWATCH`
   - Message: `"Area clear. Opening Sector A blast gate now."`
7. **`ToggleDoor`** (`Wait: 0.5s`)
   - Door Entity: `SectorA_Gate`
   - Open Door: `Checked`
   - Open Offset XYZ: `(0, 3.5, 0)` *(slides up 3.5m — or set Open Rotation Delta `(0, 90, 0)` for a hinged door)*
   - Duration: `1.5s`
   - Disable Collider While Open: `Checked`
8. **`AddObjectiveMarker`** (`Wait: 0.0s`)
   - Marker ID: `hack_terminal`
   - Label: `TERMINAL`
   - Target Entity: your `InteractionPoint` inside Sector A

#### Action List #2 — *Terminal Hack & Final Extraction* (Linked to the `InteractionPoint` `[E]`)
1. **`RemoveObjectiveMarker`** — Marker ID: `hack_terminal`
2. **`PlayCutscene`** — Select your mid-mission Cutscene (e.g., camera swoop showing the extraction landing pad!)
3. **`ObjectiveComplete`**
   - Completion Text: `"DATA UPLOADED - PROCEED TO EXTRACTION"`
   - Unlock Level End / Extraction: `Checked`
4. **`AddObjectiveMarker`**
   - Marker ID: `extract_beacon`, Label: `EXTRACT`, Kind: `0 (Extraction Green)`, Target Entity: your `LevelEnd` entity.

---

## 5. Creating Cinematic Cutscenes

Open **`Window -> Cutscenes (Cinematic)`** to author smooth **Catmull-Rom spline camera cutscenes** with cinematic 2.35:1 letterbox bars, timed subtitles, speaker tags, and optional voiceover clips.

### Step-by-Step Cutscene Workflow
1. Click **`+ New Cutscene`** and name it (e.g., `Mission01_Intro`).
2. Configure options:
   - **`Play On Level Start (Intro)`**: Automatically plays as soon as the player deploys into the mission!
   - **`Skippable`**: Lets the player press **`Space`**, **`Enter`**, or **`Esc`** to skip cleanly into gameplay.
   - **`Cinematic Letterbox Bars`**: Adds top/bottom dark bars with cyan hairline borders and centered subtitle placement.
   - **`Fade In / Out`**: Smooth fade transition into/out of gameplay.
3. **Capture Camera Keyframes:**
   - Fly the 3D Editor Viewport camera to your opening shot.
   - Click **`Set From Cam`** on Keyframe 1 (at `Time = 0.0s`).
   - Fly the viewport camera to the next beat (e.g., panning down the street toward the enemy stronghold) and click **`+ Capture Current Viewport Camera`** (auto-adds `Time + 3.0s`).
   - Repeat for 3–5 keyframes — the engine interpolates `Position` and `Look At` along a smooth **Catmull-Rom curve** and smoothly blends `FOV` (e.g., `65°` wide establishing shot → `45°` dramatic zoom on the target).
4. **Add Subtitles & Voiceover:**
   - On each keyframe, optionally fill in **Speaker** (e.g., `COMMAND`), **Subtitle** (e.g., `"Intel confirms hostile forces hold City Blocks."`), and **Audio Clip** (e.g., `Sounds/briefing_01.ogg`).
5. **Preview Live in the Editor:**
   - Click **`Preview In Viewport`** (or drag the **`Time (s)`** scrubber) to watch your camera fly along the exact runtime spline before ever entering PIE!
6. **Trigger Mid-Mission Cutscenes:**
   - Leave `Play On Level Start` unchecked, then add a **`Play Cutscene`** step to any **Action List** linked to a `TriggerVolume` or `InteractionPoint`.

---

## 6. Testing, Saving & Packing (`"FPSB"` v39)

1. Press **Play (PIE)** in `MinimalEditor` to test triggers, doors, checkpoints, radio comms, and cutscenes live. *(Exiting PIE automatically restores animated doors to their original transforms!)*
2. Save the level JSON (**File -> Save Level**).
3. Open **`Window -> Asset & Level Packer`** and click **Pack Binary Archive (`.fpsbin`)**:
   - Packs entities, materials, textures, NavMesh, lightmaps, UV2 cache reference, Action Lists, and **Cutscenes** into `"FPSB"` **v39**.
4. Add/order your campaign levels in `project.fpsproj.json` so clearing Mission 1 unlocks **"NEXT LVL"** on the debriefing screen to chain seamlessly into Mission 2!
5. Launch **`GameRuntime.exe`** (or run `build_android.bat` for Android) to play the full campaign flow:
   **Main Menu → Mission Select → Armory Loadout → Intro Cutscene → Story Mission → Debriefing & Star Unlocks → Next Mission**.
