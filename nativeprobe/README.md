# Native Map Probe v0.0.54

This separate diagnostic does not change the recovery branch or alter the game's map presentation.
It validates two Wii U v208 instruction signatures from the Cemu GUI patch before sampling screen 42 from the research-documented UI manager. It also observes the known 192x192 map candidate binds, last slot-0 GX2 color target, and scan-out buffers. Texture-bind target association is only a proxy: display lists can delay execution.

## One capture
1. Replace the existing MapProbe.wps with the new test file (do not install both).
2. Launch BOTW normally and wait until gameplay is active.
3. Hold TV and press Y. Walk for about two seconds, open the normal map (minus), wait about three seconds, close it and walk until the saved notification.
4. Retrieve native-map-probe.txt from the SD card. Repeating the chord appends another capture without rebooting.
5. If the SIGNATURE row shows verified=0, native UI memory inspection is skipped. The native callback hook is enabled only after both signatures and pane names match, the map mode is valid, and the entry instruction is safe to relocate.

No GX2CopySurface, GX2DrawDone, buffer writes, or per-frame SD writes. v0.0.54 conditionally installs two native pass-through instruction hooks, removed with the other hooks at title exit. The SD writer runs once after each capture. This is not a live map display build. The addresses and structure offsets are version-specific hypotheses, not proof of correct GamePad routing.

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

## v0.0.53 — native layout pass correlation

Preserves the 10-second v0.0.52 capture. At the first capture, after verifying both v208 code signatures, both pane names and map mode, check the translated GameScene_Layout entry for a safe standard PPC prologue. Register one title/version-scoped FunctionPatcher hook for the documented layout delegate. A rejected or inactive hook leaves the original v0.0.52 diagnostics available. The hook calls the original exactly once with unchanged arguments and does not draw or redirect anything. Only during recording, inspect the documented step/pass and render-buffer metadata; correlate matching 192x192 candidate binds within the original callback on the same CPU thread. No lock is held across the original callback; fixed-size tables, no image reads, no GPU waits. 

Look for LAYOUT status=active, PASS step=1 pass=8, actual passTarget dimensions, and scoped candidate counts in each ROW. If no candidate is scoped, the bind may occur outside layout or through recorded display lists; do not infer absence of a map. The hook is not yet a map display implementation.

Reference: [WiiXLaunch layout callback](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/graphics/gx2.hpp#L1117-L1223).

## v0.0.54 — native pane and DRC draw contexts

Hardware v0.0.53 captured 349/349 candidate binds within TV pass 8 and DRC draw passes 9, 13, 25 with no candidate binds. Preserve that layout hook and inspect the native map/icon pane virtual Draw and DrawSelf slots. The additional Pane::Draw hook is enabled only if at least one independently name-verified pane's virtual Draw slot matches the translated executable entry, that entry has a relocatable standard PPC prologue, and the version-scoped layout hook is active. The hook invokes the original exactly once with unchanged arguments. During recording, match only known pane pointers or a small DRC sampling window (first 32 draw calls per DRC pass/target). Log actual drawInfo addresses, pane names, call sites, visibility and vtable slots. No additional draws, pane mutations or render-state changes. Since the base Draw may be called by many panes, this second hook is a diagnostic, not intended for a release build. 

Read PANEHOOK, PANE lines, and per-interval mapDraws, iconDraws, drcPaneSamples. DRC samples are bounded, not exhaustive. A drawInfo pointer is valid only during the original render invocation, not a safe object to cache and reuse later.
