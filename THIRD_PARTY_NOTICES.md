# Third-party notices

## DXVK (`third_party/dxvk/`)

`d3d9_dxvk.dll` is built from the Tomb Raider: Legend VR mod's fork of
[DXVK](https://github.com/doitsujin/dxvk) 3.1, which adds a D3D9 VR interop
extension (`src/vr/d3d9_vr.h` is its interface header). zlib/libpng licence;
see `third_party/dxvk/LICENSE`.

## OpenVR (`third_party/openvr/`)

`openvr.h` and the 32-bit `openvr_api.dll` from Valve's
[OpenVR SDK](https://github.com/ValveSoftware/openvr).
BSD 3-Clause licence; see `third_party/openvr/LICENSE`.

## TRAWindowed

The D3D9 proxy wrapper shape in `src/proxy/` follows
[TRAWindowed](https://github.com/chreden/trawindowed) by chreden.

MIT License

Copyright (c) 2018 chreden

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## VR hand models (`src/vr/hand_mesh.h`)

The hand meshes and skin texture come from the Godot
[OpenXR hand tracking demo](https://github.com/godotengine/godot-demo-projects)
(`assets/gltf/LeftHandHumanoid.gltf`, `RightHandHumanoid.gltf`, `hand.png`),
converted by `tools/gen_hands.py`. MIT licence:

> Copyright (c) 2014-present Godot Engine contributors.
> Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## Low Poly FSP 45 (Model Packs download: `mods/player/pistol/fsp-45/`)

"Low Poly FSP 45" by samanthacford, licensed under Creative Commons Attribution (CC BY). Changed for this
mod: its parts joined into one mesh and stood muzzle forward (`tools/gun_prep.py`), and converted to the
mod's `gun.bin` format (`tools/gun_convert.py`), sized and placed in the hand by its pack.ini. The pack's
`CREDITS.txt` says the same.

## Low-Poly SPAS-12 (Model Packs download: `mods/player/shotgun/spas-12/`)

"Low-Poly SPAS-12" by TastyTony (https://sketchfab.com/3d-models/low-poly-spas-12-c95154ea2348443e9195250a6ad122cb),
licensed under Creative Commons Attribution 4.0 (CC BY 4.0, https://creativecommons.org/licenses/by/4.0/). Changed
for this mod: modifiers applied, its material colours baked into one small palette texture and the model stood
muzzle forward (`tools/gun_flat_prep.py`), and converted to the mod's `gun.bin` format (`tools/gun_convert.py`),
sized and placed in the hand by its pack.ini. The pack's `CREDITS.txt` says the same.

## HK69 (Low-Poly) (Model Packs download: `mods/player/grenade_gun/hk69/`)

"HK69 (Low-Poly)" by GoldbergR (https://sketchfab.com/3d-models/hk69-low-poly-e619f394686a427cac96a45165323490),
licensed under Creative Commons Attribution 4.0 (CC BY 4.0, https://creativecommons.org/licenses/by/4.0/). Changed
for this mod: the 40mm grenade left out, its material colours baked into one small palette texture and the model
stood muzzle forward (`tools/gun_flat_prep.py`), and converted to the mod's `gun.bin` format
(`tools/gun_convert.py`), sized and placed in the hand by its pack.ini. The pack's `CREDITS.txt` says the same.

## Regina Reimagined (Model Packs download: `mods/player/regina/regina reimagined/`)

By Rototrobot (model, eyelashes, hair and textures), licensed under Creative Commons Attribution-NonCommercial 4.0
(CC BY-NC 4.0, https://creativecommons.org/licenses/by-nc/4.0/). Not covered by the mod's Apache 2.0 licence. Her
boots are the work below.

## Vintage Boots (in the Regina Reimagined pack)

"Vintage Boots" by CarlosTeorresVFX, licensed under Creative Commons Attribution (CC BY). Changed for this mod:
reduced in detail, mirrored for the other foot, turned, scaled and placed on each of her feet, given her leg
and foot bone weights (`tools/boots_fit.py`), its textures laid into the pack's Accessories map with creases
baked in, and converted to the mod's `body.bin` format. The pack's `CREDITS.txt` says the same.
