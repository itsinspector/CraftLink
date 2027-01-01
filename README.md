# CraftLink

An unofficial Minecraft port for the **Nintendo DSi** and the **Nintendo 3DS**, with worlds that two
consoles can share over Wi-Fi.

> **Based on [OldGenCraft](https://github.com/Pencea-Flavius/OldGenCraft) by Pencea-Flavius**, used and
> modified under the GNU GPL v3.0. CraftLink is a separate project: please do not report its bugs there.

## What CraftLink adds

Changes made from December 2026 to January 2027, on top of OldGenCraft 2.2.1:

- **A Nintendo DSi version** (`src/platform/nds`, `src/render/nds`), with its own renderer, a touch
  interface in the style of the old Pocket Edition, auto-jump, three button schemes, sounds and mob skins.
- **Shared worlds** (`src/net`): one console opens its world, another one joins. Nintendo DSi and
  Nintendo 3DS can play together, and either of them can be the host.
- On the 3DS, a **Join Game** screen and **Open to Friends** in the pause menu.

The other platforms of OldGenCraft are still in the source, but are not tested here.

## Play together

1. Connect both consoles to the same Wi-Fi network. The DSi uses the connection saved in its settings.
2. On the first console, open a world, pause and choose **Open to Friends**.
3. On the second, choose **Join Game** and pick the world.

Both consoles need the same version of CraftLink. Two players at most. For now a guest cannot use
enchanting tables, anvils, brewing stands, beacons, villagers or signs, and nobody can go to another
dimension while a friend is in the world.

## Install

| Console | What to do |
|---|---|
| **Nintendo DSi**, or a 3DS with TWiLight Menu++ | Copy `craftlink.nds` to the SD card and start it in DSi mode. |
| **Nintendo 3DS** | Copy `craftlink.3dsx` to `3ds/` and the `data` folder to `3ds/mcoldgen/data/`, then use the Homebrew Launcher. Worlds are in `3ds/mcoldgen/saves/`. |

For sound on the 3DS, dump the DSP firmware once from the Rosalina menu of Luma3DS.

## Minecraft's files

Most textures, sounds and music belong to Mojang and are **not in this repository**. You need your own
copy of Minecraft: Java Edition. Install it on a computer, run `tools/get_minecraft_files.pyw` (Python 3
with tkinter, and ffmpeg) and press the button: it fills in the `data` folder.

A built `.nds` has those files inside it, so do not share it.

## Build

With [devkitPro](https://devkitpro.org/) and Python 3:

| Console | Needs | Command | Result |
|---|---|---|---|
| Nintendo DSi | `nds-dev`, `libfat-nds`, Pillow | `make -f Makefile.nds` | `build/nds/craftlink.nds` |
| Nintendo 3DS | `3ds-dev`, `3ds-libpng` | `make -f Makefile.3ds` | `build/3ds/craftlink.3dsx` |

## Credits

- **[OldGenCraft](https://github.com/Pencea-Flavius/OldGenCraft) by Pencea-Flavius**: the game this one is
  made from: world storage, renderers, menus and the ports to the other consoles. The people who helped
  with it are in [its credits](https://github.com/Pencea-Flavius/OldGenCraft#credits).
- **itsinspector**: CraftLink.
- **Mojang** and **Microsoft**: Minecraft.
- Code from other projects is listed in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

## License

The engine code is under the **GNU General Public License v3.0**, see [LICENSE](LICENSE). If you
distribute a modified version, you have to publish its source under the same license.

The GPL does not cover the gameplay and world logic, which are based on Minecraft, or the game assets
in `data/`. Those belong to Mojang AB and Microsoft Corporation.

This is a non-commercial fan project, **not affiliated with or endorsed by** Mojang, Microsoft or
Nintendo. It comes with no warranty of any kind.
