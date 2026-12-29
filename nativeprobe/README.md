# Sheikah Slate U

**The Definitive Dual-Screen Experience for Breath of the Wild.**

*An unofficial Wii U Aroma plugin by Super64.*

The TV is Hyrule. The GamePad is your Sheikah Slate.

Sheikah Slate U transforms the Wii U GamePad into a responsive, interactive companion to the adventure. Navigate the world, manage equipment and use the Slate's abilities with a second screen that adapts naturally to gameplay.

[Download Sheikah Slate U — v0.1.22](https://github.com/BatMANe-Super64/-QuickResolution/actions/runs/52433192199)

## Features

### Live Sheikah Slate map
- Full-screen, live 854×480 GamePad presentation using the game's native terrain and markers.
- Enhanced 480×270 internal map render target, with a fixed resolution across zoom levels to avoid reallocating during zoom transitions.
- Touch-controlled zoom, interactive landmarks and destination selection.
- Retains the last outdoor map inside mapless shrines so you always know where you entered.
- Returns to the live map automatically after leaving interiors or menus.

### Touchscreen fast travel
- Tap an eligible travel destination directly on the GamePad map.
- Press **A** to travel or **B** to cancel.
- The native travel confirmation interface is suppressed during Slate-initiated travel, keeping the TV focused on gameplay.
- The game still enforces its own travel eligibility and restrictions.

### Touchscreen inventory
- Open the inventory with **+** and interact with it directly on the GamePad.
- Tap weapons, bows, arrows, shields or armour to equip them.
- Native action verification is retained; the intervening Equip dialogue is visually suppressed for automatic equipment.
- Ordinary controller-operated inventory menus remain available.
- Press **B** to return to gameplay.

### Interactive fullscreen map
- Open the world map with **−** on the GamePad.
- The map opens at its closest zoom level, extending the live map experience.
- Touch locations to move the native map selection.

### A responsive Slate
- Blue sensor pulses follow the native sensor's activity.
- Rune-specific colour feedback for Magnesis, Stasis, Cryonis and both Remote Bombs.
- Held bombs pulse; detonation produces an immediate blue flash followed by a longer fade.
- Activating the Camera rune mirrors the live view to the GamePad for photography.
- Loading screens are mirrored during supported transitions, with the live map returning automatically.

### Optional Slate Pro HUD
Enjoy a less cluttered TV while keeping the live interactive map on the GamePad. Enable **Slate Pro HUD (game HUD:PRO)** in Aroma and leave the game's own HUD setting on **Normal**. The plugin hides selected native HUD elements without disabling the underlying map and sensor logic.

## Installation

1. You need a Wii U running **Aroma** and a compatible Wii U copy of *The Legend of Zelda: Breath of the Wild* updated to v208.
2. Download the latest build artifact and extract `SheikahSlateU.wps`.
3. Remove any older `MapProbe.wps` or duplicate Sheikah Slate U plugin from your SD card.
4. Copy **only** `SheikahSlateU.wps` to `sd:/wiiu/environments/aroma/plugins/`.
5. Start Aroma, open its plugin configuration menu (**L + Down + Minus** on the GamePad), and enable **Sheikah Slate U**.
6. Launch Breath of the Wild. An activation notification confirms the plugin is enabled.

The plugin is disabled on first use and remembers your enabled and Pro HUD preferences across sessions.

## Controls

| Input | Action |
| --- | --- |
| Touch **+ / −** on the live GamePad map | Zoom in / out |
| Tap an eligible destination | Select a fast-travel destination |
| **A / B** | Confirm / cancel selected travel |
| Tap empty map terrain | Clear the current map selection |
| Physical **−** | Open interactive fullscreen world map |
| Physical **+** | Open touchscreen inventory |
| Tap supported equipment | Equip the selected item |
| **B** | Return from the native menu |
| **TV + Y** | Temporarily toggle Slate for the current session |

All normal in-game controls and native manual inventory choices remain available.

## How it works

Sheikah Slate U builds on the game's existing native UI and rendering pipeline. Instead of rendering Hyrule a second time, it redirects and reuses the native map target, native marker draws and the existing GamePad presentation path.

- No separate full-map rendering pass.
- No GPU readback or continuous framebuffer-to-CPU texture conversion.
- No continuous marker enumeration for touch selection.
- Fixed enhanced map target with native cache handoff reuse where possible.
- Native equipment and travel validation, rather than direct save-data or inventory modifications.
- No diagnostic SD log output or trace-recording shortcuts in the release build.

The enhanced map target has a higher raster workload than the original 192×192 map, and zoom-control artwork uses a small amount of existing-pipeline drawing. The aim is a smooth, low-overhead experience, not a claim that all rendering is free.

## Compatibility

- Wii U hardware, Aroma / WUPS.
- Designed for the Wii U v208 game update; native signature checks protect unsupported executable layouts.
- Real-hardware tested throughout development. Other regions, languages and every dungeon state have not all been individually verified.
- One-tap equipment currently verifies the native English Equip option. Other languages are not guaranteed.
- Final release-candidate regression testing is in progress.

This is a standalone plugin; Quick Resolution is not required. The two plugins can complement each other.

## Known limitations

- The live map remains north-up. A temporary viewpoint-relative compass while holding R is planned for a future update.
- Dedicated Divine Beast map behaviour is not yet fully tested.
- The game may decline travel or equipment actions when its native restrictions apply.
- Visual transitions may vary with game state; unsupported layouts fall back to safer native behaviour.

## Credits

Developed by **Super64**.

Built using the Wii U homebrew ecosystem, Aroma, WUPS, WUT and FunctionPatcher, with research informed by the Wii U GUI documentation in [Cemu graphic packs](https://github.com/cemu-project/cemu_graphic_packs) and [WiiXLaunch BOTW](https://github.com/BladesawStudios/wiixlaunch-botw).

**License:** GPL-3.0.

Sheikah Slate U is an independent homebrew project. It is not affiliated with, endorsed by, or distributed by Nintendo. No game files are included.

---

**The GamePad is no longer a secondary display. It's your Sheikah Slate.**
