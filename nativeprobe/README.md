# Native Map Probe v0.0.52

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

## v0.0.51

The v0.0.50 log did not distinguish unreadable instructions from a failed effective-to-physical translation. This build logs those separately, tests a known plugin data word, and uses the effective-address readability check on aligned words. It records a bounded histogram of map-candidate, TV, and DRC caller return addresses. The original signatures must still both match before the UI globals are dereferenced. A return address may belong to a shared wrapper/trampoline rather than the game. No native game function is patched or called.

## v0.0.52

The v0.0.51 capture proved the published link-time text addresses are unmapped on hardware, while the actual GX2 callers are mapped. Resolve against the loaded U-King RPX's textAddr via OSDynLoad_GetNumberOfRPLs and OSDynLoad_GetRPLInfo (the same patched loader APIs used by FunctionPatcherModule for offset-based hooks). Log module ownership and translate each observed caller into a link-time offset only if it is within the main executable text. A missing/ambiguous module or signature mismatch leaves UI inspection disabled. Candidate data roots must be within the reported main module's data range; native pane names still need verifying. No game code is patched, called or rewritten.

Reference: https://github.com/wiiu-env/FunctionPatcherModule/blob/main/source/PatchedFunctionData.cpp
