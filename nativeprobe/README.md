# Native Map Probe v0.0.50

This separate diagnostic does not change the recovery branch or alter the game's map presentation.
It validates two Wii U v208 instruction signatures from the Cemu GUI patch before sampling screen 42 from the research-documented UI manager. It also observes the known 192x192 map candidate binds, last slot-0 GX2 color target, and scan-out buffers. Texture-bind target association is only a proxy: display lists can delay execution.

## One capture
1. Replace the existing MapProbe.wps with the new test file (do not install both).
2. Launch BOTW normally and wait until gameplay is active.
3. Hold TV and press Y. Walk for about two seconds, open the normal map (minus), wait about three seconds, close it and walk until the saved notification.
4. Retrieve native-map-probe.txt from the SD card. Repeating the chord appends another capture without rebooting.
5. If the SIGNATURE row shows verified=0, native UI memory inspection is skipped. No game-address hooks are installed regardless of signature result.

No GX2CopySurface, GX2DrawDone, buffer writes, game instruction patches, or per-frame SD writes. The SD writer runs once after each capture. This is not a live map display build. The addresses and structure offsets are version-specific hypotheses, not proof of correct GamePad routing.

## Public research references
- [Cemu GUI patches](https://github.com/cemu-project/cemu_graphic_packs/blob/master/src/BreathOfTheWild/Graphics/patch_GUIAspectRatio.asm)
- [Cemu screen names](https://github.com/cemu-project/cemu_graphic_packs/blob/master/src/BreathOfTheWild/Graphics/patch_GUIScreens.asm)
- [WiiXLaunch v208 map pane notes](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/gui/map_layer.hpp)
- [WiiXLaunch v208 symbol records](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/data/symbols-wiiu-v208.csv)
