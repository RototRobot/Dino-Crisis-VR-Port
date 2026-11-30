# Model packs

Replacement models are optional packs. They are not part of the VR mod and are never shipped with it.
A pack is a folder in the game's folder:

```
mods\player\<slot>\<pack name>\
    body.bin or gun.bin   the model, made by a tool below
    pack.ini              optional: settings and credits
```

| Slot | File | Made by | Replaces |
|---|---|---|---|
| `regina` | `body.bin` | `tools/body_convert.py <model.glb> body.bin` | her body, in every camera |
| `pistol` | `gun.bin` | `tools/gun_convert.py <model.obj or .glb> <texture.png> gun.bin [anchor x y z]` | the handgun |
| `shotgun`, `grenade_gun` | `gun.bin` | as the pistol; an untextured model first through `tools/gun_flat_prep.py` | the shotgun, the grenade gun |

With several packs in a slot, the first folder by name is used, unless `dcvr.ini` names one:

```
[models]
regina = regina reimagined
pistol = fsp-45
```

All packs can be switched off in the VR menu (Custom models) or with `custom_models = 0` in `dcvr.ini`;
`body_model = 0` or `gun_model = 0` switch off one slot.

## pack.ini

```
[model]
light = 0.75        ; brightness, both slots
soft = 1            ; regina: soft parts' bounce, times dcvr.ini's body_soft_amount (0 = none)
glute = 1           ; regina: the glutes' bounce, the same way (0 = none; body.bin version 4)
hair = 1            ; regina: hair chains (twin tails) swing; 0 = held still (dcvr.ini body_hair = 0: all packs)
hair_hz = 1.1       ; regina: how fast the hair's tips swing, 0.3..5 (lower: slower, heavier)
hair_damping = 0.3  ; regina: how soon a swing dies away, 0..1
hair_gravity = 0.2  ; regina: how much the hair droops, 0..1
scale = 100         ; pistol: game units per model unit
up = 0              ; pistol: moves it up, game units (about a millimetre each)
forward = 0         ; pistol: moves it forward
tilt = 0            ; pistol: tilts the muzzle up, degrees

[credits]
author =
licence =
source =
```

The credits are written to `dcvr.log` when the pack loads. A model's licence is its own: check it before
sharing a pack.

## A gun with no texture of its own

`tools/gun_uv_template.py <model> <folder> [size] [split y]` writes `texture.png` (the game's texture, a
start in flat colours) and `uv_template.png` (four times the size, every triangle's edges in white) to
paint over. A model whose UVs overlap needs them unwrapped first (Blender: Smart UV Project, then export
GLB). After painting, run `gun_convert.py` again with the painted texture.

## Glock 19 remix

`tools/glock_remix.py` paints a new 256x256 texture for the low-poly Glock 19 model in the TTI Pit Viper's
style (flat colours, drawn with point filtering so the texels show). It fits that one model only; its
docstring has the commands, the anchor and the scale.

The VR menu's Gun up, Gun forward and Gun tilt sliders set the last three, and Close and save writes
them into the pistol pack's pack.ini.

## Raptor

`tools/raptor_convert.py <model.glb> creature.bin [preview.png]` maps a rigged raptor's joints onto the
game raptor's 21 bones. The pack folder is `mods\enemy\raptor\<pack>\` (creature.bin, pack.ini `light`),
chosen like the others (`[models] raptor = <folder>`); `creature_model = 0` in `dcvr.ini` keeps the game's.

## body.bin

`body_convert.py` maps a rigged model's joints by name onto the game's 15 player bones. It knows two rigs:
the first model's, and the ValveBiped one (the Brazilian Miku model: its breast joints give the soft parts,
its two 15-joint ponytail chains are swung by the mod as hair, kept out of spheres on her head, chest and
hips; its own stance, leaning and with the hips turned, is stood up onto the game's). Neither rig has glute
joints: the glutes are found by shape, at the back of the hips, and bounce on springs on the hips. Another rig needs its own table (`CAREN` and `VALVE` in the script).

The Miku model comes as an FBX with no texture links: `tools/miku_prep.py` (run with Blender) sets each
material's texture, drops the see-through overlays, reduces the heaviest meshes and writes model.glb.
In first person with the body shown (`fp_body = 1`) the hair shows too, except near the eyes.

## Walkthrough guide

The headset can show a walkthrough beside the VR menu, or on its own while playing (menu: Walkthrough guide).
It is made from a guide page you save yourself, and is only for your own use: guides belong to their authors
and are not part of the mod.

1. Open the guide's walkthrough page in a browser and save it ("Save page as", complete).
2. `python tools/guide_convert.py "<saved page>.htm" "<game>\mods\guide\walkthrough\<name>"`
3. In the headset: VR menu, Walkthrough guide, Show guide. Touch the right half of the page with either hand
   for the next page, the left half to go back. "Move guide to other hand" puts it where your free hand is.

## More characters, a pistol in parts, controller hands (step 111)

- A rigged character as downloaded (source\*.fbx, textures\): `blender -b --factory-startup --python
  tools/model_prep.py -- <model folder> model.glb [preview.png]`, then `python tools/body_convert.py model.glb
  body.bin [preview.png]`. Rigs known: the first model's, ValveBiped, Rigify, Mixamo, and a plain one (Hips,
  UpLeg.L, Hand.R ...).
- A gun in several parts: `tools/gun_prep.py` joins and stands it and prints the anchor for gun_convert.py.
- Hands at the controllers (third person and fixed cameras): `blender -b --python tools/hand_convert.py --
  <hand .blend or .fbx> hands.bin [mesh name]`, into mods\player\hands\<pack>. Its pack.ini: offset_x / offset_y
  / offset_z (cm, the right hand's: right, up, back) and tilt (degrees, fingers down) to fit it to the controller.
  VR menu View > Controller hands: Off, On, Ghost.
- Hands from a rigged character's own (step 144): `blender -b --factory-startup --python tools/hand_from_rig.py --
  <model .fbx> hands.bin [--meshes "A,B"] [--prefix r] [--min-weight 0.5] [--preview p.png]`. Takes every
  triangle weighted to the right hand's bones (Genesis 8 rHand / rThumb / rCarpal / rIndex / rMid / rRing / rPinky,
  or *_r names), stands it by the bones and keeps each corner's texture colour (hands.bin version 2). Choose the
  pack with dcvr.ini `[models] hands = <folder>`; solid mode (On) shows the colours, Ghost stays blue.
  It also poses the fingers curled (step 145: thumb, index, the other three; halfway and fully; hands.bin version
  3), and the mod curls each group with the controller's finger values. `--blend-seam CM` (2026-11-22) samples each corner
  inside its triangle (no dark gap between UV islands) and fades small colour steps across UV seams, as model_prep's
  `--blend-seam` does for the body; `--seam-max 0.3` lets it fade the fingers' top / side tone step (Regina Reimagined). `--curl-scale` makes the fist looser
  or tighter; `<preview>_fist.png` shows it.

## Old FBX files, several characters in one file, unrigged PS1 models (step 125)

`tools/model_prep.py` options, after `<model folder> <out model.glb> [preview.png]`:

- An FBX older than 7.1 (Blender cannot import it) is read by `tools/fbx6_scene.py` (with `tools/fbx_binary.py`).
  Its bones come from the skin clusters' bind matrices; a limb joint one side lacks is mirrored from the other.
- `--group NAME`: a file holding several characters (the names are printed), e.g. `Grace_A_grp`, `Zero_Suit_grp`.
- `--tex MATERIAL=file.png`: another texture (skin) for a material. Without it a material keeps the texture its
  FBX links to, found by file name anywhere in the model folder.
- `--drop MESH`: leave a mesh out (a gun held in the hand: the game draws its own; the other outfits).
- `--droop DEGREES`: turn a hair chain (bones `hair_...`) down from the way it was modelled.
- `--autorig`: rig a model with no skeleton, made of rigid PS1-style pieces (head, torso, arms, hands, hips with
  thighs, lower legs): `tools/ps1_autorig.py`. One mesh must be left (use `--drop` for the other outfits).

`tools/body_convert.py` knows the Maya rig these use (`hip_jnt`, `L_shldr_jnt`, `L_knee`, `L_ball`...; one joint for
the four fingers) and swings a `hair_jnt` chain under the head as hair.

The packs made this way:

| Pack | Command (model_prep options) | pack.ini |
|---|---|---|
| grace ashcroft | `grace-ashcroft-lowpoly --group Grace_A_grp` | |
| grace ashcroft b | `grace-ashcroft-lowpoly --group Grace_B_grp` | |
| samus dread suit | `samus-metorid-dread-low-poly --group Dread_Suit_grp` | soft = 0 |
| samus zero suit | `samus-metorid-dread-low-poly --group Zero_Suit_grp --drop gun_HAND_GEO --droop 80` | hair = 1 |
| jill valentine original (biker, police, s.t.a.r.s) | `jill-valentine-resident-evil-3-ps1 --autorig --drop Jill_Biker --drop Jill_Police --drop Jill_STARS` (the others likewise) | soft = 0 |

The Samus file has more suit textures (Varia, Gravity, Phazon...): `--tex Samus_MAT=Dread_SUIT_DIFF_VARIA.png`.

## Gun grips (grip tool)

`tools/grip_tool.bat` (or `python tools/grip_tool.py ["<game folder>"]`) opens a 3D view in the browser
(http://127.0.0.1:8765/, this PC only). Pick a Regina pack and a pistol pack, then:
- **Hand against the gun:** move the hand along the gun's own axes (right, up, forward; game units, about a
  millimetre each) and turn it about the gun's grip point (tilt, yaw, roll; degrees).
- **Fingers:** each finger joint's bend (closes it), spread (sideways) and twist (about the finger). Click a
  joint's dot in the view to pick it. Trigger: how far each index joint closes more at a full trigger pull;
  "pull %", "Hold to pull" and "Squeeze over and over" preview it (not saved), and dragging the trigger
  slider shows a full pull.
- **Pistol placement:** the gun against the controller (up / forward / side, tilt / yaw / roll) -- the VR
  menu's Gun up / forward / tilt plus three more, and its size (pack.ini `scale`, with the % of the size as
  loaded). The hand rides along with it. "Save for all models" writes the pistol pack's pack.ini (every model uses it); the game reads
  pack.ini when it starts, so placement and size changes show after a restart.
- Sliders: drag, type a number, or arrow keys (Shift: ten times). Ctrl+Z / Ctrl+Y undo and redo, Ctrl+S saves.
- **Ruler** (tick box over the view): scales through the gun's grip point along its x (red), y (green) and z
  (blue), a tick every centimetre, labelled every 10 cm (every 5 cm zoomed in).

Save writes the body pack's `grip.ini`, one section per pistol pack (`[game]` for the game's own gun). The
mod reads it again within half a second, so with the game running each save shows in the headset. The
game's gun frame comes from dcvr.log ("hands: gun mesh"), written the first time the game draws her gun: run
the game once before using the tool. The grip applies when she holds the handgun and the hands have seen it
(first person with tracked arms, or a pistol pack drawn); the fingers when the hand is not optically
tracked. `[vr] grip_pose = 0` in dcvr.ini switches grips off.

**Long guns and two hands (2026-11-09).** The Gun list has the shotgun and grenade gun packs too (and each
slot's own game gun, once she has drawn it in the game: the tool keeps each gun's frame in
`mods\grip_frames.json`). Their grips are sections `[shotgun:<pack>]` / `[grenade_gun:<pack>]`.
- **Off hand:** tick "Put the off hand on this gun" and place her left hand (x / y / z, tilt / yaw / roll in the
  gun frame, round its wrist) and its fingers ("Copy right hand" starts them from the right hand's). While both
  hands hold the gun (off-hand grip, first person, tracked arms) the game puts her off hand there.
- **Support spot** (the yellow dot): where the off controller sits when it takes the gun. "Snap to off-hand palm"
  puts it at the off hand's knuckles. Save grip stores it with the grip (this model and gun) and the game uses it
  live (step 132c). "Save to dcvr.ini" writes `[controls] support_pistol` / `support_shotgun` / `support_grenade_gun`,
  the fallback for models and guns without one (metres in the gun hand controller's frame, read at start).
- **Pistol styles:** the pistol's off hand has three styles, Teacup, Low grip and Wrist brace, each with its own
  pose, fingers and support spot (tick "Use this style" on each one wanted). In the game the style whose spot your
  off hand is nearest when it grips is used. grip.ini keys `teacup:off_hand`, `low:support`, `wrist:off_index_1` ...
- **Hand to controller:** moves the gun (pack.ini, all models) instead of the hand so the posed hand sits on the
  real controller, keeping how hand and gun meet (and the off hands and spots on the gun).

## Shotgun and grenade gun (weapon packs, 2026-11-08)

The game's gun in her hand is told apart by its length (game units): the handgun 271, the shotgun 493, the
grenade gun 668 (the other way round at first; the user found it in game, 2026-11-09). A pack in `mods\player\shotgun\` or `mods\player\grenade_gun\` replaces that one; pack.ini as the
pistol's (scale, light, up, forward, side, tilt, yaw, roll), read when the game starts. The VR menu's gun sliders
and the grip tool are the pistol's only.

A gun with only material colours (no texture): `blender -b --factory-startup --python tools/gun_flat_prep.py --
<model .obj/.fbx/.blend> <out folder> --muzzle AXIS --up AXIS --grip PART [--drop PART] [--preview side.png]`
applies modifiers, bakes the colours into palette.png, stands it and prints the anchors and the scale. Use the
"rear-half anchor" (the middle of the gun's rear half, as the game takes it) for gun_convert.py, and scale = the
game's length / the model's:

| Pack | Commands | scale |
|---|---|---|
| shotgun\spas-12 | `gun_flat_prep.py -- "Spas 12.blend" <out> --muzzle +x --up +z --grip Cube.002`, then `gun_convert.py model.glb palette.png gun.bin -0.0030 -0.0050 -4.2805` | 59.7 |
| grenade_gun\hk69 | `gun_flat_prep.py -- "HK69 1.obj" <out> --muzzle -y --up +z --grip HK69_1_Trigger_1 --drop 40mm_Grenade_1 --drop 40mm_Grenade_1_Projectile_1`, then `gun_convert.py ... -0.0001 0.0678 -0.0035` | 1165.5 |

## An unrigged character in a T-pose; a pack bundled with the mod (2026-11-10)

`Models\sci-fi-female-warrior` (an Adobe Fuse OBJ, 182 cm, T-pose, one mesh with eight materials and
separate `*_Opacity.png` maps; CC BY 4.0, by liamoliphant) was the first character shipped with the mod (no longer bundled since 2026-11-30; the mod ships no models, the
Model Packs download has them):

    blender -b --factory-startup --python tools/model_prep.py -- "<Models>\sci-fi-female-warrior" <out>\model.glb <out>\preview.png --autorig-tpose --maxtex 2048 --bake-shade
    python tools/body_convert.py <out>\model.glb "mods\player\regina\sci-fi warrior\body.bin" <out>\convert.png --stand-by-shoulders

- model_prep takes the first OBJ under `source\` when there is no FBX (a `__MACOSX` folder is skipped), and
  a `<name>Diffuse` texture with a `<name>Opacity` file beside it takes that as its alpha (the hair cards).
- `--autorig-tpose` (`tools/tpose_autorig.py`): joints from the mesh (arms' and legs' centre lines, the
  hand's four fingers grouped across it beyond the knuckles, the thumb forward of the palm) and from
  proportions of her height down the body; PLAIN bone names with three-joint fingers. Weights: the nearest
  bone, blended with its parent and children by 1/distance^6; hat, hair and mask wholly to the head.
  Blender's bone heat was tried and weights nothing here (clothing layered over the body).
- Bundled packs (none since 2026-11-30) live in the repo's `mods\` folder; `install.bat` copies them into the game and `install.bat
  uninstall` removes those folders only. Each carries `CREDITS.txt`; THIRD_PARTY_NOTICES.md lists it.

Second try (2026-11-10, after captures 1262 and 1998): joint heights from the Cammy pack's Mixamo rig (hips
0.56, hip joints 0.53, knees 0.275, ankles 0.048, neck 0.835 of her height); body_convert's fit is now torso
1.00 (was 0.72: legs too short for the torso, so the torso shrank, width and all, under full-size hips).
Weights now fade across each joint over one band per joint, as wide as the limb there; the glove copies
the skin's weights. `--maxtex 2048` keeps the body texture sharp; `--bake-shade` bakes soft light from above
and the normal maps' detail into the colours (the materials made non-metallic for it: the OBJ import makes
them metallic, which bakes black). A posed test render (arms down, elbow, wrist, knee, fist) checks a rig
before the game does.

Third try (2026-11-10, after captures 1318, 3402, 4270): body_convert prints where the torso puts each shoulder
joint against the game's ("shoulder right: torso socket ..., off by ..."); hers was 8 cm behind (Cammy's 2.5),
so the arms hung forward of their sockets. The rig now takes depths from the body's slices (hips at the hip
joints' depth, the neck at the neck's middle, the shoulder joint in the front part of the shoulder, 8% of her
height out), and body_convert `--stand-by-shoulders` (opt-in; every other pack re-converts byte-identical
without it) stands the chest up by its shoulders so they land on the game's: chest turned 3.3 degrees, hips
8.9 (Cammy 2.8, 8.7). The glove copies skin weights only where skin lies within 0.6% of her height under it
(most of the hand has none; copying from the wrist and fingers tied the palm to the forearm and the back of the
hand to the fingers), and the finger joints' blend bands are now as thin as the fingers (the 2 cm floor spread
each knuckle's bend over the back of the hand).

Fourth version (2026-11-10): rigged on Mixamo by the user instead (my own T-pose rig was not good enough in the
game). Mixamo's FBX has the full mixamorig skeleton with fingers but no materials, so model_prep names a
material after each mesh and the table TEXTURES['sci-fi-female-warrior'] gives its texture (eyes and lashes on
the body texture); `--fbx` takes the model from that file while the textures still come from the folder:

    blender -b --factory-startup --python tools/model_prep.py -- "<Models>\sci-fi-female-warrior" <out>\model.glb <out>\preview.png --fbx "<Mixamo FBX>" --maxtex 512 --bake-shade
    python tools/body_convert.py <out>\model.glb "mods\player\regina\sci-fi warrior\body.bin" <out>\convert.png

Textures 512 (the user's choice, nearer the game's look); the light bake now keeps one target per texture, so a
texture shared by several meshes is shaded once. No `--stand-by-shoulders`: Mixamo's chest needs 0.3 degrees,
its shoulder sockets 3 cm behind the game's (Cammy 2.5) and 3.3 cm wide. tpose_autorig.py stays for models
nobody can rig on Mixamo.

Fifth version (2026-11-10, after captures 1544 and 847): the Mixamo FBX now lives in
`<Models>\sci-fi-female-warrior\mixamo\Sci-Fi FW.fbx`. Build:

    blender -b --factory-startup --python tools/model_prep.py -- "<Models>\sci-fi-female-warrior" <out>\model.glb <out>\preview.png --fbx "<Models>\sci-fi-female-warrior\mixamo\Sci-Fi FW.fbx" --maxtex 512 --bake-shade --wrist-band 0.02 --drop-shoulders 22 --arms-down 30
    python tools/body_convert.py <out>\model.glb "mods\player\regina\sci-fi warrior\body.bin" <out>\convert.png --arms-to-sockets --arms-out=20 --head-scale=0.92 --hips-upright=0.4

- model_prep `--wrist-band F`: Mixamo put the forearm-to-hand blend all on the forearm side, under the glove cuff,
  so the wrist hinged at the cuff; the split is re-spread as a smooth step over F of her height either side of the
  joint (fingers' and thumb's shares kept).
- body_convert `--arms-to-sockets`: her shoulders are 3.3 cm a side broader than Regina's; the arms were pulled in
  onto the game's shoulder joints and sank into her shoulders (looked narrow). Each upper arm now starts at the
  torso's socket across and ends at the game's elbow (x only, so raising the arm forward keeps it there).
- body_convert `--head-scale=0.92`: all of a model's extra height is above the head joint (the rest is fitted to
  the game). She stood 1837 units soles-to-top (Cammy 1795, Beka 1814, Grace 1785, Jill 1718), eyes about 4.5 cm
  over Regina's 1650; now 1808. body_convert prints "height as stood" for every model.
All three are opt-in; the other packs re-convert byte-identical.

Sixth version (2026-11-11, capture 1385): her shoulder line ran level from the neck to a square corner, the T-pose's
shape kept by the chest (the game has no clavicle). model_prep `--drop-shoulders 13` turns the rig's clavicle bones
down 13 degrees and bakes it, so the trapezius slopes by Mixamo's own clavicle weights; the arm joints are put back
where they were (body_convert fits the torso by the shoulder joints' height: lowered joints only grew the torso 12%).
body_convert `--arms-to-sockets` now meets the socket across and down. Fit and height unchanged (torso 1.02, 1808).

Seventh version (2026-11-11, captures 3969, 3279, 2921, 1658 and the user's reference figure):
- Pinched shoulders: the game hangs a T-pose's arms down about 80 degrees at one joint with plain skinning, which
  collapses the shoulder top. model_prep `--arms-down 35` bakes the arms 35 degrees down first with Blender's
  volume-keeping (dual quaternion) skinning; the game turns the rest.
- Light step at the shoulder: the bake's sun was overhead, so the T-pose arms' tops baked bright and faced outward
  once hung. The sun now comes from in front, a little above (a front-facing surface stays so however an arm hangs).
- Arms ahead of the torso: `--arms-to-sockets` now meets the socket front-back as well (30 units back here).
- Seat jutting out: body_convert `--hips-upright=0.4` keeps 40% of the hips' stand-up turn (7.8 -> 3.1 degrees).
  The glute centres came out even as well (-81 / +82, were -53 / +81).

Eighth version (2026-11-11, capture 853 and the user's sketch of the shoulder line): shoulders still a little narrow
and square. Clavicles turned down 22 degrees (was 13; arms then 30 more, was 35, the same total), and body_convert
`--arms-out=20` sets each arm root 2 cm further out than its socket, so the shoulder cap stands past the frame.

## A Daz Studio character (Genesis 8), 2026-11-14

Export from Daz: zero pose (its arms-down A-pose), Base resolution, polygon hair, File > Export > FBX (2014 binary,
figures, bones, props; collect textures). The `<name>.images` folder may be renamed when copied: model_prep finds
linked textures by file name anywhere in the model folder. `Models\Regina Reimagined` (personal pack, not bundled):

    blender -b --factory-startup --python tools/model_prep.py -- "<Models>\Regina Reimagined" <out>\model.glb <out>\preview.png --fbx "<Models>\Regina Reimagined\Regina_1.fbx" --drop "FPE Blush Effect 8F.Shape" --drop "ACFreckles_2126.Shape" --drop "zip1.Shape" --drop-material Cornea --drop-material EyeMoisture --shell-hair "Hair_MX_551322.Shape=0.8:5000" --budget 50000 --cull-covered 1.5 --maxtex 512 --bake-shade
    python tools/body_convert.py <out>\model.glb "<game>\mods\player\regina\regina reimagined\body.bin" <out>\convert.png

- body_convert knows the Genesis 8 rig (DAZ table: bend/twist bones, pectorals as soft joints, eyes).
- Daz UVs are tiles (UDIMs: torso 1, legs 2, arms 3, mouth 4, eyes 6); model_prep folds every face into the first
  tile (same texels with a repeating sampler; the bake only fills 0..1).
- Transparency: the image wired to Alpha, else an `<name>_O` beside `<name>_D` (the eyelashes).
- The light bake sets materials non-subsurface (Daz skin's subsurface baked black).
- Size: ~710k vertices to ~47k (mod limit 65535 after UV splits): overlay shells dropped (blush, freckles: they would
  flicker on the skin), clear eye shells dropped (drawn opaque by the game), the 551k hair (5946 ribbons) thinned to 1
  in 6 ribbons of ~6 segments, everything but the body water-fill decimated (`--budget`).
- Fit torso 1.13, upper arms 0.97, forearms 0.91; shoulder sockets 0.7 cm across, 3.4 back; height as stood 1882
  (heeled boots). No extra body_convert options needed.

Hair rebuilt (2026-11-14, the user's request): model_prep `--shell-hair MESH[=VOXEL_CM:VERTS]` melts the 5946 ribbons
and cap into one volume (voxel remesh 0.8 cm), smooths it, cuts it to 5000 vertices, unwraps it, bakes the ribbons'
colour onto it (Cycles selected-to-active), copies their weights and replaces them: a solid bob, 551k -> 5k
vertices. `--cull-covered CM` deletes the body's faces with clothing within CM along the normal at every corner
(skin poked through the reduced suit; 6003 faces, body 14833 -> 9240 vertices). Total 50797 after UV splits.

Height, colour, gun (2026-11-14, captures 1145 vanilla / 853 / 1545): beside vanilla Regina she stood ~13% taller,
all of it from the waist up (legs and feet are the game's; the torso was fitted 1.13 to reach the game's shoulders,
head included). Current build (supersedes the lines above):

    blender -b --factory-startup --python tools/model_prep.py -- "<Models>\Regina Reimagined" <out>\model.glb <out>\preview.png --fbx "<Models>\Regina Reimagined\Regina_1.fbx" --drop "FPE Blush Effect 8F.Shape" --drop "ACFreckles_2126.Shape" --drop "zip1.Shape" --drop-material Cornea --drop-material EyeMoisture --drop-material gun --shell-hair "Hair_MX_551322.Shape=0.8:5000" --budget 50000 --cull-covered 1.5 --tint "Default.001=0.36,0.41,0.52:0.6" --tint "Default.002=0.22,0.26,0.38:0.5" --tint "Default.004=0.24,0.28,0.38:0.4" --tint "Boots=0.22,0.26,0.36:0.3" --tint "Heel=0.22,0.26,0.36:0.3" --maxtex 512 --bake-shade
    python tools/body_convert.py <out>\model.glb "<game>\mods\player\regina\regina reimagined\body.bin" <out>\convert.png --arms-to-sockets --torso-scale=0.93 --head-scale=0.93 --neck-drop=15 --eye-joints
  (`--eye-joints`, step 148: the eye bones kept as joints of their own so the mod's look-at turns the eyes too;
  a rig without eye bones prints so and keeps them on the head.)

- body_convert `--torso-scale=K`, `--neck-drop=N`: height as stood 1877 -> 1776; arms follow the shoulders with
  --arms-to-sockets (root 2.7 cm below the game shoulder; 0.90 put it 3.6 cm and was eased back).
- model_prep `--tint MATERIAL=R,G,B[:K]` (brightness kept, colour moved toward R,G,B): suit to steel blue, corset,
  gloves, belt, leg gear and boots toward navy. `--drop-material gun` takes the gun off the belt (holster stays).

Rump reshaped (2026-11-15): the user re-exported from Daz as `regina_2.fbx` with the glutes reduced (suit at the
rump 1.4 cm less deep, 2 cm narrower; the rest of the figure moved under 1 cm). That export left the hair out, so
model_prep's new `--add-from FBX=MESH` takes the hair mesh from `Regina_1.fbx` and binds it to the new file's
armature (same Genesis 8 bone names). Current build: the line above with
`--fbx "<Models>\Regina Reimagined\regina_2.fbx" --add-from "<Models>\Regina Reimagined\Regina_1.fbx=Hair_MX_551322.Shape"`;
body_convert unchanged. Height as stood 1792, 50585 vertices.

Four texture maps (2026-11-17, the user's request, to repaint them): model_prep `--atlas NAME=MAT,MAT,...` lays the
listed materials' textures (after `--tint`, before the light bake) out as square tiles of one image NAME (each tile its
texture's own size; two squares side by side before any tile is halved; `--atlas-size N`, default 1024), moves their
faces' UVs into their tile and gives them one material. `--atlas-dir DIR` saves each map unlit as `DIR\NAME.png`; a
`NAME.png` already there is used instead (a repainted map; its layout must stay as saved). The maps live in
`Models\Regina Reimagined\atlas\` (Face 1024x1024, Body 1024x1024, Hair 1024x512 with the lashes' cut-out alpha,
Accessories 2048x1024). Build: the regina_2 line above plus

    --atlas "Face=Face,Lips,Ears,EyeSocket,Irises,Pupils,Sclera,Mouth,Teeth" --atlas "Body=Torso,Arms,Fingernails,Legs,Toenails" --atlas "Hair=HairShell,7_LOD-1-Group-84-Sub-1--esf-HairEyelash00" --atlas "Accessories=Default,Default.001,Default.002,Default.004,Default.005,Boots,Heel,BigHeel,Leather01,Leather02,Sole,Top" --atlas-dir "<Models>\Regina Reimagined\atlas"

14 textures -> 4, 28 batches -> 10, same look (front previews matched). Once the maps are repainted, `--tint` no
longer affects them (the painted colour is used as is); the light bake still is.

Body map tightened (2026-11-17): model_prep `--atlas-tight NAME` repacks a map's UV islands that faces still use (the
skin under the clothes was culled: 8% of the Body map in use) into the smallest square keeping at least 0.85 of the
detail (Cycles emission bake from the old UVs to the new; `uv.pack_islands` with rotation, overlaps kept together;
cut-out maps are left alone). Body 1024x1024 -> 512x512 with 1.34x the texel density. The repack is repeatable (a
second build from the saved map came out byte-identical), so a repainted Body.png stays aligned while the FBX and the
build options stay the same. Build: the four-map line plus `--atlas-tight Body`.

Face blend (2026-11-17, the user's request): the head tile of `atlas\Face.png` (pixels 0..512 across, 512..1024 down)
is a blend made with PIL (script and its inputs in backups/2026-11-17_regina_reimagined_face_blend/source/fuse.py):
the original pale head with its blush and eye shadow lifted toward plain skin, brows lightened and softened, freckles
taken from the user's repainted face (its small dark spots, nose and cheeks, at 70%), lips in the repainted colour
mixed 60/40 with the old and slightly lighter. The rest of Face.png is unchanged. Build line unchanged.

## Game lights (step 141, 2026-11-17)

Body packs can be lit by the game's own lights (the PS1 GTE model the game loads per bone: a steady directional light,
the nearest room lamp, coloured, plus an ambient colour; read in the DLL, see HANDOVER step 141). For that the pack's
textures carry creases only, no baked sun, and pack.ini says so:

    [model]
    shading = ao       ; lit by the game's lights in the menu's Soft and Sharp (Off and Flat as named)
    game_light = 1     ; brightness under them (1 = as the game lights it); light = is for the made-up modes

model_prep `--bake-ao` bakes ambient occlusion only (Cycles AO, distance 6 cm; texel x 0.35 + 0.65 x AO) in place of
`--bake-shade`. Regina Reimagined: the four-map line with `--bake-ao` for `--bake-shade`. Packs without the key keep
the made-up light (step 142: menu Off, Flat, Soft, Sharp; Soft wraps the game's lights round for softer shading).

## Which original texture is where in an atlas map (2026-11-21)

`python tools/texture_sources.py <model.glb before --atlas> <model.glb after> <atlas dir> <out dir>` matches the
two models' triangles by position and paints each atlas map by the texture its triangles had before:
`<map>_sources.png` (colour key underneath) and `<map>_overlay.png`. Used for Regina Reimagined's
`Models\Regina Reimagined\textures_to_replace\` (what to repaint before the pack can ship).

## Fresh textures and new boots for Regina Reimagined (2026-11-21)

- model_prep `--texture-swap DIR`: every image the FBX links whose name (no extension) matches a file under DIR is
  read from that file (repainted textures in the originals' layouts). An FBX's embedded copy is dropped first, or
  Blender keeps showing it. hand_from_rig.py takes the same option.
- model_prep `--boots FILE[:TOE_DEG]` (tools/boots_fit.py): one boot model fitted to both feet. The boot's heel seat
  is measured (outsole slices behind the ball) and her foot turned to the ankle-to-toe angle whose heel lift matches
  it (searched 15..70 degrees; a number fixes it), baked as the rest. The boot is cut down (base ~3000 vertices,
  small parts ~1500), turned with each foot's own direction (Daz feet turn out ~24 degrees), scaled to the foot's
  length + 2.5 cm, widened to the foot and to the leg in bands up its shaft (+1 cm), its sole 1.8 cm under the
  foot's lowest point, its shaft centred on her ankle and lower shin, stretched / moved along the foot until toe
  and heel are inside; mirrored for the right; skinned by Data Transfer from the body; her feet inside removed.
  Drop the figure's own footwear with --drop. A colour texture wired to Alpha is unwired (solid boots).
- model_prep `image()`: a `--tex` path with forward slashes was taken for a separate opacity map of itself (the
  boots came out see-through); paths are now compared normalised.
- Build (into an empty --atlas-dir, then the maps copied to `Models\Regina Reimagined\atlas\`): the four-map line
  with `--bake-ao`, plus `--drop "FXF_Boots_36530.Shape" --texture-swap "<Models>\Regina Reimagined\textures_to_replace\your_maps_now"
  --boots "<...>\vintage-boots\source\BootsGEO.fbx" --tex "leather=<...>\textures\bootGEO_leather_BaseColor.png"
  --tex "hooks_laces=<...>\textures\bootGEO_laceAndHooks_BaseColor.png"`, the Accessories atlas list ending
  `...,Default.005,leather,hooks_laces`, no boot tints. Exact script: backups/2026-11-21_regina_reimagined_fresh_textures_boots/rr_build.sh.
  body_convert as before with `--eye-joints`. Height as stood 1795 (was 1792).
- (2026-11-21, later) boots_fit `cut_inside`: after the boots, every other skinned mesh's faces wholly inside a boot are
  removed (under the boot's top less 4 cm; all eight level rays meet the boot within 15 cm, so what shows through an
  opening stays). Same build line.
- (2026-11-21, later) `--blend-seam MAP[:CM]` (tools/seam_blend.py): on the finished map, every UV seam's small colour
  step (under 0.12) faded from both sides to the middle within CM (3). `--fix-normals MESH`: each face turned to point
  out of the character (ray tests), for a garment whose faces point both ways. --bake-ao: targets prefilled with -1
  (a fully occluded texel is shaded, not taken for outside), 64 samples, single dark specks taken out. Regina
  Reimagined's line adds `--fix-normals "bodysuit A.Shape" --blend-seam Body`.

## A ready-made hair mesh for Regina Reimagined (2026-11-28)

model_prep `--hair-mesh MESH=FILE` replaces the figure's hair MESH with the first mesh in FILE (.blend or .fbx),
already fitted in place (`tools/meshy_hair.py`) and UV-mapped (`tools/hair_uv.py`). It is kept whole (`--budget`
leaves it out: the cut to the budget's cap twisted thin strands), takes the old hair's weights (Data Transfer,
nearest face), material HairShell (so the `--atlas "Hair=HairShell,..."` entry is unchanged). Texture: `--hair-tex
PNG`, or without it the old hair's strand colour baked onto the new UVs (its scalp-cap material left out; texels no
ray reached take the average) - a stand-in until a painted hair texture comes.
- Regina Reimagined: the user's own lower-poly hair (Meshy AI, 6833 vertices, 8932 faces, 151 strand pieces), fitted
  with `meshy_hair.py -- <hair .blend> regina_2.fbx <out> --ref Hair_MX_551322.Shape --ref-fbx Regina_1.fbx --cap
  "Gwou Cap" --cutout 1 --uniform 1 --align-y front --lift 0.3 --verts 100000000` (scale 0.1697), then hair_uv.py.
  Source kept in `Models\Regina Reimagined\hair_v2\Regina_Hair_v2.blend`. Build line: the previous one with
  `--shell-hair "Hair_MX_551322.Shape=0.8:5000" --budget 50000` changed to `--hair-mesh
  "Hair_MX_551322.Shape=<Models>\Regina Reimagined\hair_v2\Regina_Hair_v2.blend" --budget 52700` (the other meshes
  keep their sizes). Exact script: backups/2026-11-28_regina_reimagined_new_hair/rr_build.sh. body_convert as before.
- For the painted texture later: paint over `hair_v2\Regina_Hair_v2_UV_layout.png` (2048x1024), add `--hair-tex <png>`.
- (2026-11-28, later) `tools/hair_pull.py` brings one side of a fitted hair in toward the face: that side, past
  --from-x (4 cm) from the middle, slid in by --shift (1.2 cm), full from the cheek (--full-z 1.64) up to a fade at
  the temple (--top-z 1.70), fading out behind (--back-y 0.03:0.10) and below the jaw (--bottom-z 1.56:1.50); the
  moves smoothed (Gaussian 1.5 cm) so strands move whole; pulled hair kept --gap (0.3 cm) off the skin, or no
  nearer than it was (hidden inner layers). Strands keep their shape and flare (--squeeze K would flatten them; off).
  UVs unchanged. Regina Reimagined: `hair_pull.py -- hair_v2\Regina_Hair_v2.blend regina_2.fbx
  hair_v2\Regina_Hair_v3.blend` (defaults), build line with `Regina_Hair_v3.blend`
  (backups/2026-11-28_regina_reimagined_hair_pull/rr_build.sh).
- (2026-11-28, later) `--hair-tex PNG` is kept above --maxtex (it was cut to 512 like the rest; now up to the atlas
  tile, 1024). With --hair-mesh, --bake-ao leaves the hair's map unshaded: its UVs wrap round the head, layers share
  texels, and the hidden inner layers' occlusion darkened the outer hair in blotches (the painted texture carries its
  own shading). Regina Reimagined: the user's hair texture (`hair_v2\Regina_Hair_texture.png`, 1440x720) with
  `--hair-tex`; Hair map now 2048x1024. Script: backups/2026-11-28_regina_reimagined_hair_texture/rr_build.sh.
- (2026-11-29) `tools/hair_scale.py`: a fitted hair scaled about the middle of the skull (--scale K), lowered
  (--lower CM, full from 6 cm below its top, none at the top so the crown stays on the skull) and moved forward
  (--forward CM); hair the skull then pokes into pushed back out (smoothed, as hair_pull). UVs unchanged.
  model_prep `--scalp-tint CM` (tools/scalp_tint.py): on the finished map, the scalp within CM of the --hair-mesh hair
  (the head's top 9 cm) painted the hair's root colour, so the parting and any poke-through read as hair. Culling
  the scalp was not used: the hair has gaps (the parting), which would open onto the head's empty inside.
  Regina Reimagined: `hair_scale.py -- hair_v2\Regina_Hair_v3.blend regina_2.fbx hair_v2\Regina_Hair_v4.blend
  --scale 0.95 --lower 1.5 --forward 0.5`, build line with Regina_Hair_v4.blend and `--scalp-tint 1.0`
  (backups/2026-11-29_regina_reimagined_hair_v4/rr_build.sh).
- (2026-11-30) `--add-fit FBX=MESH`: a mesh rigged to the same skeleton but exported on another shape (Daz eyelashes
  saved from a default face) moved onto this figure by its shared bones' rest heads (per-axis scale and offset,
  least squares), bound like --add-from; UVs outside 0..1 brought back by whole tiles. `--drop-material NAME` now
  also drops NAME.001 etc. Regina Reimagined's lashes: `--drop "Chunli Eyelashes_7118.Shape" --add-fit
  "<Models>\Regina Reimagined\lashes\regina_eyelash.fbx=Genesis8FemaleEyelashes.Shape" --tex
  "Eyelashes=<Models>\Regina Reimagined\lashes\regina_lashes_colour.png"`, Hair atlas list `HairShell,Eyelashes`
  (backups/2026-11-30_regina_reimagined_own_lashes/rr_build.sh). Preview note: Blender Workbench ignores cut-out
  alpha (card lashes show as solid bands there); check them in EEVEE.
