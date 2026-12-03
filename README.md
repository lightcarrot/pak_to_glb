# Pak to GLB

A small Windows app that turns Sea of Thieves weapon mod `.pak` files into `.glb` (glTF binary) models and tells you
which in-game weapon each one replaces.

![Pak to GLB](docs/preview.png)

## Features

- Drop `.pak` files on the window (or click the box to pick them). Each one converts on a background thread, with
  progress.
- Shows the weapon the mod replaces: Eye of Reach, Blunderbuss, Flintlock Pistol, Double Barrel Pistol, Cutlass,
  Heavy Sword, Throwing Knives (others are named, marked as unsupported).
- 3D preview of the result, opened as soon as a conversion finishes: drag to turn, right-drag to pan, wheel to zoom,
  double-click to reset, Esc to go back.
- Copies each `.glb` into the Custom Models folder (`C:\CarrotHack\CustomModels\Weapons`), on by default.
- The `.glb` goes next to the pak or into a folder of your choice; textures are capped at 1024, 2048 (default), 4096 or
  kept at full size.
- Settings are kept in `pak_to_glb.ini` next to the exe.

## Download

Get `pak_to_glb-win64.zip` from [Releases](../../releases) (or the latest build's artifact under Actions). It is a
single exe; nothing to install.

## Build

Visual Studio 2022 (or its Build Tools) with the *Desktop development with C++* workload:

```powershell
./tools/build.ps1            # bin\Release\pak_to_glb.exe
```

or open `pak_to_glb.sln`. All dependencies are in `third_party/`.

## Command line

```text
pak_to_glb [options] [file.pak ...]

  --cli                 convert without a window (exit code 1 if any failed)
  --out <dir>           write the .glb files into <dir> (default: next to each pak)
  --max-tex <n>         texture size limit: 1024, 2048, 4096 or 0 for full size
  --no-copy             do not copy into the Custom Models folder
  --log <file>          also write the output to <file>
  --verify <glb ...>    parse .glb files back and check them
  --preview <glb>       open the 3D preview of a .glb
  --shot <png>          save a screenshot of the window and exit
  --size <W>x<H>        window size
  --version, --help
```

Options given on the command line are not saved.

## What it handles

- Pak versions 1 to 3, uncompressed or zlib-compressed entries. Encrypted paks are not supported.
- Unreal Engine 4.10 packages (Sea of Thieves): `SkeletalMesh` and `StaticMesh`, LOD 0. Skeletal meshes are written in
  their bind pose, without bones.
- Textures: DXT1/3/5, BC4, BC5, BGRA8, RGBA8, G8, stored in the `.glb` as PNG. Roles come from the name suffix: `_di`
  base colour, `_no` normal map, `_mr` the game's mask texture.
- Space: Unreal centimetres, Z up become glTF metres, Y up.

## Licence

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the included libraries and fonts.
