# Dino Crisis VR

**A VR mod for Dino Crisis (GOG) early preview**

The game drawn from your headset, in stereo 3D. Installing takes about two minutes.


[![License: Apache 2.0](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

> [!NOTE]
> **This mod was made with heavy AI (Claude) assistance.** I want to be upfront
> about that.


> [!WARNING]
> **This is an early preview, for testing.** It is not finished, and you **will** find problems: things drawn in
> the wrong place, a camera that does something odd, a control that does not answer. That is exactly what this
> preview is for.
>
> - Play it to find what breaks, and send it back (see [Reporting a bug](#reporting-a-bug) — it takes one button
>   press).
> - Keep your own saves backed up. The mod can make a backup of the save folder for you, but a copy you made yourself
>   is the safest.
> - If VR ever freezes or the picture goes black, take the headset off and close the game. If your whole PC hangs,
>   restart it before you play again. See [If the game crashes or freezes](#if-the-game-crashes-or-freezes).
> - Some features are switched on only for testing and are marked **TEST** in this file. They may change or disappear
>   in later builds.
>
> Thank you for testing. Every capture you send makes the next build better.

## Contents

- [What you need](#what-you-need)
- [What it does](#what-it-does)
- [Installing](#installing)
- [Controls](#controls)
- [The VR menu](#the-vr-menu)
- [Quick save (test feature)](#quick-save-test-feature)
- [Reporting a bug](#reporting-a-bug)
- [If the game crashes or freezes](#if-the-game-crashes-or-freezes)
- [Settings worth knowing](#settings-worth-knowing)
- [Known problems in this preview](#known-problems-in-this-preview)
- [Uninstall](#uninstall)
- [For developers and model makers](#for-developers-and-model-makers)
- [Credits and licences](#credits-and-licences)

## What you need

- **Dino Crisis from GOG** (the English version)
- **SteamVR**, and a headset it supports
- Nothing else. No installer, no dependencies.

The original game files are not modified. The mod adds files beside `DINO.exe`, and removing the mode reverts back to the original game.

## What it does

The game is drawn from your headset, in stereo 3D, not on a flat screen floating in front of you.

- **Three ways to play.** The game's own fixed cameras (as the original, but you can look around the room), a
  third-person camera that follows Regina, or first person through her eyes. Hold the left thumbstick click to switch.
- **Your hands are her hands** in first person. The gun is in your hand and points where you point it, with a laser
  sight.
- **Modern movement** in third and first person. Push the stick the way you want her to go and she goes there. The
  fixed cameras keep the original tank controls by default; either can be changed in the VR menu.
- **Menus and videos** on a big screen in front of you. The game's pop-up text can have a dark box behind it, and can
  stay fixed in front of your eyes (VR menu, View).
- **Diorama view.** The room as a small model on a table in front of you, Regina about 20 cm tall. You can reach in
  with your hands: grip to pick up Regina or a dinosaur (by her waist, her collar or one of her hands), and pull the
  trigger with A together to knock a dinosaur back. VR menu, View.
- **On your wrists.** Ammo for the gun you hold on the gun hand, and Regina's condition (and bleeding) on the other.
  When a dinosaur grabs her, a "Break free!" sign tells you to shake and mash.
- **Optional new models.** A new Regina model and new guns (FSP-45
  pistol, SPAS-12 shotgun, HK69 grenade gun) are a separate download: **Dino Crisis VR - Model Packs**. The VR menu
  switches models off if you want the original look.

You do not have to configure any of this. It is on by default.

## Installing

### Step 1 — Run the game once without the mod

Start Dino Crisis normally, let it reach the title screen, then quit.

Do not skip this. The first run is when the game sets itself up. Installing the mod over a game that has never been
run gives confusing failures that look like mod problems and are not.

### Step 2 — Copy the files in

Open **`Main - Copy these into the base game folder`** and copy **everything** inside it — the folders too — into your
game folder, which is normally:

```
C:\GOG Games\Dino Crisis
```

That is the folder containing `DINO.exe`. When you are done, these should sit beside `DINO.exe`:

| File | What it is |
|---|---|
| `d3d9.dll` | the mod |
| `d3d9_dxvk.dll` | the graphics layer that talks to SteamVR |
| `openvr_api.dll` | Valve's SteamVR library |
| `dcvr.ini` | the settings |

The mod comes with no replacement models; it uses the game's own Regina and guns. New models are the separate
**Dino Crisis VR - Model Packs** download.

> [!IMPORTANT]
> If a `d3d9.dll` was **already** in that folder, it belongs to another graphics mod. Move it somewhere else first —
> two mods cannot both use that file name.

### Step 3 — Play

Start SteamVR first and put your headset on. Then start Dino Crisis the way you normally do (GOG Galaxy or its
shortcut).

The game appears in the headset. The window on your desktop keeps showing the flat game; that is normal.

The first time, the mod also writes a few files beside `DINO.exe`:

| File | What it is |
|---|---|
| `dcvr.log` | what the mod did this run. If anything looks wrong, the answer is usually in here. |
| `dcvr_actions.json`, `dcvr_bind_*.json` | controller layouts for SteamVR |

To recentre your view at any time, **hold** the right thumbstick click.

## Controls

The layout is the same on Quest / Oculus Touch, Index, Vive and Windows Mixed Reality controllers. "Gun hand" is the
right controller, "off hand" the left (swap them in the VR menu if you are left-handed).

| Input | Action |
|---|---|
| Left stick | move Regina |
| Right stick | turn the camera / look around (third person: up and down zoom) |
| Right trigger | fire; select in menus |
| Left trigger | interact / investigate (when not aiming) |
| Left grip (hold) | aim — in first person, bring your left hand to the gun to hold it with both |
| Right grip | dash / cancel |
| A | fire; select in menus |
| B | dash / cancel |
| X | change target |
| Y | inventory and map |
| Left stick click | pause |
| Right stick click | the game's Option button |
| Right stick, two quick clicks | quick turn |
| **Hold** left stick click | switch camera: fixed → third person → first person |
| **Hold** right stick click | recentre the view |
| **Hold both grips** | open the VR menu |
| **Click both sticks** | bug capture (see [Reporting a bug](#reporting-a-bug)) |

During a video, A or the right trigger skips it.

"Hold" means a little over half a second. A quick press does the normal action instead.

**Playing with a gamepad** (Xbox-style) works too: the game's own buttons as usual, plus

| Gamepad | What it does |
| --- | --- |
| Right stick | turn the camera / look around |
| Left stick | move Regina (modern movement; tank controls use the game's own) |
| **Hold** Back / View | open or close the VR menu: stick or d-pad to move, A to choose, B to close |
| **Hold** left / right stick click | switch camera / recentre the view |
| **Click both sticks** | bug capture |

A quick press of Back is still the game's Option button.

> [!CAUTION]
> **The keyboard.** The game's own keys still work. Please do **not** press the number-pad keys or F2, F6 or F12
> while playing: in this preview they are developer test switches and can turn parts of the VR view off. If you
> pressed one by accident, quit and start the game again; nothing is saved.

## The VR menu

Hold both grips. The menu opens in front of you; point with a controller and pull the trigger to choose. The tabs
along the top pick a page (or move the stick left and right on them):

| Tab | What is in it |
|---|---|
| **View** | camera (fixed, third, first person), cutscene view, her body in first person, Diorama and window views, world scale and height, text box, text fixed to your view, the "Break free!" sign |
| **Controls** | movement (modern or tank), turning (smooth or snap, how fast), which stick moves |
| **Comfort** | the vignette (darkened edges while the camera moves you) and how strong it is |
| **Hands** | controller hands, handedness, aim grip, hand tracking (your real fingers; needs a restart), laser sight, ammo and health on your wrists, the gun in your hand |
| **Graphics** | brightness, contrast, sharpening, shadows, model lighting, texture filtering, custom models on / off |
| **Guide** | the walkthrough beside you (only when a walkthrough guide is installed) |

**Recentre view** at the bottom counts down 4 seconds first, so you can close the menu and look straight ahead.

Your choices are saved when you close the menu.

## Quick save (test feature)

Dino Crisis only lets you save at certain points. This preview adds a **quick save** that saves wherever you are
standing.

> [!WARNING]
> **This is not part of the original game.** The mod builds the save itself, using the game's own save code. It has
> worked in testing, but it is new, and a quick save **might** not load correctly in every room or every situation.
> Please:
>
> - keep saving the normal way as well, at the game's own save points — treat the quick save as an extra, not your
>   only save;
> - if a quick save ever loads wrongly (wrong room, Regina in a strange place, missing items, a crash), send a bug
>   report with the save file — see [Reporting a bug](#reporting-a-bug).

**Turning it on.** It is off unless `dcvr.ini` says so. Open `dcvr.ini` in Notepad, find the `[save]` section near
the end, and change

```ini
quick_save = 0
```

to

```ini
quick_save = 1
```

then save the file and start the game.

**Saving.** Open the VR menu (hold both grips) and choose **Quick save (test)** at the bottom. On the keyboard, F3
does the same. You hear a short "ding" when it saved, or an error sound if it could not — it refuses during cutscenes
and while the game is changing rooms; try again a moment later.

**Loading.** Use the game's own Load menu. The quick save always goes into the same slot (slot 2 unless you change
`quick_save_slot` in `dcvr.ini`), so it replaces whatever was saved in that slot.

**Your old save is kept.** Before every quick save, the save that was in that slot is copied into a folder named
`Save backups` beside `DINO.exe`, with the date and time in the folder name. To get one back, close the game and copy
the files from that folder into the game's `Save` folder.

## Reporting a bug

*No technical knowledge needed.*

When something looks or behaves wrong, the mod can record what was happening at that moment: a description of
everything on the screen, plus screenshots of what you saw. That is called a **capture**, and it is what lets me find
and fix the problem.

1. **While the problem is on screen, click both thumbsticks in at the same time** — press them down like buttons.
   That is all.

   Keep looking at the problem for a second or two afterwards: the screenshots are taken over the next moment. The
   game may stutter briefly while it records; that is normal. You can take as many captures as you like, one per
   problem.

2. **Note what happened**, in a sentence or two. For example: *"In the hallway with the lockers, third person, a black
   box covered the door when I turned round."* Which camera you were using (fixed, third or first person) helps a lot.

3. **Quit the game normally** when you have finished playing. (The log is only complete once the game has closed.)

4. **Go to the game folder** (`C:\GOG Games\Dino Crisis`) and collect these files:

   | File | What it is |
   |---|---|
   | `dcvr_capture_<number>.txt` | one per capture. The number is just the frame it was taken on; the newest ones are yours. |
   | `dcvr_capture_<number>_shot0.bmp` … `_shot5.bmp` | the screenshots that belong to that capture (same number) |
   | `dcvr.log` | the mod's log of that play session |
   | `dcvr_prev.log` | the log of the session **before** that one. Include it if the game crashed and you started it again — the crash is in this one. |
   | `dcvr_problems.txt` | if it is there: problems the mod noticed by itself |
   | `dcvr.ini` | your settings |

   For a quick save problem, also include the save: the game's `Save` folder (or just the `SAVENO2.dns` file inside
   it). Sort the folder by "Date modified" to find the newest files quickly.

5. **Put them in one zip.** Select the files, right-click, choose *Send to → Compressed (zipped) folder*. The
   screenshots are large; zipping makes them much smaller.

6. **Send** the zip, with your note from step 2, as an issue in Github or send it to me on Discord.

**Automatic captures.** The mod also takes a few captures by itself: when a video starts, and the first time it
notices a drawing problem in a room. Those files look the same as yours. You do not need to do anything about them,
but it does no harm to include them.

Captures pile up over time. Once you have sent them, you can delete the old `dcvr_capture` files to save disk space.

## If the game crashes or freezes

Close the game. If the whole PC froze or the screen went black, **restart the PC** before playing again — a graphics
driver that hung can stay unstable until a restart.

**The next time you start the game, VR will be off.** That is on purpose: the mod noticed that the last session did
not end normally and starts once in safe mode (the flat game only), so a problem cannot repeat itself straight away.
Quit the game normally once, and the time after that VR is back.

Please send the files from [Reporting a bug](#reporting-a-bug), step 4 — especially `dcvr_prev.log`, which has the
crashed session in it. (Each start moves the previous log to `dcvr_prev.log`, so send them before starting the game a
second time.)

## Settings worth knowing

Most things are in the VR menu. Everything else is in `dcvr.ini`, which explains each setting in a comment above it.
Open it in Notepad; change only the number after the `=`. If a change goes wrong, delete the file and copy the original
in again.

| Setting | What it does |
|---|---|
| `camera_mode = 0` | The camera you start in: 0 fixed, 1 third person, 2 first person. |
| `world_scale = 1.0` | 1 is life size. 2 makes the world twice as big (you feel small); 0.5 makes you a giant. |
| `height_offset = 0.0` | Raises or lowers your view, in metres. |
| `vignette = 1` | Darkens the edges of your view while the camera moves you (0 off, 2 always). Helps if movement makes you queasy. |
| `chase_turn_mode = 0` | Turning with the right stick: 0 smooth, 1 snap turns. |
| `left_handed = 0` | 1 puts the gun in your left hand and swaps the controls. |
| `custom_models = 1` | 0 brings back the game's original Regina and guns. |
| `text_box = 0`, `text_follow = 0` | 1: a dark box behind the game's text / the text fixed in front of your eyes (also in the VR menu, View). |
| `desktop_mirror = 0` | 1 shows the headset's view in the game window (for recording or streaming). |

## Known problems in this preview

No need to report these; they are already being worked on.

- When a dinosaur grabs Regina, her new model can appear in the wrong place for a moment.
- In some rooms two control-panel lights show at once.
- Your hands pass through her body instead of stopping at it.
- Some camera changes cause a brief pause.

## Uninstall

Delete these from the game folder:

- `d3d9.dll`, `d3d9_dxvk.dll`, `openvr_api.dll`
- `dcvr.ini`, `dcvr.log`, `dcvr_prev.log`, `dcvr.running` (if there)
- `dcvr_actions.json` and every `dcvr_bind_*.json`
- every `dcvr_capture_*` file, `dcvr_problems.txt`, `dcvr_room_parts.ini`, `dcvr_state_watch.txt` (if there)
- the `mods` folder (if you added no models of your own)

Your saves are not touched. The `Save backups` folder is yours to keep or delete.

Nothing in the original install was ever modified.

---

## For developers and model makers

Everything below is optional. You do not need any of it to play.

The tools are in the `tools` folder of the mod's source. They need:

- **Python 3** (3.12 is what they were made with) and **Pillow** (`pip install pillow`)
- **Blender 5.2** (free, [blender.org](https://www.blender.org)) for the tools that read FBX, OBJ or .blend files —
  they run it in the background, you never see its window

[MODEL_PACKS.md](MODEL_PACKS.md), beside the tools, has every option of every tool and worked examples for the
models in the Model Packs. This is the short version.

<details>
<summary><b>How model packs work</b></summary>

A pack is a folder in the game folder:

```
mods\player\<slot>\<pack name>\
    body.bin or gun.bin    the model, made by the tools below
    pack.ini               size, brightness, position, credits
    CREDITS.txt            who made it, and its licence
```

The slots are:

| Slot | Replaces |
|---|---|
| `regina` | her body (in every camera) |
| `pistol` | the handgun |
| `shotgun` | the shotgun |
| `grenade_gun` | the grenade gun |
| `hands` | the hands shown at your controllers in third person and the fixed cameras |

With several packs in one slot, the first folder by name is used, unless `dcvr.ini` picks one in its `[models]`
section:

```ini
[models]
regina = regina reimagined
pistol = fsp-45
```

A pack's `pack.ini` `[credits]` section is written to `dcvr.log` when the pack loads.

</details>

<details>
<summary><b>Making a character (regina slot)</b></summary>

Two steps: prepare the model in Blender, then convert it.

1. **Prepare** (Blender, in the background):

   ```
   blender -b --factory-startup --python tools\model_prep.py -- "<model folder>" <out>\model.glb <out>\preview.png
   ```

   Put the model's FBX (or OBJ) in a `source` folder inside the model folder, with its textures anywhere in that
   folder. It needs a skeleton (Mixamo, Rigify, Daz Genesis 8, Valve and plain "Hips / UpperLeg..." rigs are
   recognised); a model without one can be rigged with `--autorig-tpose` (a T-pose, one-piece model) or `--autorig`
   (PS1-style separate pieces).

   Useful options, all explained in MODEL_PACKS.md:

   | Option | What it does |
   |---|---|
   | `--maxtex 2048` | sharper textures (default 1024) |
   | `--bake-shade` | bake soft light into the textures |
   | `--drop "<mesh>"` | leave a mesh out (a held gun, effects) |
   | `--budget 50000` | reduce the model to that many vertices |
   | `--cull-covered 1.5` | remove skin hidden under clothing |
   | `--atlas ...` | combine many textures into a few maps you can repaint |
   | `--boots <fbx>` | fit a separate boot model to her feet |

   `preview.png` shows the result from the front and the side.

2. **Convert:**

   ```
   python tools\body_convert.py <out>\model.glb "mods\player\regina\<pack name>\body.bin" <out>\convert.png
   ```

   `convert.png` shows the model posed on the game's skeleton. Options for proportions (`--head-scale`,
   `--torso-scale`, `--arms-to-sockets`, `--eye-joints`) are in MODEL_PACKS.md.

Start the game: the new model is used in every camera.

</details>

<details>
<summary><b>Making a gun (pistol, shotgun, grenade_gun slots)</b></summary>

```
python tools\gun_convert.py <model.obj or .glb> <texture.png> "mods\player\pistol\<pack name>\gun.bin" [anchor x y z]
```

- A gun made of several parts: `tools\gun_prep.py` joins them, stands the gun muzzle-forward and prints the anchor to
  use.
- A gun with colours but no texture: `tools\gun_flat_prep.py`.
- A gun with no UVs to paint: `tools\gun_uv_template.py` writes a template to paint over.

Then set its size and position in its `pack.ini` (`scale`, `up`, `forward`, `side`, `tilt`, `yaw`, `roll`) — or let
the grip tool do it.

</details>

<details>
<summary><b>Making controller hands (hands slot)</b></summary>

From a character's own hands (they follow your fingers):

```
blender -b --factory-startup --python tools\hand_from_rig.py -- <model.fbx> "mods\player\hands\<pack name>\hands.bin" --preview preview.png
```

From a separate hand model: `tools\hand_convert.py`. The `pack.ini` `offset_x` / `offset_y` / `offset_z` (cm) and
`tilt` (degrees) move the hand on the controller.

</details>

<details>
<summary><b>The grip tool — posing her hands on a gun</b></summary>

The grip tool sets exactly how a character holds each gun: the hand against the grip, every finger joint, where the
off hand goes on a two-handed gun. You see the result live in the headset while you work.

1. Play the game once with the gun you want to set up, and draw it at least once. (The tool reads where the game
   holds its gun from `dcvr.log`.)
2. Double-click `tools\grip_tool.bat`. A page opens in your web browser (it runs on this PC only, at
   `http://127.0.0.1:8765/`). Keep the black window open while you work; close it to stop the tool. For a game folder
   other than `C:\GOG Games\Dino Crisis`, run: `python tools\grip_tool.py "<game folder>"`
3. Pick the character pack and the gun pack at the top.
4. Pose:

   | Control | What it does |
   |---|---|
   | Hand against the gun | move it along the gun (right, up, forward) and turn it round the grip |
   | Fingers | click a joint's dot in the view to pick it, then bend, spread and twist; "Trigger" sets how far the index closes when you pull |
   | Off hand | tick "Put the off hand on this gun" and place her left hand the same way |
   | Support spot | the yellow dot: where your real left controller has to be to take hold of the gun |
   | Gun placement | moves the gun against your controller and sets its size (saved in the gun's `pack.ini`, for every character) |

   Sliders: drag, type a number, or use the arrow keys (Shift for ten times as much). Ctrl+Z undoes, Ctrl+S saves.
   Tick "Ruler" for centimetre marks.
5. Save. The grip goes into the character pack's `grip.ini`, one section per gun. With the game running, the headset
   shows each save within a second — put the headset on and check. (Gun placement and size changes show after a
   restart.)

`grip_pose = 0` in `dcvr.ini` switches all grips off.

</details>

---

## Credits and licences

The mod is by **Rototrobot**, under the **Apache License 2.0** (the [LICENSE](LICENSE) and [NOTICE](NOTICE) files).

**Files written by other people:**

| File | Source |
|---|---|
| `d3d9_dxvk.dll` | DXVK (zlib/libpng licence), from the Tomb Raider: Legend VR mod's fork. A **modified** build — please do not report problems with it to the DXVK project. |
| `openvr_api.dll` | Valve's OpenVR SDK, BSD 3-Clause, unmodified. |

**In the separate Model Packs download:**

| Model | Author | Licence |
|---|---|---|
| Regina Reimagined | Rototrobot | CC BY-NC 4.0 (her boots: "Vintage Boots" by CarlosTeorresVFX, CC BY) |
| Low Poly FSP 45 | samanthacford | CC BY |
| Low-Poly SPAS-12 | TastyTony | CC BY 4.0 |
| HK69 (Low-Poly) | GoldbergR | CC BY 4.0 |

Built into the mod: the D3D9 wrapper's shape follows TRAWindowed by chreden (MIT), and its fallback hand meshes come
from the Godot Engine demo projects (MIT).

Each model's folder has a `CREDITS.txt` saying what was changed. The licence details are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

*Dino Crisis is © Capcom. This mod is not affiliated with or endorsed by Capcom or GOG, and needs a legitimate copy of
the game.*
