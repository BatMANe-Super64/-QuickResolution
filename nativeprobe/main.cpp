// Super64 Sheikah Slate U v0.1.84 — stable closest-zoom terrain feedback and sustained player-marker departure.
// Wii U v208 address references:
// Cemu graphic packs / BreathOfTheWild / Graphics / patch_GUIAspectRatio.asm
// WiiXLaunch BOTW / gui/map_layer.hpp and game/map.hpp.
// Guarded opt-in replay in the game's own GamePad UI draw context. No manual GPU state or pane writes.
#include <wups.h>
#include <wups/storage.h>
#include <wups/config_api.h>
#include <wups/config/WUPSConfigCategory.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <span>
#include <optional>
#include <string>
#undef DECL_FUNCTION
#include <function_patcher/function_patching.h>
#include <coreinit/memorymap.h>
#include <coreinit/cache.h>
#include <gx2/mem.h>
#include <malloc.h>
#include <coreinit/dynload.h>
#include <coreinit/title.h>
#include <coreinit/thread.h>
#include <coreinit/event.h>
#include <coreinit/time.h>
#include <coreinit/filesystem.h>
#include <gx2/surface.h>
#include <gx2/clear.h>
#include <gx2r/surface.h>
#include <gx2/texture.h>
#include <gx2/swap.h>
#include <gx2/draw.h>
#include <gx2/displaylist.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/context.h>
#include <vpad/input.h>
#include <notifications/notifications.h>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <new>
#include <cmath>
#include <algorithm>

WUPS_PLUGIN_NAME("Sheikah Slate U");
WUPS_USE_STORAGE("super64_sheikah_slate_u");
WUPS_PLUGIN_DESCRIPTION("Live GamePad map, touchscreen inventory, fast travel and Pro HUD");
WUPS_PLUGIN_VERSION("0.1.84");
WUPS_PLUGIN_AUTHOR("Super64");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_WUT_DEVOPTAB();

namespace native {
enum State : unsigned { idle, recording, ready, saving, stopping };
static std::atomic<unsigned> state{idle}, message{0}, drops{0};
static std::atomic<bool> enabled{false}, liveRoute{false};
static std::atomic<bool> configuredSlate{false},slateWanted{false},configMenuOpen{false},preGameMirror{false},activationNotice{false},launchNoticeShown{false};
static bool pendingSlate=false;
// A config round trip may return to the title screen rather than a live map.
static std::atomic<bool> configInputResume{false},stockInputUntilSlate{false};
static std::atomic<bool> configuredSlatePro{false};
static bool pendingSlatePro=false;
enum SlateBreathing : uint32_t { BreathingOff=0, BreathingSoft, BreathingReduced, BreathingOriginal };
static std::atomic<uint32_t> configuredBreathing{BreathingOff};
static uint32_t pendingBreathing=BreathingOff;
// Preference I/O is never performed on the Aroma config-menu close callback.
static std::atomic<bool> preferencesDirty{false},preferencesStop{false};
static bool preferencesWorkerRunning=false;
alignas(64) static OSThread preferencesThread;
alignas(64) static uint8_t preferencesStack[0x8000];
static OSEvent preferencesEvent;
static uintptr_t slateProHudRoot=0,slateProHudPanes[5]{};
static std::atomic<unsigned> slateProHudHidden{0},slateProMapHidden{0};
static uintptr_t autoVisibleScreen=0;
static uint32_t autoVisibleTick=0;
static std::atomic<unsigned> autoVisibleStarts{0};
static bool proQueryTried=false;
static std::atomic<bool> proQueryActive{false};
static std::atomic<unsigned> proQueryHits{0},proQueryOverrides{0};
static constexpr uintptr_t proQuerySite=0x02EA3F34u,proQueryCall=0x02F60244u;
static std::atomic<uintptr_t> autoProbeCaller{0};
static std::atomic<uint32_t> autoMapTick{0},autoCheckTick{0},preGameHoldTick{0},placeholderTick{0};
static bool diagTried=false,diagReady=false,targetTried=false,targetReady=false,geoHooksTried=false;
static unsigned geoHooksMask=0;
static std::atomic_flag lock=ATOMIC_FLAG_INIT;
static bool session=false, notifyReady=false;
static std::atomic<uint32_t> latched{0};
// Zoom is entirely event-driven. No polling, draw hook, or new startup allocation.
static std::atomic_flag zoomGate=ATOMIC_FLAG_INIT;
static std::atomic<uintptr_t> zoomManager{0};
static std::atomic<int> zoomExpected{-1};
static std::atomic<uint32_t> nativeZoomRefreshTick{0};
static void installTerrainFileHooks();
static bool installTerrainQualityHook();
static bool terrainQualityTried=false;
static std::atomic<unsigned> terrainQualityHook{0},terrainQualityPromoted{0};
static std::atomic<unsigned> terrainQualityCalls[4]{},terrainQualityUpgrades[3]{};
static std::atomic<int> terrainFileIntent{-1};
static std::atomic<unsigned> terrainFileHooks{0};
static bool terrainFileHooksTried=false;
// Opening the actual world map is independent of the native minimap flag.
// Only a deliberate Minus edge arms a bounded stock zoom input.
static std::atomic<uint32_t> worldZoomRequest{0},worldZoomFrame{0};
static std::atomic<float> worldZoomScale{0.0f};
static uint32_t worldZoomStarted=0,worldZoomProgress=0,worldZoomSeen=0;
static float worldZoomLastScale=0.0f;
static int worldZoomDirection=1;
static bool worldZoomReversed=false;
static void cancelWorldOpenZoom(){
    worldZoomRequest=0;worldZoomFrame=0;
    worldZoomStarted=worldZoomProgress=worldZoomSeen=0;
    worldZoomLastScale=0.0f;worldZoomDirection=1;worldZoomReversed=false;
}
static void armWorldOpenZoom(uint32_t now){
    cancelWorldOpenZoom();worldZoomRequest=now;
}
static constexpr uintptr_t zoomActionSite=0x02136C20u,zoomSetterSite=0x02E17504u;
static constexpr uintptr_t zoomGetterSite=0x0320FADCu,gdtManagerGlobal=0x1046D5B0u,safeStringVtable=0x10263910u;
static constexpr char zoomFlagName[]="App_Map_ForceSetScaleLevelWhenMiniMap";
// While Slate is active, the plugin owns all touchscreen contacts. This
// prevents the stock tap-to-play transition but still permits Slate actions.
static std::atomic_flag touchGate=ATOMIC_FLAG_INIT;
static bool touchDown=false;
static std::atomic<bool> touchDrain{false};
static std::atomic<bool> touchZoomEnabled{false};
static std::atomic<uint32_t> touchMapTick{0},gameplaySourceTick{0};
// Native scene identity: 0 unknown, 1 field, 2 other dungeon, 3-6 beasts, 1000+ shrine ID.
static std::atomic<unsigned> interiorScene{0},interiorNotice{0};
static std::atomic<uint32_t> frozenMapTick{0},frozenScanTick{0},interiorMenuTick{0},retainedMenuButton{0};
static std::atomic<bool> frozenNoticeShown{false},frozenNoticePending{false};
// Transition-only scan handoff: 0 normal, 1 waiting for loading,
// 2 loading mirror, 3 confirmed departure, 4 arrival handoff hold.
// No saved colorbuffer pointers and no gameplay copies.
static std::atomic<bool> loadingMirrorReady{false};
static std::atomic<unsigned> loadingMirrorState{0},loadingArms{0},loadingCopies{0},loadingReturns{0},loadingDepartures{0},loadingHandoffs{0};
static std::atomic<uint32_t> loadingArmTick{0},loadingMirrorTick{0},loadingActiveTick{0},loadingTvMapTick{0},loadingHandoffTick{0};
static std::atomic<bool> loadingSawGap{false};
static std::atomic<bool> menuMirrorReady{false};
static std::atomic<uint32_t> menuFrameTick{0},menuCopyTick{0},inventoryIntentTick{0};
static std::atomic<unsigned> menuTouchKind{0},menuTouchCount{0},menuTouchXY{0};
// Camera screen is a separate native receiver. Open only on a new
// registry allocation following a real rune-use edge; never on selection.
static std::atomic<uint32_t> cameraIntentTick{0};
static std::atomic<uintptr_t> cameraMirrorReceiver{0};
static std::atomic<unsigned> cameraMirrorOpens{0},cameraMirrorCloses{0};
static std::atomic<uintptr_t> cameraLastSlot{0};
static std::atomic<unsigned> cameraSlotRejects{0};
static void stopCameraMirror(){
    cameraIntentTick=0;
    if(cameraMirrorReceiver.exchange(0)){menuCopyTick=0;menuTouchKind=0;++cameraMirrorCloses;}
}

// Explicitly armed only: native HUD sensor animation and existing DRC
// map shader parameters, captured without changing either draw.
static std::atomic_flag sensorProbeGate=ATOMIC_FLAG_INIT;
static bool sensorPixelHookTried=false;
static std::atomic<bool> sensorPixelHookReady{false};
// Runtime state is distinct from the optional diagnostic. Native TV layout
// owns the pane identities; the DRC draw consumes only published amplitude.
static uintptr_t sensorLiveHud=0,sensorLiveInfo=0,sensorLiveRoot=0,sensorLiveAlpha=0,sensorLiveMap=0;
static uintptr_t sensorLiveGauges[3]{},sensorLiveTriedRoots[48]{};
static unsigned sensorLiveTriedCount=0;
static std::atomic<uint32_t> sensorLiveTick{0};
static std::atomic<unsigned> sensorLiveLevel{0};
// Phase from the native gauges, updated only on the existing HUD draw.
static std::atomic<unsigned> sensorPulsePhase{0};
static unsigned sensorGlowLast=0;
static uintptr_t sensorLiveGlow=0;
// Armed rune experiment: one ordered colour preview per L activation.
// Native activation identity will be established using these short captures.
static constexpr unsigned runeProbeEvents=5,runeProbeStages=3,runeProbePanes=384;
static std::atomic_flag runeProbeGate=ATOMIC_FLAG_INIT;
static std::atomic<unsigned> runeProbeEvent{0};
static std::atomic<uint32_t> runeProbeTick{0};
struct RuneProbePane {uintptr_t pane,parent,info;uint32_t attrs,vt;char name[25],parentName[25];};
struct RuneProbeFrame {unsigned count,ms;uintptr_t camera;RuneProbePane panes[runeProbePanes];};
static RuneProbeFrame runeProbeFrames[runeProbeEvents][runeProbeStages]{};
struct RuneIconIdentity {uintptr_t pane,image;uint32_t width,height,format,bytes,hash;};
static RuneIconIdentity runeIconIdentities[runeProbeEvents][4]{};
static unsigned runeIconCount[runeProbeEvents]{};
static std::atomic<uintptr_t> runeIconOwner{0},runeIconPane{0};
static std::atomic<uint32_t> runeActivationTick{0},runeLiveTick{0};
static std::atomic<uintptr_t> runeActivationImage{0};
static std::atomic<unsigned> runeLiveKind{0};
// Bomb lifecycle follows the user's native use/throw/place/detonate
// input, not a fabricated audio callback. Aiming runes use actual HUD draws.
static std::atomic<unsigned> bombPhase{0},squareBombPhase{0}; // idle, held, deployed
static std::atomic<bool> runeSelectionTrusted{false};
static bool isBombRune(unsigned kind){return kind==1||kind==5;}
static std::atomic<unsigned>& bombState(unsigned kind){return kind==5?squareBombPhase:bombPhase;}
static std::atomic<uint32_t> runeAimTick{0},bombBurstTick{0};
static constexpr unsigned bombBurstMs=650,bombBurstHoldMs=100;
static std::atomic<uintptr_t> runeAimPane{0};
static void resetRuneEffect(bool keepDeployed=false){
    runeActivationTick=0;runeLiveTick=0;runeAimTick=0;bombBurstTick=0;runeAimPane=0;
    if(!keepDeployed||bombPhase.load()!=2)bombPhase=0;
    if(!keepDeployed||squareBombPhase.load()!=2)squareBombPhase=0;
    if(!keepDeployed)runeSelectionTrusted=false;
}





static uintptr_t sensorRoot=0,sensorHudRoot=0,sensorHudInfo=0;
static uintptr_t sensorRootsSeen[32]{};
static unsigned sensorRootsCount=0,sensorSearchBudget=0,sensorSearchCalls=0;
struct SensorPane {uintptr_t pane,parent;char name[25];};
static SensorPane sensorPanes[40]{};
static unsigned sensorPaneCount=0,sensorFrameCount=0,sensorUniformCount=0,sensorColorPass=0;
static uint32_t sensorLastTick=0,sensorColorTick=0;
struct SensorFrame {unsigned ms;uint32_t state[40][6];};
static SensorFrame sensorFrames[80]{};
struct SensorUniform {unsigned ms,pass,pixel,offset,requested,count,alpha;uint32_t values[24];};
static SensorUniform sensorUniforms[128]{};

static std::atomic<bool> fullMapCancelOwner{false};
static bool fullMapTouchOwned(){
    const auto retained=retainedMenuButton.load();
    return retained==VPAD_BUTTON_MINUS||(retained==0&&fullMapCancelOwner.load());
}
static std::atomic<unsigned> menuTraceKind{0},menuTraceAttempts{0};
static std::atomic<uint32_t> menuTraceTick{0};
static std::atomic<unsigned> menuMapSamples{0},menuTraceSerial{0},menuTraceDelay{0};
static std::atomic<uintptr_t> menuFocusOwner{0};
static constexpr unsigned menuFocusWords=0x1c4/4;
struct MenuFocusSample {
    unsigned serial,xy,count;uintptr_t screen,info;
    float projection[16];uint32_t words[menuFocusWords];bool valid[menuFocusWords];
    struct Uniform {unsigned offset,count;float values[16];} uniforms[32];
};
static MenuFocusSample menuFocusSamples[3]{};
static unsigned menuFocusCount=0;

static std::atomic<bool> menuAimActive{false},menuSnapCollect{false};
static std::atomic_flag menuAimGate=ATOMIC_FLAG_INIT;
// One continuous native stick command; shared by touch pan and automatic terrain alignment.
struct CursorGlide {
    uint32_t frame=0,drive=0,progress=0,settle=0,reverse=0,passTick=0;
    uintptr_t marker=0;
    float x=0,y=0,vx=0,vy=0,outX=0,outY=0,best=10000.0f,floor=0.32f;
    bool velocity=false,started=false;
};
struct MenuAim {
    CursorGlide glide;
    uintptr_t glideMarker=0;
    unsigned xy; uint32_t start,frame,progress;
    uintptr_t map,terrain;
    float localX,localY,scale,dx,dy,best;
    bool released,snapped;
    unsigned snapFrame;
    uintptr_t snapCut;
    float snapDistance,snapX,snapY;
    uint32_t brakeTick,driveTick;
    unsigned corrections;
    float vx,vy,driveX,driveY;
    bool velocityValid;
};
static MenuAim menuAim{};
static std::atomic<uint32_t> menuAimDrive{0},menuAimDriveTick{0};
static std::atomic<bool> inventoryNavActive{false},inventoryNavCollect{false};
static std::atomic_flag inventoryNavGate=ATOMIC_FLAG_INIT;
static std::atomic<uintptr_t> inventoryNavOwner{0};
static std::atomic<unsigned> inventoryNavRelease{0};
static std::atomic<uintptr_t> inventoryLiveRoot{0};
static std::atomic<uint32_t> inventoryLiveTick{0};
static std::atomic<unsigned> equipAutoPhase{0},equipDiagCode{0};
static std::atomic<unsigned> equipDiagCount[38]{};
static void equipDiag(unsigned code){
    if(code<38&&equipDiagCode.exchange(code)!=code)++equipDiagCount[code];
}
static std::atomic<uint32_t> equipAutoStart{0},equipAutoPulse{0},equipAutoReady{0},equipAutoLabelTick{0},equipAutoFocusTick{0},equipAutoItemTick{0},equipAutoTextCheck{0},equipAutoGridTick{0};
static std::atomic<uintptr_t> equipAutoItem{0},equipAutoPopupInfo{0};
static std::atomic<uintptr_t> equipAutoCursorInfo{0},equipVisualOwner{0},equipVisualFadeInfo{0};
static std::atomic<uint32_t> equipVisualFadeTick{0};
static std::atomic<int32_t> equipAutoLabelX{0},equipAutoLabelY{0};
static std::atomic<uint32_t> equipPopupRowTick[4]{},equipPopupHitTick{0},equipPopupSeenTick{0};
static std::atomic<uint32_t> equipPopupDisabledTick{0};
// Native button numbering is bottom-to-top. Track all actually drawn
// hit boxes and enabled rows, then verify the standalone focus geometry.
static std::atomic<uint32_t> equipRowHit[4]{},equipRowEnabled[4]{},equipRowDisabled[4]{};
static std::atomic<int32_t> equipRowX[4]{},equipRowY[4]{},equipFocusX{0},equipFocusY{0};

static constexpr unsigned equipVisualFadeMs=450;
static void resetEquipAuto(bool preserveVisualFade=false){
    equipAutoPhase=0;equipAutoReady=0;equipAutoItem=0;equipAutoItemTick=0;
    equipAutoCursorInfo=0;
    if(!preserveVisualFade){equipVisualFadeTick=0;equipVisualFadeInfo=0;}
    for(unsigned i=0;i<4;++i){equipRowHit[i]=0;equipRowEnabled[i]=0;equipRowDisabled[i]=0;}

    equipAutoPopupInfo=0;equipPopupHitTick=0;equipPopupSeenTick=0;equipPopupDisabledTick=0;for(auto& t:equipPopupRowTick)t=0;equipAutoGridTick=0;equipAutoLabelTick=0;equipAutoFocusTick=0;equipAutoTextCheck=0;
}
struct InventoryNav {
    struct Cell {float x,y;};
    Cell cells[64];unsigned count,xy,steps,button;
    uint32_t start,frame,command;
    float targetX,targetY,currentX,currentY,priorDistance;
    bool ready,released;
};
static InventoryNav inventoryNav{};
static unsigned inventoryCornerMask=0;
static float inventoryCornerX[4]{},inventoryCornerY[4]{};

static std::atomic_flag menuTraceGate=ATOMIC_FLAG_INIT;
struct MenuTraceRow {
    uintptr_t pane,parent,info;unsigned caller,kind,xy,serial;char name[25],parentName[25];
    float model[12],size[2];
};
static MenuTraceRow menuTraceRows[2][128]{};
static unsigned menuTraceCount[2]{};
static std::atomic<uintptr_t> inventoryReceiver{0},inventoryRegistry{0},inventoryBefore32{0},inventoryBefore33{0};
// Read-only, manually armed inventory action evidence. No input injection.
static constexpr unsigned equipPressMax=6,equipPaneMax=192,equipRegistryMax=96,equipWords=512;
struct EquipSnapshot {
    unsigned ms,count;uintptr_t manager,receiver;
    struct Slot {uintptr_t ptr;uint32_t type0,type1;} slots[equipRegistryMax];
    struct Receiver {uintptr_t ptr;uint32_t words[equipWords];bool valid[equipWords];} receivers[2];
    uintptr_t pouch;unsigned pouchCount,walked,refCount;
    struct Item {uintptr_t ptr;unsigned index,type,value,equipped;char name[64];} items[160];
    struct Ref {unsigned offset,index,slot;} refs[160];
};
struct EquipPane {
    uintptr_t pane,info,root,parent;unsigned caller;char name[25],parentName[25],rootName[25];
    float model[12],size[2];
};
struct EquipPress {
    uint32_t tick;unsigned xy,attempts,paneCount,snapshotCount,menuKind;uintptr_t edgeReceiver;
    EquipSnapshot snapshots[2];
    EquipPane panes[equipPaneMax];
};
static EquipPress equipPresses[equipPressMax]{};
static std::atomic<unsigned> equipTraceActive{0};
static std::atomic_flag equipTraceGate=ATOMIC_FLAG_INIT;
static unsigned equipPressCount=0;
struct EquipFocusRow {uint32_t tick;unsigned xy,type,flag;uintptr_t receiver,item;char name[64];};
static EquipFocusRow equipFocusRows[12]{};
static unsigned equipFocusCount=0;
static std::atomic<bool> equipTraceSession{false};
// Explicit diagnostic only: sample the popup and native focus receiver
// after opening, DOWN and UP. Compare actual selection state, not textures.
static constexpr unsigned popupProbeMax=8,popupProbeWords=0x1fb8/4,cursorProbeWords=0x460/4;
struct PopupSelectionSnapshot {
    unsigned key,ms,phase,mask;uintptr_t popup,cursor;
    float hitX,hitY,cornersX[4],cornersY[4];
    uint32_t rowAge[4],focusAge,words[popupProbeWords],cursorWords[cursorProbeWords];
    bool valid[popupProbeWords],cursorValid[cursorProbeWords];
};
static PopupSelectionSnapshot popupSelectionProbe[popupProbeMax]{};
static std::atomic_flag popupSelectionGate=ATOMIC_FLAG_INIT;
static std::atomic<uint32_t> popupSelectionTick{0};
static std::atomic<unsigned> popupSelectionKey{0};
static unsigned popupSelectionCount=0;

static std::atomic<unsigned> inventoryMiss{0};
static std::atomic<uint32_t> inventoryType32{0},inventoryType33{0};
static constexpr unsigned buttonLeft=14,buttonRight=92;
static constexpr unsigned upperTop=156,upperBottom=228,lowerTop=242,lowerBottom=314;
// Three tiny strokes, using the known native quad. No generated texture, pixel allocation or upload.
// One manually requested native capture, from the existing TV layout owner.
static std::atomic<unsigned> resolutionState{0},resolutionMessage{0};
static std::atomic<uint32_t> resolutionDeadline{0};
static uint32_t resolutionDrain=0;
static unsigned resolutionHooks=0;
static bool resolutionHooksTried=false;
struct ResolutionRow {
    unsigned kind,phase,caller,ptr,w,h,image,words,stackCount;
    uint32_t data[128],stack[8];
};
struct ResolutionTrace {
    uintptr_t source,owner;
    unsigned count,dropped,lists,terrainTextures,targetSeen,sourceSeen,bound;
    GX2ColorBuffer color;
    GX2Texture texture;
    ResolutionRow rows[48];
};
static ResolutionTrace resolutionTrace{};
// Separate GPU allocation. The original game's 192x192 storage never grows.
struct HDSize { unsigned width,height; };
// One fixed native target for every manual and automatic zoom level.
static constexpr HDSize hdSizes[]={{854,480}};
static constexpr unsigned hdTierCount=sizeof(hdSizes)/sizeof(hdSizes[0]);
static bool hdSupportedSize(unsigned width,unsigned height) {
    for(const auto& size:hdSizes)if(width==size.width&&height==size.height)return true;
    return false;
}
static std::atomic<bool> hdRequested{false},hdFrameValid{false};
static std::atomic<uintptr_t> hdReadySource{0};
static std::atomic<unsigned> hdMessage{0};
struct alignas(64) HDTarget {
    GX2Surface allocation{};
    alignas(64) GX2ColorBuffer color{};
    alignas(64) GX2Texture texture{};
    bool allocated=false,failed=false;
};
// Each tier stays allocated until quiescent title teardown, avoiding reuse/free of
// any texture still referenced by queued native rendering or the retained shrine map.
static HDTarget hdTargets[hdTierCount]{};
static unsigned hdFrameTier=0; // native render owner only
static std::atomic<unsigned> hdCompletedTier{0};
static bool hdBound=false,hdVP=false,hdSC=false,hdFault=false;
static uintptr_t hdFrameSource=0,hdPendingSource=0;
static constexpr unsigned hdCacheColor=unsigned(GX2_INVALIDATE_MODE_COLOR_BUFFER),hdCacheTexture=unsigned(GX2_INVALIDATE_MODE_TEXTURE);
static constexpr unsigned hdCacheBoth=hdCacheColor|hdCacheTexture;
static unsigned hdCacheMask=0;
static std::atomic<unsigned> hdCachePrevious{0};
static std::atomic<unsigned> hdCacheNotice{0};
static void hdBeginFrame();
static void hdEndFrame();
static void startResolutionFrame();
static void finishResolutionFrame();
static std::atomic<bool> visualControls{false};
static std::atomic<unsigned> controlsDrawn{0};
static bool controlDrawHookTried=false;
// Latte SQ_TEX_RESOURCE_WORD4 selectors X,Y,Z,W at 16,19,22,25.
// The hardware capture identified RGB with constant-one alpha (5).
static constexpr uint32_t selectorMask=0x0FFF0000u;
static constexpr uint32_t mapSelectors=(0u<<16)|(1u<<19)|(2u<<22)|(5u<<25);
static constexpr uint32_t whiteSelectors=(5u<<16)|(5u<<19)|(5u<<22)|(5u<<25);
// Hardware v0.0.69: level 0 is widest, level 3 closest.
static constexpr int zoomInDirection=1,zoomOutDirection=-1;
static bool patcherReady=false;
static PatchedFunctionHandle handles[40]{};
static unsigned hookCount=0, titleID=0;

static constexpr uintptr_t switchSite=0x02F60204, creationSite=0x03A3EDC4;
static constexpr uintptr_t layoutSite=0x0304A898, paneDrawSite=0x03C4AB08;
static constexpr uintptr_t screenMgrGlobal=0x1047E650, mapMgrGlobal=0x104698F8;
static constexpr uint32_t switchExpected=0x2C030000, creationExpected=0x817E000C;
static constexpr unsigned screenIndex=42, maxRows=24;
struct Surface { unsigned w,h; uintptr_t image; };
struct Pane { uintptr_t ptr; unsigned nameOK,attrs,xBits,scaleBits; };
struct UI {
    uintptr_t manager, screen, mapManager, rootEA, mapRootEA;
    unsigned count, mapMode, modeOK, rawMapMode, proFlags, proGameplay;
    Pane icon, map;
};
struct Row {
    unsigned ms, tv, drc, candidates, padTargets, tvTargets, otherTargets;
    unsigned layoutCalls,layoutHUD,layoutPad,layoutWide,layoutUnknown;
    unsigned scopedCandidates,hudCandidates,padCandidates,wideCandidates;
    unsigned mapDraws,iconDraws,drcPaneSamples;
    Surface target, candidate, tvSurface, drcSurface;
    UI ui;
};
static Row rows[maxRows]{}, current{};
static Surface lastTarget{};
// Persistent move, not duplicate: the TV thread owns this state for one native pass.
struct MarkerCache {uintptr_t map,placeholder,cut,root,child,info;};
// Experimental: secondary native navigation roots discovered in real map draws.
// No inactive pane is made visible and no game-data record is manufactured.
static constexpr unsigned navigationRootLimit=12;
struct NavigationRoot {uintptr_t pane,info;};
struct NavigationCache {
    uintptr_t map,cut;
    unsigned sequence,count;
    NavigationRoot roots[navigationRootLimit];
};
static NavigationCache navigationCache{};
static bool navigationMoveFault=false;
// Temporary, opt-in diagnostic. Only two settled frames are sampled; no SD I/O.
enum StampProbePhase : unsigned { StampIdle,StampWaitFull,StampWaitLive,StampWaitOverlay,StampComplete };
static std::atomic<unsigned> stampProbePhase{StampIdle};
static bool pendingStampProbe=false;
// One opt-in stock A observation; never sends input or writes game state.
static bool pendingMapEditProbe=false;
// 0 idle, 2 await finger release, 3 queued, 4 requested, 5 finished.
static std::atomic<unsigned> liveSelectorPhase{0},liveSelectorEpoch{0},liveSelectorTick{0},liveSelectorResult{0};
static std::atomic<bool> liveSelectorPinRoute{false};
static std::atomic<unsigned> liveSelectorBefore{0},liveSelectorAfter{0},liveSelectorVisible{0},liveSelectorStateID{0};
static std::atomic<uintptr_t> liveSelectorScreen{0};
static std::atomic<bool> selectorOverlayArmed{false},selectorOverlaySeen{false};
static std::atomic<uint32_t> selectorOverlayReadyTick{0};
static std::atomic<unsigned> selectorOverlayTV{0},selectorOverlayPad{0},selectorOverlayGuard{0};
struct SelectorOverlayTicket {
    uintptr_t screen=0,root=0,info=0,owner=0,focus=0,focusInfo=0,focusOwner=0;
    uint32_t tick=0,focusTick=0;unsigned epoch=0;
};
static SelectorOverlayTicket selectorOverlayTicket{};
static std::atomic_flag selectorOverlayGate=ATOMIC_FLAG_INIT;
static std::atomic<unsigned> mapEditProbePhase{0}; // idle, wait map, baseline, after A, complete
static std::atomic_flag mapEditProbeGate=ATOMIC_FLAG_INIT;
struct MapEditProbeRow {uintptr_t pane,info;unsigned caller,slot;int delta;char name[25];};
struct MapEditProbeState {
    uintptr_t receiver,wrapper,record;
    uint32_t gate,type,action;
    unsigned count;
    MapEditProbeRow rows[48];
};
static MapEditProbeState mapEditProbe[2]{};
static uint32_t mapEditProbeTick=0;
static uintptr_t mapEditProbeRegistry=0,mapEditProbeScreen=0;
static std::atomic<bool> mapEditHookActive{false};
static bool mapEditHookTried=false;
static unsigned mapEditActionCalls=0,mapEditActionCaller=0,mapEditActionGateBefore=0,mapEditActionGateAfter=0;
static uintptr_t mapEditActionSelf=0,mapEditActionWrapper=0;
static unsigned mapEditActionType=0,mapEditActionClass=0;
static float mapEditActionWorld[3]{};
static bool mapEditActionWorldOK=false;
static uint32_t mapEditOpenEntry[4]{},mapEditOpenContext[8]{};
static unsigned mapEditOpenFlags=0,mapEditOpenReason=0;
// Bounded read-only snapshots of already-observed object extents.
static constexpr unsigned editReceiverWords=0x2b4/4,editScreenWords=0x674/4,editHeadWords=0x200/4;
static constexpr unsigned editStateWords=editReceiverWords+editScreenWords+editHeadWords;
struct EditStateSample {uintptr_t receiver,screen;uint32_t words[editStateWords];bool valid[editStateWords];};
static EditStateSample editStateSamples[3]{};
static unsigned editStateStage=0;
struct EditSelectorChain {unsigned count;uintptr_t pane[10],info;char name[10][25];};
static EditSelectorChain editSelectorChain{};
struct EditCodeCandidate {uint32_t pc,entry,words[4];unsigned kind;};
static constexpr unsigned editCodeMax=12;
static EditCodeCandidate editCodeCandidates[editCodeMax]{};
static unsigned editCodeCount=0,editCodeTotal=0;
static uint32_t editNativeState[2]{},editStateObjectWords[2][12]{};
static unsigned editStateObjectMask[2]{};
static unsigned editCodeScanned=0;
struct StampDrawDetail {
    char leaf[25],parent[25];
    unsigned alpha,textureBinds,texW,texH,draws,lists,modelSeen,projectionSeen,pixelSeen;
    unsigned hd,drawW,drawH;
    float x,y,projX,projY,pixelAlpha;
};
static constexpr unsigned stampDetailLimit=16;
static constexpr unsigned markerCensusLimit=40;
struct MarkerCensusRow {char name[25];unsigned groups,pictures,moved;};
static MarkerCensusRow markerCensusWorking[markerCensusLimit]{};
// Working storage is touched only during the two sampled frames.
static StampDrawDetail stampWorkingDetails[stampDetailLimit]{};
struct StampProbeResult {
    std::atomic<unsigned> groups{0},leaves{0},visible{0},calls{0},relocated{0},limited{0};
    // Published only when the associated sample advances its atomic phase.
    unsigned detailCount=0,censusCount=0,censusOverflow=0;
    StampDrawDetail details[stampDetailLimit]{};
    MarkerCensusRow census[markerCensusLimit]{};
};
static StampProbeResult stampProbeResults[2];
struct StampOverlayResult {
    unsigned calls,detailCount,looseDraws,looseLists,looseCaller;
    StampDrawDetail details[stampDetailLimit];
};
static StampOverlayResult stampDrcWorking{},stampDrcResult{};
static unsigned stampProbeStablePhase=StampIdle;
static uint32_t stampProbeStableSince=0;
struct MarkerGpuState {float viewport[6];uint32_t scissor[4];unsigned vpSeen,scSeen,contextChanges;uintptr_t context;};
struct IconPickVisit {
    uintptr_t pane,group;
    bool candidate,bound,modelOK,pin,secondary,drawn,modelWitness;
    float model[12];
};
// Native icon panes are reused between markers. Capture their identity
// at the winning actual draw, not after the whole layout has completed.
struct ShrineTouchEvidence {
    uintptr_t pane,owner,hintRecord,hintWrapper,privateWrapper,privateRecord,parent;
    uint32_t x,y;
    unsigned valid,reason,ownerMatches,xyMatches;
};
struct IconPickFrame {
    bool active;
    float x,y,bestDist;
    uintptr_t group,bestPane,bestGroup,playerPane,playerGroup;
    char bestName[25];
    bool calibrate,playerSeen,cancelOnly,bestSecondary;
    unsigned selectionEpoch,bestPriority;
    float bestX,bestY,playerX,playerY,playerDist;
    IconPickVisit* visit;
    ShrineTouchEvidence shrineTouch;
};
// The measured gameplay map bounds are 740:460. Match that world-window
// aspect to the actual DRC panel as a conservative widescreen trial.
// Hardware feedback: the previous ratio still looks slightly wide.
// Apply a further 4% horizontal correction shared by terrain, markers,
// edge projection, stamp viewport and inverse touchscreen coordinates.
static constexpr float slateAspectX=(740.0f/460.0f)/(854.0f/480.0f)*0.96f;
struct MarkerFrame {
    uintptr_t current,map,placeholder,cut0,cut1,rootSeen,childSeen,info,sourceImage,movedRoot;
    Surface target;
    uintptr_t proTvImage,proMapRoot;bool proMapScope;
    MarkerGpuState gpu;
    unsigned sequence;uintptr_t geoFocus;bool terrainBG,terrainTile;
    float rebase[3];unsigned corrected,alreadyLocal,rejected;
    bool eligible,sawPlaceholder,relocating,moved,suppressed,targetChanged;
    bool terrainScope,aspectProjection,secondaryPick;
    IconPickFrame pick;
    unsigned navigationSeenCount,navigationMovedCount,navigationSuppressed;
    unsigned stampSample,stampDrawCalls,stampRelocatedCalls;
    uintptr_t stampCut;
    unsigned stampDetailCount,stampDetailIndex,stampCensusCount,stampCensusOverflow;
    NavigationRoot navigationSeen[navigationRootLimit],navigationMoved[navigationRootLimit];
};
static MarkerCache markerCache{};
static MarkerFrame markerFrame{};
// Fixed, hardware-observed AppMap ancestry. Resolve once per map identity.
struct SlateProMapRootCache {uintptr_t map,icon,root;};
static SlateProMapRootCache slateProMapRootCache{};
static std::atomic<uintptr_t> markerOwner{0};
static std::atomic<bool> markerTrial{false},markerDone{false};
static std::atomic<unsigned> markerMoved{0},markerSkipped{0},markerGuard{0},markerTargetMiss{0},markerBinds{0},markerFaults{0};
static std::atomic<unsigned> markerCorrected{0},markerLocal{0},markerReject{0};
static uintptr_t markerCutCaller=0;
static unsigned markerFrameIndex=0;
// Selection requests are one-shot, built from a calibrated contact on the live GamePad.
static std::atomic<uint32_t> iconTouchRequest{0},iconTouchTick{0},iconPulseUntil{0};
static std::atomic<uintptr_t> iconPulsePane{0};
static std::atomic<bool> iconTouchFlipY{false},iconPickListening{false},iconResultReady{false};
static std::atomic_flag iconResultLock=ATOMIC_FLAG_INIT;
struct IconResult { unsigned status,epoch,shrineValid,shrineId,travelCandidate; char name[25],nativeLabel[64]; };
static IconResult iconResult{}; // protected by iconResultLock
// v76: bounded, explicit action calibration. No game function calls or game writes.
struct ActionSample {
    unsigned status,frame,mode,boundsOK,playerOK,pinOK,playerSeen,flipY;
    uintptr_t mapManager,selectedPane,selectedGroup,playerManager,pinRecord;
    char name[25];
    float touchX,touchY,iconX,iconY,playerX,playerY;
    float bounds[4],playerWorld[3],pinWorld[3];
};
static constexpr unsigned actionSampleMax=24;
static ActionSample actionSamples[actionSampleMax]{};
static unsigned actionSampleCount=0;
static std::atomic<unsigned> actionProbeState{0},actionProbeMessage{0}; // idle, recording, ready, writing
static std::atomic_flag actionProbeGate=ATOMIC_FLAG_INIT;
// New touches, Slate toggle and Y-axis recalibration invalidate older targets.
// Exact identity observed in v90: pane+0xb4 == shrine+4 and pane XY
// words match the same shrine record. This is identity, NOT eligibility.
struct MarkerLabelEvidence {
    unsigned source,recordMask,paramMask,count;
    uintptr_t params;
    uint32_t record[22],param[8];
    struct Key { unsigned offset,area; char text[64]; } keys[8];
    char group[25],leaf[25];
};
struct ShrineIdentity {
    unsigned valid,id,index,flags;
    uintptr_t record,owner,vtable;
    float world[3];
    char map[32],spawn[32],nativeLabel[64];
    unsigned markerValid,travelCandidate,recordType,actionClass;
    char rawKey[64];
    MarkerLabelEvidence labelEvidence;
};
struct ActionTarget {
    unsigned epoch,tick,valid;
    bool pinRoute,closestZoom;
    uintptr_t mapManager,mapPane,playerManager,markerPane,playerPane;
    float world[3];
    char name[25];
    ShrineIdentity shrine;
    ShrineTouchEvidence shrineTouch;
};
static ActionTarget actionTarget{}; // actionProbeGate
static std::atomic<unsigned> actionSelectionEpoch{1};
// Snapshot whether each new touch started with a travel selection active.
static std::atomic<unsigned> travelSelectionEpoch{0},cancelTerrainEpoch{0};
static std::atomic<bool> directHookActive{false};
static bool directHookTried=false;
static std::atomic<unsigned> directRequestEpoch{0},directRequestTick{0},directMessage{0};
static std::atomic<unsigned> directCallbackCount{0},directCallbackCaller{0};
static std::atomic<unsigned> busyCancelPhase{0},busyCancelEpoch{0},busyCancelTick{0},busyRecoveredEpoch{0};
static std::atomic<uintptr_t> busyCancelScreen{0},busyCancelReceiver{0},busyCancelDialog{0};
struct DirectTrace {
    unsigned reason,id,epoch,thread,screen,receiver,wrapper,record,oldSelection,gateBefore,gateAfter,gateFinal,stateBefore,stateAfter,shrine;
    char label[64];
};
static DirectTrace directTrace{}; // travelTraceGate
// Selecting a verified shrine prepares the native dialog; only real game
// input may confirm or cancel. Never synthesize A on this path.
struct PromptTicket {
    unsigned epoch,id;uintptr_t screen,receiver,wrapper,record;
    unsigned shrine;char label[64];
};
static PromptTicket promptTicket{};
static std::atomic_flag promptGate=ATOMIC_FLAG_INIT;
static std::atomic<unsigned> promptState{0},promptId{0},prepareEpoch{0},promptEpoch{0},promptCancelTick{0},promptFadeTick{0};
static std::atomic<unsigned> touchCancelEpoch{0},touchCancelTick{0};
static std::atomic<uint32_t> reselectTouch{0},reselectTick{0},reselectEpoch{0},promptClosedTick{0};
static std::atomic<bool> touchCancelRelease{false};
static std::atomic<uintptr_t> promptDialog{0},promptRegistry{0},promptMapScreen{0},promptCursorScreen{0};
static std::atomic<unsigned> promptDrawSkipped{0},promptCaptureSkipped{0},promptCursorSkipped{0},promptDrawAttempts{0};
struct PromptDrawRow {unsigned caller,pass,w,h;uintptr_t user,dialog,first;};
static PromptDrawRow promptDrawRows[16]{};
static unsigned promptDrawCount=0; // promptGate
struct PromptPaneRow {uintptr_t pane,parent,owner,info;unsigned caller;char name[25];};
static PromptPaneRow promptPaneRows[32]{};
static unsigned promptPaneCount=0; // promptGate
static std::atomic<unsigned> promptPaneAttempts{0};
struct PromptFocusRow {uintptr_t pane,parent,root,info;unsigned caller;char name[25];};
static PromptFocusRow promptFocusRows[32]{};
static unsigned promptFocusCount=0; // promptGate
static std::atomic<unsigned> promptFocusAttempts{0};
static constexpr uintptr_t directUpdateSite=0x02f684d4u,directConfirmSite=0x02ee505cu;
static std::atomic_flag openMapGate=ATOMIC_FLAG_INIT;
static std::atomic<bool> stockMapRelease{false};
// A separate, single-use ticket from the verified, settled cursor alignment.
// It cannot issue an action until the user has released TV+R and then
// deliberately presses TV+A. No synthetic confirmation or travel call.
static std::atomic<unsigned> stockActionState{0}; // 0 idle, 1 await release, 2 armed
static std::atomic<bool> stockActionDrain{false},stockActionRelease{false};
static uint32_t stockActionTick=0,stockActionEpoch=0; // openMapGate
static uint32_t lastOpenMapTick=0;
// Centering uses only the normal paused map's analog input, never a UI
// event action or game/save write. Render observation is active only while
// a selected target is pending; all steering state belongs to openMapGate.
// Current WUT documents VPAD_BUTTON_REPEAT as bit 31; older CI headers omit the name.
static constexpr uint32_t stockRepeatMask=0x80000000u;
static std::atomic<unsigned> stockPanState{0}; // 0 idle, 1 wait/release, 2 ready, 3 steering
static std::atomic<uint32_t> stockPanFrameTick{0};
static ActionTarget stockPanTarget{};
static uint32_t stockPanRequestTick=0,stockPanModeTick=0,stockPanHoldTick=0,stockPanPulseTick=0,stockPanNeutralTick=0;
static unsigned stockPanPulseMs=0,stockPanPulseCount=0,stockPanMisses=0,stockPanNoMotion=0,stockPanLastPulseMs=0;
static float stockPanCheckError=0,stockPanStickX=0,stockPanStickY=0;
static float stockPanPrevDx=0,stockPanPrevDy=0,stockPanSettleDx=0,stockPanSettleDy=0,stockPanGain=0;
// v84 continuous approach; the v83 pulse controller remains the bounded
// fine-alignment fallback. All of these are owned by openMapGate.
static unsigned stockSmoothPhase=0; // 0 start, 1 continuous, 2 brake/settle, 3 pulse fallback
static uint32_t stockSmoothStart=0,stockSmoothSample=0,stockSmoothProgress=0,stockSmoothBrake=0;
static float stockSmoothDx=0,stockSmoothDy=0,stockSmoothVx=0,stockSmoothVy=0;
static float stockSmoothBest=0,stockSmoothInitial=0,stockSmoothStrength=0;
static bool stockSmoothVelocity=false;
static CursorGlide stockGlide{};
struct StockAim {
    uintptr_t cut,cursor,anchor;
    unsigned valid,source; // 1 actual native marker; 2 calibrated terrain projection
    float cursorXY[2],targetXY[2],playerResidual,terrainScale;
    bool playerAnchorValid;
    float playerCursorDistance;
};
// Auto-opening routes publish one coherent native geometry sample after
// the layout draw, rather than sampling mutable panes on each VPAD poll.
struct AutoStockFrame {
    uint32_t tick=0,epoch=0;uintptr_t screen=0,terrain=0,cursor=0,marker=0;
    float scaleX=0,scaleY=0;StockAim aim{};
};
static AutoStockFrame autoStockFrame{}; // openMapGate
// Only automatic live-map routes use this controller. Full-map touch keeps CursorGlide.
struct AutoRouteDrive {
    uint32_t frame=0,drive=0,progress=0,quiet=0,escape=0,escapeLast=0,missing=0;
    uint32_t flipX=0,flipY=0,courseTick=0,detourTick=0,buildingPassTick=0,buildingPassLast=0;
    uintptr_t buildingPassMarker=0;
    float buildingPassX=0,buildingPassY=0;
    uint32_t playerPassTick=0,playerPassLast=0;
    unsigned playerPassAttempts=0,playerPassFreeFrames=0;
    float playerPassX=0,playerPassY=0;
    float terrainOffsetX=0,terrainOffsetY=0;
    uint32_t entryFrame=0,entryStable=0;
    unsigned entrySamples=0;
    float entryX=0,entryY=0,entryCursorX=0,entryCursorY=0,entryScale=0;
    uintptr_t entryMarker=0;
    uintptr_t marker=0,verifiedSR=0,verifiedTR=0,verifiedCut=0;
    float best=0,dx=0,dy=0,ux=0,uy=0,outX=0,outY=0,closing=0;
    float verifiedScale=0,courseX=0,courseY=0,detourBest=0;
    unsigned escapes=0,detours=0,zoomPhase=0;
    uint32_t zoomTick=0,zoomProgress=0;
    float zoomOriginal=0,zoomLast=0;
    int zoomOutDirection=-1;
    bool zoomReversed=false,restoreFromAbove=false,started=false;
};
static AutoRouteDrive autoRoute{};
static constexpr unsigned autoRouteLimitMs=45000;
static std::atomic<unsigned> tapScaleSource{0},tapScaleX1000{0},tapScaleY1000{0},tapScaleResidual100{0};
static bool stockPanReleased=false;
static constexpr uintptr_t travelEventSite=0x031fb278u,travelSceneSite=0x0338c5fcu;
static constexpr uintptr_t travelMgrSite=0x031ca008u,travelEntrySite=0x031cf3d4u,travelWarpSite=0x0215c3e8u;
static constexpr uintptr_t travelMgrGlobal=0x1046d3acu,travelPollCaller=0x0383b5e8u;
struct TravelRow {
    unsigned ms,kind,mode,modeOK,caller,linkCaller,thread,request,mask,words[12];
    unsigned args[4],nestedMask,nested[12];
    unsigned tailMask,tail[4],entryPtr,repeat,lastMs;
    char name[64],other[64],third[64];
};
static constexpr unsigned travelTraceMax=224;
static constexpr unsigned travelMaxMs=55000;
static TravelRow travelTrace[travelTraceMax]{};
static unsigned travelTraceCount=0,travelTraceDropped=0,travelPollSuppressed=0,travelRepeatSuppressed=0;
static unsigned travelKindCount[7]{},travelLastKind[7]{};
static uint32_t travelTraceStart=0,travelLastActivity=0,travelNextSample=0,travelReturnTick=0;
static bool travelSawConfirm=false,travelSawScene=false,travelSawStock=false;
// Updated only under travelTraceGate by the gamepad sampling path.
static unsigned travelCachedMode=0,travelCachedModeOK=0;
// Bounded Pro HUD source diagnosis, only during an explicitly armed trace.
struct ProPaneState {uintptr_t ptr;uint32_t attrs;char name[25];};
struct ProHudRow {
    unsigned ms,mode,modeOK,live,scene,targets,pictures,mapDraws,routeSources,routeDraws,rawMode,proFlags,queryHits,queryOverrides,queryActive,slateState,wanted,preMirror,autoStarts,layoutHook,paneHook,swaps,touchReady,screen94,screen98,screen9c;
    uintptr_t screen;ProPaneState path[2][8];
};
static ProHudRow proHudRows[144]{};
static unsigned proHudCount=0;
static uint32_t proHudLast=0;
static std::atomic<unsigned> proHudTargets{0},proHudPictures{0},proHudMapDraws{0};
static unsigned travelSaveReason=0; // 1 manual, 2 returned from native map, 3 timeout, 4 two confirms + quiet, 5 matched warp + scene quiet
static unsigned travelConfirmCount=0;static uint32_t travelConfirmTick=0;
static std::atomic<uint32_t> travelChordDrain{0};
struct TravelGuardReport {
    uintptr_t entry,caller,matchPC;
    uint32_t entryWords[8],entryMask,callerWords[8],callerMask,matchWord;
    unsigned physical,reason,scanned,relativeBranches;
    int patchResult;
};
static TravelGuardReport equipActorGuard{},equipFlagGuard{};
static bool equipActorTried=false,equipActorActive=false,equipFlagTried=false,equipFlagActive=false;
struct EquipNativeEvent {unsigned kind,ms,serial,caller,thread,argc,args[5],stack[8],stackCount;char name[64];};
static EquipNativeEvent equipNativeEvents[48]{};
static unsigned equipNativeCount=0;
static TravelGuardReport travelGuard[9]{}; // event primary/alternate, scene, mgr x2, entry x2, warp x2
static bool travelVerifiedAtArm=false;
static char travelSelectedName[25]{};
static ShrineIdentity travelSelectedShrine{};
static ShrineTouchEvidence travelShrineTouch{};
static constexpr unsigned pendingMax=12,pendingWords=11;
struct PendingState {
    unsigned ms,kind,thread,mask,words[pendingWords];
    uintptr_t manager;
    char map[64],spawn[64];
};
static PendingState pendingStates[pendingMax]{};
static unsigned pendingCount=0;
static constexpr uintptr_t travelStateGlobal=0x1046bdd8u;
static constexpr unsigned pendingOffsets[pendingWords]={0x40800,0x40804,0x40808,0x40810,0x40814,0x40818,0x40c0c,0x40c70,0x40c74,0x40c78,0x40c7c};
static unsigned travelPollThreads[8]{},travelPollThreadCounts[8]{},travelPollThreadModes[8]{},travelPollThreadOverflow=0;

static float travelSelectedWorld[3]{};
static constexpr unsigned travelScreenWords=413; // through verified screen+0x2170
static constexpr unsigned travelMapMgrWords=401,travelScreenHeadWords=128;
struct TravelSnapshot {
    unsigned ms,kind,mode,screen,mapManager,screenVt,mask[(travelScreenWords+31)/32],words[travelScreenWords];
    uint32_t vtableMask,vtableWords[24];
    unsigned managerMask[(travelMapMgrWords+31)/32],managerWords[travelMapMgrWords];
    unsigned headMask[(travelScreenHeadWords+31)/32],headWords[travelScreenHeadWords];
};
static constexpr unsigned travelSnapshotMax=8;
static TravelSnapshot travelSnapshots[travelSnapshotMax]{};
static unsigned travelSnapshotCount=0;
// One matched warp event per capture. Code windows are restricted to
// the loaded executable; stack frames require a validated PPC backchain.
static constexpr unsigned warpPathMax=4,warpCodeBefore=160,warpCodeAfter=24,warpCodeWords=warpCodeBefore+warpCodeAfter;
static constexpr unsigned warpStackWords=96;
struct WarpPathFrame {
    uintptr_t lr,link,sp,nextSp,storedLR,codeBase;
    unsigned codeMask[(warpCodeWords+31)/32],code[warpCodeWords];
    unsigned stackCount,stackMask[(warpStackWords+31)/32],stack[warpStackWords];
};
static WarpPathFrame warpPath[warpPathMax]{};
static unsigned warpPathCount=0,warpPathTrust=0,warpPathMs=0;
static uintptr_t warpHookFrame=0,warpDispatchReq=0,warpDispatchEntry=0;
static unsigned warpNamedArgsValid=0,warpNamedVerified=0,warpNativeThread=0;
static char warpNamedMap[64]{},warpNamedPos[64]{};
static unsigned warpNamedArgWords[4]{};
// These entries/branches are from the v89 trusted native caller trace.
// Read-only verification; no call or code patch is authorized here.
static constexpr uintptr_t namedTravelSite=0x0307d6acu,namedDispatchSite=0x02de0328u;
static constexpr unsigned travelGateCodeWords=64;
struct TravelCodeProbe{uintptr_t link;unsigned mask[2],words[travelGateCodeWords];};
static TravelCodeProbe travelGateCode[6]{};

// Read-only shrine marker pool scan on explicit arm, never per frame.
static constexpr unsigned markerProbeMax=320,markerProbeWords=22,markerPoolSampleMax=16;
struct MarkerProbeRecord {uintptr_t ptr;unsigned id,index,mask,links,words[markerProbeWords];char name[64];};
static MarkerProbeRecord markerProbe[markerProbeMax]{},markerPoolSample[markerPoolSampleMax]{};
static unsigned markerProbeCount=0,markerProbeScanned=0,markerProbeOverflow=0,markerPoolSampleCount=0;
static unsigned markerProbeLayout=0,markerProbeCapacity=0,markerProbePointerMatches=0;
static uintptr_t markerProbeChild=0,markerProbeParent=0,markerProbeOwner=0;

static uintptr_t markerProbeMgr=0,markerProbePane=0,markerProbeArray=0;
static unsigned markerProbePoolCount=0,markerProbeHeaderMask=0,markerProbeHeader[12]{},
    markerProbePaneMask[2]{},markerProbePaneWords[48]{};

static bool travelEventTried=false,travelSceneTried=false,travelEventActive=false,travelSceneActive=false;
static bool travelMgrTried=false,travelEntryTried=false,travelWarpTried=false;
static bool travelMgrActive=false,travelEntryActive=false,travelWarpActive=false;
// v95 confirmed the dynamic producer; v94 getter observers recorded no rows.
static constexpr uintptr_t routeFinalizeSite=0x03055864u,routeDispatchSite=0x03058580u;
static constexpr unsigned routeRowMax=32,routeFrames=4;
struct RouteStateSample {
    uint32_t mask,words[pendingWords];
    char map[64],spawn[64];
};
struct RouteStateRow {
    unsigned ms,kind,thread,caller,manager,frameCount,trust,afterValid,result;
    unsigned frames[routeFrames];
    RouteStateSample before,after;
};
struct RouteToken {unsigned index,epoch,valid;};
static RouteStateRow routeRows[routeRowMax]{};
static unsigned routeCount=0,routeDropped=0,routeEpoch=0,routeCalls[2]{},routeKept[2]{},routeEmpty[2]{};
static bool routeTried[2]{},routeActive[2]{};
static TravelGuardReport routeGuard[2]{};
static constexpr uintptr_t producerSite=0x02edb688u,producerCaller=0x02f6846cu;
static constexpr unsigned producerMax=8,selectionContextMax=5;
struct ProducerObject {
    uintptr_t self,wrapper,record,owner,vt,params;
    unsigned mask,gateWord,type,mode,id,mapPtr,spawnPtr,recordMatch,ownerMatch,vtMatch;
    unsigned selfMask,head[16],wrapperMask,wrapperWords[8],recordMask,recordWords[24];
    char name[64],map[64],spawn[64];
};
struct ProducerRow {
    unsigned ms,thread,caller,afterValid,result;
    uintptr_t managerBefore,managerAfter;
    ProducerObject before;
    RouteStateSample beforeState,afterState;
};
struct SelectionContext {
    unsigned ms,kind,thread,mode,modeOK,count;
    uintptr_t manager,screen,mapManager,array;
    unsigned screenMask,screenWords[8],slots[256];
    uintptr_t receiver;unsigned receiverMask,receiverWords[8];
};
static ProducerRow producerRows[producerMax]{};
static SelectionContext selectionContexts[selectionContextMax]{};
static unsigned producerCount=0,producerDropped=0,producerCalls=0,selectionContextCount=0;
static uintptr_t producerLiveSelf=0;
static unsigned producerLiveThread=0,producerFinalValid=0,producerSuppressed=0;
static ProducerRow producerFinal{};
struct ReceiverLink {unsigned source,offset,value;};
static ReceiverLink receiverLinks[32]{};
static unsigned receiverLinkCount=0,receiverLinksDropped=0;
static uintptr_t receiverScreen=0,receiverMapManager=0,receiverRegistry=0;
static unsigned receiverRegistryCount=0;
static void captureProducerFinal(uintptr_t caller,uintptr_t manager);
static bool producerTried=false,producerActive=false;
static TravelGuardReport producerGuard{};
static std::atomic<unsigned> travelTraceState{0},travelTraceMessage{0}; // idle, armed, queued, writing, saved, retry
static std::atomic_flag travelTraceGate=ATOMIC_FLAG_INIT;
struct PanInput {
    uint32_t hold,trigger,release;
    float lx,ly,rx,ry;
    unsigned touch;
};
struct PanTraceRow {
    uint32_t ms,stageBefore,stageAfter,mode,modeOK,boundsOK,reads,request,caller;
    uintptr_t manager,screen;
    float target[3],bounds[4];
    PanInput raw,rawLast,output,outputLast;
    uint32_t screenWords[6],screenMask;
    StockAim aim;
    unsigned pulse,pulseMs,pulseNeutral,misses,noMotion,actionStage,actionPress,actionRelease,smoothPhase;
    float gain,smoothStrength,smoothVx,smoothVy;
    char targetName[25];
};
static constexpr unsigned panTraceMax=192;
static PanTraceRow panTrace[panTraceMax]{};
static unsigned panTraceCount=0,panTraceRun=0,panTraceLastKind=0,panTraceLastStage=0;
static uint32_t panTraceStart=0,panTraceLast=0;
static float panTraceTarget[3]{};
static std::atomic<unsigned> panTraceState{0},panTraceMessage{0}; // idle, collecting, ready, writing
static std::atomic_flag panTraceGate=ATOMIC_FLAG_INIT;
static PanInput panInput(const VPADStatus& p) {
    return {p.hold,p.trigger,p.release,p.leftStick.x,p.leftStick.y,p.rightStick.x,p.rightStick.y,
        unsigned(p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched)};
}
static void clearSelectionNotice();
static void publishIconResult(unsigned status,const char* name=nullptr,unsigned epoch=0,const ShrineIdentity* exact=nullptr) {
    if(iconResultLock.test_and_set())return;
    iconResult={};iconResult.status=status;iconResult.epoch=epoch?epoch:actionSelectionEpoch.load();
    if(name)strncpy(iconResult.name,name,sizeof iconResult.name-1);
    if(exact&&exact->valid){iconResult.shrineValid=1;iconResult.shrineId=exact->id;}
    if(exact&&exact->markerValid){iconResult.travelCandidate=exact->travelCandidate;strncpy(iconResult.nativeLabel,exact->nativeLabel,sizeof iconResult.nativeLabel-1);}
    iconResultReady=true;iconResultLock.clear();
}
static void clearIconTouch() {
    clearSelectionNotice();
    ++actionSelectionEpoch;travelSelectionEpoch=0;cancelTerrainEpoch=0;prepareEpoch=0;directRequestEpoch=0;stockPanState=0;stockActionState=0;stockPanFrameTick=0;
    iconTouchRequest=0;touchCancelEpoch=0;reselectTouch=0;iconPulsePane=0;iconPulseUntil=0;
}
static void requestIconTouch(unsigned x,unsigned y,bool fromTravelCancel=false) {
    if(!markerTrial||x>=854||y>=480)return;
    const auto prior=actionSelectionEpoch.load();
    const bool cancelsTravel=fromTravelCancel||promptState.load()||
        prepareEpoch.load()==prior||directRequestEpoch.load()==prior||
        travelSelectionEpoch.load()==prior;
    const auto next=++actionSelectionEpoch;
    // A terrain hit with a previous travel selection is cancel-only. A
    // marker hit may still select another shrine via the existing path.
    cancelTerrainEpoch=cancelsTravel?next:0;
    travelSelectionEpoch=0;prepareEpoch=0;directRequestEpoch=0;stockActionState=0;
    // Replace the selection only after the new contact is resolved.
    iconPulsePane=0;iconPulseUntil=0;
    iconTouchTick=uint32_t(OSGetTime());
    iconTouchRequest=0x80000000u|(y<<16)|x;
}
// Sample only the first three TV passes; allocate on explicit marker trial, never at boot.
struct GeoPane {unsigned frame,moved;uintptr_t pane,info;char name[32];Surface target;MarkerGpuState gpu;uint32_t paneWords[40],infoWords[48];unsigned paneRead,infoRead;};
struct GeoUniform {unsigned frame,moved,block,offset,requested,copied;uintptr_t pane;uint32_t words[48];};
struct GeoTrace {unsigned paneCount,uniformCount,paneOverflow,uniformOverflow;GeoPane panes[72];GeoUniform uniforms[96];};
static GeoTrace* geoTrace=nullptr;
static std::atomic<unsigned> geoState{0},geoMessage{0}; // idle, collecting, ready, writing
static bool ensureGeoTrace() {
    if(geoState.load()!=0)return false;
    geoTrace=new(std::nothrow) GeoTrace{};
    if(!geoTrace)return false;
    geoState=1;return true;
}
static void publishGeoTrace() {unsigned expected=1;geoState.compare_exchange_strong(expected,2);}
static void releaseGeoTrace() {delete geoTrace;geoTrace=nullptr;geoState=0;}
// Only populated during a passive, explicitly requested feature capture. No GPU commands added.
static constexpr unsigned featurePaneMax=1536,featureBindMax=3072,featureNone=0xFFFFFFFFu;
struct FeaturePane {
    uintptr_t pane,info,caller;
    unsigned parent,attrs,x,y,sx,sy;
    char name[25];
};
struct FeatureBind {
    unsigned pane,unit,format,tile,pitch;
    uintptr_t caller;
    Surface src,dst;
};
struct FeatureCapture {
    unsigned paneCount,bindCount,paneOverflow,bindOverflow,seen,pass;
    uintptr_t map,icon;
    Surface target;
    FeaturePane panes[featurePaneMax];
    FeatureBind binds[featureBindMax];
};
// Large feature tables are allocated only for an explicit probe, never at Aroma startup.
static FeatureCapture* features=nullptr;
static bool ensureFeatureBuffer() {
    if(!features)features=new(std::nothrow) FeatureCapture[2]{};
    return features!=nullptr;
}
static void releaseFeatureBuffer() {
    delete[] features;features=nullptr;
}
static std::atomic<bool> featureDone[2]{};
static std::atomic<uintptr_t> featureOwner{0};
static unsigned featureMode=0,featureCurrent=featureNone,featureLastMode=featureNone,featureStable=0;
static Surface featureTarget{};
static unsigned used=0, switchWord=0, creationWord=0;
static bool verified=false;
struct AddressCheck { uintptr_t address; unsigned validStart,validEnd,physical,word,read; };
static AddressCheck checkSwitch{},checkCreation{},checkMapUpdate{},checkLayout{},checkGlobal{},checkControl{};
struct Caller { unsigned kind; uintptr_t lr; unsigned count; Surface last; };
static Caller callers[24]{};
static unsigned callerUsed=0, callerOverflow=0;
// Scope rows are keyed by draw step, pass and target dimensions, not a last-GX2-bind heuristic.
// Per-thread scope is valid only during the original callback. No lock is held across the original.
static constexpr unsigned maxLayouts=48, noLayout=0xFFFFFFFFu;
struct LayoutRecord {
    unsigned step,pass,count,candidates;
    uintptr_t rb,color;
    Surface target,lastBind;
    unsigned drcSamples;
};
static LayoutRecord layouts[maxLayouts]{};
static unsigned layoutUsed=0,layoutOverflow=0,layoutReadFailures=0,scopeMisses=0,generation=0;
struct LayoutScope {
    std::atomic<uintptr_t> owner{0};
    unsigned index=noLayout,epoch=0;
};
static LayoutScope scopes[8]{};
struct LayoutToken { LayoutScope* scope; unsigned previous,epoch; bool root; bool probeDrc; bool previewTV; bool traceTV; bool routeDrc; bool featureTV; bool markerTV; };
static bool layoutRegistered=false,layoutActive=false;
static int layoutPatchResult=0;
static uint32_t layoutOriginalWord=0;
static const char* layoutReason="not-attempted";
static bool installLayout();
// One extra observational hook; expensive name/vtable inspection is bounded.
static std::atomic<uintptr_t> watchedMap{0},watchedIcon{0};
static std::atomic<unsigned> drcInterest{0};
static bool paneRegistered=false,paneActive=false;
static int panePatchResult=0;
static const char* paneReason="not-attempted";
static uint32_t paneOriginalWord=0;
static AddressCheck paneEntry{};
struct DrawSlots { unsigned valid,vt,delta,draw,selfDelta,drawSelf; };
static DrawSlots mapSlots{},iconSlots{};
struct PaneDrawRecord {
    unsigned kind,step,pass,w,h,count,infoValid,attrs;
    uintptr_t pane,info,caller;
    char name[25];
    DrawSlots slots;
};
static constexpr unsigned maxPaneRows=128,maxDrcSamplesPerPass=32;
static PaneDrawRecord paneRows[maxPaneRows]{};
static unsigned paneUsed=0,paneOverflow=0;
static bool installPane();
// Preview is explicitly armed for one capture. The source pane tickets are produced by the
// current TV layout, consumed by the following native DRC root, and never retained across frames.
static std::atomic<unsigned> previewMode{0};
static std::atomic<uintptr_t> previewRootCaller{0},previewTextCaller{0};
static uintptr_t previewTextSelf=0;
static unsigned previewRequest=0,previewArmed=0,previewCancelled=0;
static unsigned previewTVFrames=0,previewPairs=0,previewRoots=0,previewBackgrounds=0;
static unsigned previewSkipMode=0,previewSkipGuard=0;
static std::atomic<unsigned> previewAttempts{0},previewMapReturned{0},previewIconReturned{0};
struct PreviewFrame {
    uintptr_t owner,map,icon,mapInfo,iconInfo,root,rootInfo;
    unsigned epoch,sampledTier;
    OSTime finished;
    bool complete,normal,bg,captured,swapped;
};
static PreviewFrame preview{};
// Pure descriptor substitution into the existing native picture draw. No surface allocation,
// pixel access, GPU copies or extra draws. The live source is refreshed in TV pass 8 every frame.
static constexpr unsigned textureRouteMode=4;
static std::atomic<uintptr_t> capturePane{0},captureOwner{0},swapOwner{0};
static uintptr_t captureTextureCaller=0,backgroundSelf=0;
alignas(64) static GX2Texture sourceDesc{},swapDesc{};
static unsigned sourceUpdates=0;
static std::atomic<unsigned> swapPrepared{0},swapGuard{0},textSuppressed{0};
// TV publishes a completed texture descriptor independently of the DRC pass's CPU thread.
// Only the short descriptor copy uses this lock; no GPU waits and no lock across a native call.
struct PublishedSource {
    GX2Texture desc;
    uintptr_t pane,map,icon;
    OSTime tick;
    unsigned epoch,serial;
};
static PublishedSource published{};
static std::atomic_flag routeSourceLock=ATOMIC_FLAG_INIT;
static unsigned publishSerial=0;
static std::atomic<unsigned> publishedCount{0},publishBusy{0},routePasses{0},routeBgCalls{0},
    routeNoSource{0},routeExpired{0},routeBusy{0},routeModeSkip{0},routeIdentitySkip{0},routeReuse{0};
static std::atomic<uintptr_t> routeDrcOwner{0},routeTvOwner{0},routeBgPane{0},routeTextPane{0};
static unsigned sourceMisses=0,bgMisses=0;
// PadFrame is owned exclusively by the thread that owns routeDrcOwner, within its native DRC pass.
struct PadFrame { uintptr_t info; unsigned epoch; bool used,swapped,seenBg,touchMapReady,frozen,frozenDrawn; bool stampOverlay; unsigned stampIndex; bool selector=false,zoomHeld=false; };
static PadFrame pad{};
static unsigned lastUsedSerial=0;
static std::atomic<unsigned> bgBinds{0},bgUnit0{0},swapBinds{0},swapReturned{0};
static std::atomic<unsigned> originalW{0},originalH{0};
static std::atomic<uintptr_t> originalImage{0},originalCaller{0};
static std::atomic<bool> didBind{false};
// Written only by the thread owning swapOwner, for the verified DRC picture.
struct ControlQuad {
    bool active,bound,projectionOK,rectangleOK,modelOK,attempted;
    unsigned binds;
    float model[12],projection[16],rectangle[4];
};
static ControlQuad controlQuad{};
static bool controlScope() {
    const auto owner=swapOwner.load(std::memory_order_relaxed);
    return owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&
        controlQuad.active&&visualControls.load(std::memory_order_relaxed);
}
struct PreviewArgs { uintptr_t map,icon,info; unsigned mode; };
static std::atomic<uintptr_t> replayOwner{0},traceOwner{0},tracePane{0};
static std::atomic<unsigned> replayBinds{0},replayUnit0{0},replayCandidates{0},replayTargets{0},
                             replayDraws{0},replayIndexed{0},replayImmediate{0},replayLists{0},replayDirectLists{0};
static unsigned metricsMask=0;
static bool metricsTried=false;
static void installMetrics();
static unsigned traceFrames=0,traceUsed=0,traceOverflow=0;
struct BindPane {uintptr_t pane,caller; Surface source; unsigned count; char name[25];};
static BindPane bindPanes[24]{};
static bool insideReplay() {
    const auto tid=replayOwner.load(std::memory_order_relaxed);
    return tid&&tid==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
static bool traceEnter(uintptr_t pane,uintptr_t& previous) {
    const auto tid=traceOwner.load(std::memory_order_relaxed);
    if(!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return false;
    previous=tracePane.exchange(pane,std::memory_order_relaxed);return true;
}
static void traceLeave(bool entered,uintptr_t previous) {
    if(entered)tracePane.store(previous,std::memory_order_relaxed);
}
static volatile uint32_t controlWord=0x4D415031u;
static constexpr unsigned maxModules=128;
struct ModuleRecord { char name[96]; uint32_t text,textSize,textOffset,data,dataSize,dataOffset,read,readSize,readOffset; };
static OSDynLoad_NotifyData loaderInfos[maxModules]{};
static ModuleRecord modules[maxModules]{};
static int loaderCount=0, mainModule=-1;
static unsigned moduleCount=0, loaderOK=0;
static uintptr_t uiRootEA=0, mapRootEA=0, altUiRootEA=0, altMapRootEA=0;
static OSTime start=0, next=0;

static bool showLaunchNotice(const char* text, float duration=8.0f) {
    if(!notifyReady)return false;
    NotificationModuleHandle handle{};
    if(NotificationModule_AddDynamicNotification(text,&handle)!=NOTIFICATION_MODULE_RESULT_SUCCESS)return false;
    NotificationModule_FinishDynamicNotification(handle,duration);
    return true;
}
// Keep guard decisions and manually armed diagnostic captures intact, but
// never put developer/debug status on either screen during normal use.
static inline void debugNote(const char*,float=8.0f) {}
// Live touch/equip diagnostics are silent; only the manually armed
// trace retains their numeric decisions.
static bool equipRawTouchDown=false;
// One dynamic Aroma notice, changed in place. No timeout and no repeated
// notification allocations while a selection is unchanged. Input/title thread only.
static NotificationModuleHandle selectionNotice{};
static std::atomic<bool> selectionNoticeActive{false},selectionInStock{false};
static std::atomic_flag selectionNoticeGate=ATOMIC_FLAG_INIT;
static const char* shopLabel(const char* name) {
    if(!name||!*name)return nullptr;
    if(strstr(name,"Dye")||strstr(name,"SenShoku")||strstr(name,"Senshoku"))return "Dye Shop";
    if(strstr(name,"Armor")||strstr(name,"Armour")||strstr(name,"Bougu")||strstr(name,"Bogu")||strstr(name,"Clothes"))return "Armour Shop";
    if(strstr(name,"Yorozu")||strstr(name,"GeneralStore")||strstr(name,"GeneralShop")||strstr(name,"ItemShop"))return "General Store";
    if(strstr(name,"Inn")||strstr(name,"Yado"))return "Inn";
    if(strstr(name,"WeaponShop")||strstr(name,"Buki"))return "Weapon Shop";
    if(strstr(name,"Shop")||strstr(name,"Store"))return "Shop";
    return nullptr;
}
static const char* selectionLabel(const char* name) {
    if(const char* shop=shopLabel(name))return shop;
    return strstr(name,"Player")?"Player":strstr(name,"Dungeon")?"Shrine":
        strstr(name,"Tower")?"Tower":strstr(name,"Labo")?"Tech Lab":
        strstr(name,"StartPoint")?"Shrine of Resurrection":strstr(name,"Hatago")?"Stable":
        strstr(name,"Village")?"Village":strstr(name,"Stamp")?"Stamp":
        strstr(name,"Pin")?"Pin":strstr(name,"Kolog")?"Korok":
        strstr(name,"Horse")?"Horse":"Map marker";
}
static bool commonNativeTravelClass(uint32_t actionClass) {
    return actionClass!=0x1cu&&actionClass!=0x1du&&actionClass!=0x16u&&actionClass!=0x1au;
}
static bool travelMarkerKind(const char* name) {
    // Category only, not an unlock/eligibility test. Native prompt must decide.
    return !strncmp(name,"Pa_MapIconDungeon_",18)||!strncmp(name,"Pa_MapIconTower_",16)||
           !strncmp(name,"Pa_MapIconLabo_",15)||!strncmp(name,"Pa_MapIconStartPoint_",21);
}
static void finishSelectionNoticeLocked() {
    if(selectionNoticeActive&&notifyReady)
        NotificationModule_FinishDynamicNotification(selectionNotice,0.0f);
    selectionNotice={};selectionNoticeActive=false;selectionInStock=false;
}
static void clearSelectionNotice() {
    travelSelectionEpoch=0;
    if(selectionNoticeGate.test_and_set())return;
    finishSelectionNoticeLocked();selectionNoticeGate.clear();
}
static void showSelectionNotice(const char* name,const ShrineIdentity* shrine=nullptr,const char* nativeLabel=nullptr) {
    if(!notifyReady||selectionNoticeGate.test_and_set())return;
    struct Unlock {~Unlock(){selectionNoticeGate.clear();}} unlock;
    char msg[96];
    if(shrine&&shrine->valid&&!shrine->travelCandidate)
        snprintf(msg,sizeof msg,"Shrine %03u - Travel unavailable",shrine->id);
    else if(shrine&&shrine->valid)
        snprintf(msg,sizeof msg,directHookActive.load()?(promptState.load()?"Shrine %03u - A: Travel / B: Cancel":"Shrine %03u - Preparing travel"):"Shrine %03u - Fast travel? (TV+R)",shrine->id);
    else if(shrine&&shrine->travelCandidate&&directHookActive.load())
        snprintf(msg,sizeof msg,promptState.load()?"%.61s - A: Travel / B: Cancel":"%.70s - Preparing travel",nativeLabel&&nativeLabel[0]?nativeLabel:selectionLabel(name));
    else snprintf(msg,sizeof msg,travelMarkerKind(name)?"%s - Fast travel? (TV+R)":"Selected: %s",nativeLabel&&nativeLabel[0]?nativeLabel:selectionLabel(name));
    if(selectionNoticeActive) {
        if(NotificationModule_UpdateDynamicNotificationText(selectionNotice,msg)==NOTIFICATION_MODULE_RESULT_SUCCESS)return;
        finishSelectionNoticeLocked();
    }
    selectionNoticeActive=NotificationModule_AddDynamicNotification(msg,&selectionNotice)==NOTIFICATION_MODULE_RESULT_SUCCESS;
}
static bool mapped(uintptr_t addr) {
    // OSIsAddressValid is the effective-address readability check.
    // The translated physical address is diagnostic, not a prerequisite for a CPU load.
    // Align byte addresses to their containing word; an aligned 32-bit word cannot span a page.
    return addr && OSIsAddressValid(unsigned(addr & ~uintptr_t(3)));
}
static bool readWord(uintptr_t addr,uint32_t& out) {
    if((addr&3u)||!mapped(addr))return false;
    out=*reinterpret_cast<const volatile uint32_t*>(addr);
    return true;
}
static AddressCheck checkAddress(uintptr_t addr,bool wantWord) {
    AddressCheck a{}; a.address=addr;
    if(!addr)return a;
    a.validStart=unsigned(OSIsAddressValid(unsigned(addr))!=0);
    a.validEnd=unsigned(OSIsAddressValid(unsigned(addr+3))!=0);
    a.physical=OSEffectiveToPhysical(unsigned(addr));
    if(wantWord&&a.validStart&&!(addr&3u))a.read=unsigned(readWord(addr,a.word));
    return a;
}
static bool inside(uintptr_t base,uint32_t size,uintptr_t addr,unsigned bytes=1) {
    return base&&size>=bytes&&addr>=base&&addr-base<=size-bytes;
}
static void copyModuleName(char (&out)[96],const char* p) {
    out[0]=0;
    uintptr_t a=reinterpret_cast<uintptr_t>(p);
    if(!a)return;
    for(unsigned i=0;i<sizeof out-1;++i){
        if((i==0||((a+i)&3u)==0)&&!mapped(a+i))break;
        char c=*reinterpret_cast<const volatile char*>(a+i);
        out[i]=c;out[i+1]=0;
        if(!c)break;
    }
}
static bool isMainName(const char* s) {
    const char* base=s;
    for(const char* p=s;*p;++p)if(*p=='/'||*p=='\\')base=p+1;
    return !std::strcmp(base,"U-King.rpx")||!std::strcmp(base,"U-King")||
           !std::strcmp(base,"U-King.RPX")||!std::strcmp(base,"u-king.rpx");
}
static void collectModules() {
    loaderCount=OSDynLoad_GetNumberOfRPLs();mainModule=-1;
    moduleCount=loaderOK=0;
    uiRootEA=mapRootEA=altUiRootEA=altMapRootEA=0;
    if(loaderCount<=0||unsigned(loaderCount)>maxModules)return;
    loaderOK=unsigned(OSDynLoad_GetRPLInfo(0,unsigned(loaderCount),loaderInfos)!=0);
    if(!loaderOK)return;
    moduleCount=unsigned(loaderCount);
    for(unsigned i=0;i<moduleCount;++i) {
        const auto& r=loaderInfos[i];auto& m=modules[i];m={};
        copyModuleName(m.name,r.name);
        m.text=r.textAddr;m.textSize=r.textSize;m.textOffset=r.textOffset;
        m.data=r.dataAddr;m.dataSize=r.dataSize;m.dataOffset=r.dataOffset;
        m.read=r.readAddr;m.readSize=r.readSize;m.readOffset=r.readOffset;
        if(isMainName(m.name)) {
            // Ambiguous names are not accepted.
            if(mainModule==-1)mainModule=int(i);
            else mainModule=-2;
        }
    }
}
static uintptr_t translateText(uintptr_t link) {
    if(mainModule<0||link<0x02000000u)return 0;
    const auto& m=modules[mainModule];const uintptr_t off=link-0x02000000u;
    if(!m.text||off>0xFFFFFFFFu-m.text)return 0;
    uintptr_t ea=m.text+off;
    return inside(m.text,m.textSize,ea,4)?ea:0;
}
static uintptr_t translateData(uintptr_t link) {
    if(mainModule<0||link<0x10000000u)return 0;
    const auto& m=modules[mainModule];const uintptr_t off=link-0x10000000u;
    if(!m.data||off>0xFFFFFFFFu-m.data)return 0;
    uintptr_t ea=m.data+off;
    return inside(m.data,m.dataSize,ea,4)?ea:0;
}
static void selectDataRoots() {
    if(!verified||mainModule<0)return;
    const auto& m=modules[mainModule];
    uiRootEA=translateData(screenMgrGlobal);mapRootEA=translateData(mapMgrGlobal);
    if(inside(m.data,m.dataSize,screenMgrGlobal,4)&&inside(m.data,m.dataSize,mapMgrGlobal,4)) {
        if(!uiRootEA||!mapRootEA) {uiRootEA=screenMgrGlobal;mapRootEA=mapMgrGlobal;}
        else if(uiRootEA!=screenMgrGlobal) {altUiRootEA=screenMgrGlobal;altMapRootEA=mapMgrGlobal;}
    }
}
static int callerModule(uintptr_t address) {
    for(unsigned i=0;i<moduleCount;++i)if(inside(modules[i].text,modules[i].textSize,address))return int(i);
    return -1;
}
static void observeCaller(unsigned kind,uintptr_t lr,const Surface& last) {
    if(!lr)return;
    for(unsigned i=0;i<callerUsed;++i)if(callers[i].kind==kind&&callers[i].lr==lr){++callers[i].count;callers[i].last=last;return;}
    if(callerUsed<sizeof callers/sizeof callers[0])callers[callerUsed++]={kind,lr,1,last};
    else ++callerOverflow;
}
static bool dataPtr(uintptr_t p) { return p>=0x10000000u && p<0xF0000000u && !(p&3u); }
static uintptr_t readPtr(uintptr_t a) {
    uint32_t p=0;
    return readWord(a,p)&&dataPtr(p)?p:0;
}
static bool named(uintptr_t pane,const char* expected) {
    if(!dataPtr(pane))return false;
    uint32_t vtable=0;
    if(!readWord(pane+8,vtable)||!dataPtr(vtable))return false;
    for(unsigned i=0;i<24;++i) {
        uintptr_t a=pane+0x80+i;
        if((i==0||(a&3u)==0)&&!mapped(a))return false;
        unsigned ch=*reinterpret_cast<const volatile unsigned char*>(a);
        if(ch!=static_cast<unsigned char>(expected[i]))return false;
        if(!ch)return true;
    }
    return false;
}
static DrawSlots drawSlots(uintptr_t pane) {
    DrawSlots v{};
    if(!dataPtr(pane)||!readWord(pane+8,v.vt)||!dataPtr(v.vt))return v;
    if(readWord(v.vt+0x88,v.delta)&&readWord(v.vt+0x8C,v.draw)&&
       readWord(v.vt+0x90,v.selfDelta)&&readWord(v.vt+0x94,v.drawSelf))v.valid=1;
    return v;
}
static bool safePrologue(uint32_t word) {
    return word==0x7C0802A6u||((word&0xFFFF8000u)==0x94218000u&&!(word&3u));
}
static Pane inspectPane(uintptr_t ptr,const char* name) {
    Pane p{}; p.ptr=ptr;
    if(!ptr||!named(ptr,name))return p;
    p.nameOK=1;
    readWord(ptr+0x44,p.attrs);  // first byte: visibility flags, third byte: effective alpha
    readWord(ptr+0x1C,p.xBits);
    readWord(ptr+0x34,p.scaleBits);
    return p;
}
static UI inspectUIFrom(uintptr_t uiEA,uintptr_t mapEA) {
    UI ui{};ui.rootEA=uiEA;ui.mapRootEA=mapEA;
    if(!verified||!uiEA||!mapEA)return ui;
    ui.manager=readPtr(uiEA);
    if(ui.manager && readWord(ui.manager+0x14,ui.count) &&
       ui.count>screenIndex && ui.count<=256) {
        uintptr_t array=readPtr(ui.manager+0x18);
        if(array)ui.screen=readPtr(array+screenIndex*4);
        if(ui.screen) {
            ui.icon=inspectPane(readPtr(ui.screen+0x216C),"N_IconArea_00");
            // Only trust the adjacent map pane after the independent icon name matches.
            if(ui.icon.nameOK)
                ui.map=inspectPane(readPtr(ui.screen+0x2170),"Pa_Map_00");
        }
    }
    ui.mapManager=readPtr(mapEA);
    if(ui.mapManager && ui.icon.nameOK){
        ui.modeOK=readWord(ui.mapManager+0x640,ui.mapMode);
        ui.rawMapMode=ui.mapMode;
        if(ui.modeOK&&readWord(ui.mapManager+0x47c,ui.proFlags)){
            ui.proGameplay=ui.proFlags==2u&&ui.rawMapMode==1u;
            // Do not expose the recovered gameplay mode to ordinary input
            // or travel until a fresh real native map source is published.
            const auto tick=gameplaySourceTick.load(),now=uint32_t(OSGetTime());
            if(ui.proGameplay&&proQueryActive.load()&&liveRoute.load()&&tick&&
               now-tick<=uint32_t(OSMillisecondsToTicks(150)))ui.mapMode=0;
        }
    }
    return ui;
}
static UI inspectUI() {
    UI ui=inspectUIFrom(uiRootEA,mapRootEA);
    if(!ui.icon.nameOK&&altUiRootEA) {
        auto alt=inspectUIFrom(altUiRootEA,altMapRootEA);
        if(alt.icon.nameOK||(!ui.manager&&alt.manager))return alt;
    }
    return ui;
}
// Wii U v208 ChangeMiniMapScale::oneShot_ calls the dedicated native setter
// with (ScaleLevel, 0). Confirm that exact relative BL and the zero argument
// in the title's actual code before calling it, not merely an assumed address.
static uintptr_t verifyZoomSetter() {
    if(!verified||mainModule<0)return 0;
    const uintptr_t action=translateText(zoomActionSite),setter=translateText(zoomSetterSite);
    uint32_t entry=0;
    if(!action||!setter||!readWord(setter,entry)||!entry||entry==0xFFFFFFFFu)return 0;
    bool zeroArg=false;
    for(unsigned i=0;i<16;++i) {
        const uintptr_t pc=action+i*4;
        uint32_t w=0;
        if(!readWord(pc,w))return 0;
        if(w==0x38800000u)zeroArg=true; // li r4, 0
        if((w&0xFC000003u)==0x48000001u) {
            const uint32_t bits=w&0x03FFFFFCu;
            const int32_t disp=int32_t((bits&0x02000000u)?(bits|0xFC000000u):bits);
            if(uintptr_t(int64_t(pc)+disp)==setter)return zeroArg?setter:0;
        }
    }
    return 0;
}
struct NativeFlagKey { const char* text; const void* vtable; };
static bool readZoomLevel(const UI& ui,uintptr_t& manager,int& level) {
    if(!verified||mainModule<0||!ui.modeOK||!ui.map.nameOK||!ui.icon.nameOK)return false;
    const auto& mod=modules[mainModule];
    const uintptr_t managerEA=ui.rootEA==screenMgrGlobal?gdtManagerGlobal:translateData(gdtManagerGlobal);
    const uintptr_t vt=ui.rootEA==screenMgrGlobal?safeStringVtable:translateData(safeStringVtable);
    const uintptr_t getter=translateText(zoomGetterSite);
    if(!managerEA||!vt||!getter||!mapped(vt)||!mapped(vt+4)||
       !(inside(mod.data,mod.dataSize,vt,8)||inside(mod.read,mod.readSize,vt,8)))return false;
    manager=readPtr(managerEA);
    if(!manager)return false;
    const uintptr_t slot=readPtr(manager+0x700),core=slot?readPtr(slot):0;
    uint32_t count=0,flagsWord=0,entry=0;
    if(!core||!readWord(core+0x10,count)||!count||count>100000||
       !readPtr(core+0x18)||!readWord(manager+0x704,flagsWord)||
       !readWord(getter,entry)||!entry||entry==0xFFFFFFFFu)return false;
    // WiiXLaunch v208 s32 getter: (core, out, SafeString*, flags, 1).
    // SafeString on this ABI is {char pointer, vtable pointer}; flags byte is
    // the most significant byte of the big-endian word at manager+0x704.
    const NativeFlagKey key{zoomFlagName,reinterpret_cast<const void*>(vt)};
    using GetS32=int(*)(void*,int*,const NativeFlagKey*,uint8_t,int);
    int value=-99;
    if(!reinterpret_cast<GetS32>(getter)(reinterpret_cast<void*>(core),&value,&key,uint8_t(flagsWord>>24),1)||
       value < -1||value > 3)return false;
    level=value;return true;
}
static bool freshZoomMap(const UI& ui) {
    if(!liveRoute||state!=recording||previewMode.load()!=textureRouteMode||!ui.modeOK||ui.mapMode!=0)return false;
    if(routeSourceLock.test_and_set())return false;
    const auto now=OSGetTime();
    const bool fresh=published.serial&&published.epoch==generation&&published.desc.surface.image&&
        published.map==ui.map.ptr&&published.icon==ui.icon.ptr&&now>=published.tick&&
        now-published.tick<=OSMillisecondsToTicks(120);
    routeSourceLock.clear();
    return fresh;
}
static bool sampleActionVector(uintptr_t at,float* out,unsigned count);
// v76 hardware measured the native level widths, from widest to closest.
// Choose the adjacent level on the requested side of the actual view,
// not the forced-scale flag (-1 merely means the game chooses the scale).
static bool relativeAutoZoom(const UI& ui,int direction,int& wanted) {
    float b[4]{};
    if(!ui.mapManager||!sampleActionVector(ui.mapManager+0x4d4,b,4))return false;
    const float w=b[2]-b[0],h=b[3]-b[1];
    static constexpr float widths[]={16444.444f,7400.0f,2642.857f,740.0f};
    if(w<widths[3]*0.9f||w>widths[0]*1.1f||h<=0||
       std::fabs(w/h-740.0f/460.0f)>0.02f)return false;
    // Ignore tiny numerical deviations from a settled level.
    if(direction<0){
        wanted=0;
        for(int i=3;i>=0;--i)if(widths[i]>w*1.02f){wanted=i;break;}
    }else{
        wanted=3;
        for(int i=0;i<4;++i)if(widths[i]<w*0.98f){wanted=i;break;}
    }
    return true;
}
static bool nativeZoomCommand(int direction,bool quiet=false,bool touchStep=false) {
    // direction +1/-1 steps the game's documented level values; 0 restores
    // automatic scale only if this plugin owns the current non-default value.
    if(zoomGate.test_and_set())return false;
    struct Unlock { ~Unlock(){zoomGate.clear();} } unlock;
    const auto ui=inspectUI();
    if(direction&&!freshZoomMap(ui)) {
        if(!quiet)debugNote("Native zoom: return to live gameplay first",2.0f);
        return false;
    }
    if(!direction&&!zoomManager)return true;
    const uintptr_t setter=verifyZoomSetter();
    uintptr_t manager=0;int current=-99;
    if(!setter||!readZoomLevel(ui,manager,current)) {
        if(!quiet)debugNote("Native zoom: signature or flag guard failed",3.0f);
        return false;
    }
    // Never replace a game-driven forced level (e.g. a mission) that we did not own.
    if(zoomManager!=manager||current!=zoomExpected) {
        zoomManager=0;zoomExpected=-1;
    }
    if(current!=-1&&!zoomManager) {
        if(!quiet)debugNote("Native zoom: game owns this scale; left unchanged",3.0f);
        return false;
    }
    int wanted=-1;
    if(touchStep&&direction) {
        if(current==-1){
            if(!relativeAutoZoom(ui,direction,wanted)){
                if(!quiet)debugNote("Native zoom: live scale unavailable; retry",2.0f);
                return false;
            }
        }else wanted=current+direction;
        if(wanted<0)wanted=0;if(wanted>3)wanted=3;
    } else if(direction>0)wanted=current<3?current+1:3;
    else if(direction<0)wanted=current==-1?3:current-1;
    if(wanted==current)return true;
    // The original action passes precisely (s32 level, false). The flag's
    // game-data declaration allows -1..3, is non-save and defaults to -1.
    using SetScale=void(*)(int,uint32_t);
    if(direction){
        // The resource-name hook is installed only after a fresh, verified live-map touch.
        // It runs before the native request manager allocates or opens the resource.
        installTerrainQualityHook();
        installTerrainFileHooks();
        terrainFileIntent=wanted;nativeZoomRefreshTick=uint32_t(OSGetTime());
    }else {nativeZoomRefreshTick=0;terrainFileIntent=-1;}
    reinterpret_cast<SetScale>(setter)(wanted,0);
    zoomManager=wanted==-1?0:manager;zoomExpected=wanted;
    return true;
}
static void clearTouchSamples(VPADStatus* data,uint32_t count) {
    // Ownership is of a physical touch contact, not of the entire native
    // controller sample. Preserve untouched samples (including native
    // validity/release information) for ordinary UI focus acquisition.
    for(uint32_t i=0;i<count;++i) {
        auto& p=data[i];
        if(p.tpNormal.touched)p.tpNormal={};
        if(p.tpFiltered1.touched)p.tpFiltered1={};
        if(p.tpFiltered2.touched)p.tpFiltered2={};
    }
}
// The existing scan path publishes menu kind. No native pane or inventory
// receiver dereferences from the touch handler, and no synthetic input.
static void startMenuTouch(unsigned x,unsigned y) {
    const bool inventory=retainedMenuButton.load()==VPAD_BUTTON_PLUS||menuTouchKind.load()==2;
    if(x>=854||y>=480){if(inventory)equipDiag(17);return;}
    if(!slateWanted.load()||preGameMirror.load()||loadingMirrorState.load()||
       promptState.load()||directRequestEpoch.load()){if(inventory)equipDiag(21);return;}
    const auto now=uint32_t(OSGetTime()),copied=menuCopyTick.load();
    const auto retained=retainedMenuButton.load();
    const auto kind=retained==VPAD_BUTTON_PLUS?2u:menuTouchKind.load();
    if(!kind||!copied||now-copied>uint32_t(OSMillisecondsToTicks(250))){if(inventory)equipDiag(18);return;}
    if(kind==2&&retained!=VPAD_BUTTON_PLUS){equipDiag(20);return;}
    menuTouchXY=(y<<16)|x;++menuTouchCount;
    if(travelTraceState.load(std::memory_order_relaxed)==1){
        menuTraceTick=now;menuTraceAttempts=0;menuTraceDelay=0;++menuTraceSerial;menuTraceKind=kind;
    }
    // Only a deliberate Minus-opened map may steer. Plus overrides a
    // still-live background map (observed on hardware v146).
    menuAimActive=false;menuAimDrive=0;
    resetEquipAuto();inventoryNavActive=false;inventoryNavCollect=false;
    if(kind==2&&retained==VPAD_BUTTON_PLUS){
        if(inventoryNavGate.test_and_set()){equipDiag(22);return;}
        inventoryNav={};inventoryNav.xy=(y<<16)|x;inventoryNav.start=now;
        inventoryNavCollect=true;inventoryNavActive=true;equipDiag(1);inventoryNavGate.clear();
    }
    if(kind==1&&fullMapTouchOwned()&&x>=48&&x<=806&&y>=55&&y<=425&&
       !menuAimGate.test_and_set()){
        menuAim={};menuAim.xy=(y<<16)|x;menuAim.start=now;
        menuAimActive=true;menuAimGate.clear();
    }

}
static void routeSlateTouch(VPADStatus* data,uint32_t count) {
    if(!data||!count)return;
    // The camera image is not a live map touch surface.
    if(cameraMirrorReceiver.load()){clearTouchSamples(data,count);return;}
    const bool slate=liveRoute&&state==recording;
    const uint32_t last=touchMapTick.load();
    // The render path clears this when its map substitution is not present.
    // Do not swallow the normal GamePad touchscreen in the stock menu.
    const bool owns=slate&&touchZoomEnabled&&retainedMenuButton.load()!=VPAD_BUTTON_PLUS&&last&&
        uint32_t(OSGetTime())-last<uint32_t(OSMillisecondsToTicks(150));
    const auto now=uint32_t(OSGetTime()),placeholder=placeholderTick.load(),mirrored=menuCopyTick.load();
    const auto mapSource=gameplaySourceTick.load(),frozen=frozenMapTick.load(),retainedScan=frozenScanTick.load();
    const bool mirrorOwns=slateWanted.load()&&(preGameMirror.load()||loadingMirrorState.load()||
        (slate&&mapSource&&now-mapSource<uint32_t(OSMillisecondsToTicks(150)))||
        (slate&&frozen&&now-frozen<uint32_t(OSMillisecondsToTicks(150)))||
        (slate&&retainedScan&&now-retainedScan<uint32_t(OSMillisecondsToTicks(500)))||
        (placeholder&&now-placeholder<uint32_t(OSMillisecondsToTicks(150)))||
        (mirrored&&now-mirrored<uint32_t(OSMillisecondsToTicks(retainedMenuButton.load()==VPAD_BUTTON_PLUS?250:150))));
    if(touchGate.test_and_set()) {
        if(retainedMenuButton.load()==VPAD_BUTTON_PLUS&&data[0].tpNormal.touched)equipDiag(19);
        if(owns||mirrorOwns||touchDrain||promptState.load())clearTouchSamples(data,count);
        return;
    }
    auto raw=data[0].tpNormal;
    const bool down=raw.touched||data[0].tpFiltered1.touched||data[0].tpFiltered2.touched;
    const bool inventory=slate&&retainedMenuButton.load()==VPAD_BUTTON_PLUS;
    if(inventory&&(!raw.touched||raw.validity!=VPAD_VALID)){
        for(unsigned i=0;i<count;++i){
            const VPADTouchData candidates[]={data[i].tpNormal,data[i].tpFiltered1,data[i].tpFiltered2};
            for(const auto& t:candidates)if(t.touched&&t.validity==VPAD_VALID){raw=t;break;}
            if(raw.touched&&raw.validity==VPAD_VALID)break;
        }
    }
    const bool consume=owns||mirrorOwns||touchDrain||promptState.load();
    // Drain an already owned contact through release, but permit subsequent
    // contacts once the game has replaced the live Slate with its own screen.
    if(owns&&menuTouchKind.load()!=1)fullMapCancelOwner=false;
    if(owns&&promptState.load()&&!touchDown&&raw.touched&&raw.validity==VPAD_VALID){
        VPADTouchData position{};
        VPADGetTPCalibratedPointEx(VPAD_CHAN_0,VPAD_TP_854X480,&position,&raw);
        if(position.touched&&position.validity==VPAD_VALID&&position.x<854&&position.y<480){
            const bool control=position.x>=buttonLeft&&position.x<=buttonRight&&
                ((position.y>=upperTop&&position.y<=upperBottom)||(position.y>=lowerTop&&position.y<=lowerBottom));
            if(!control){
                const auto cancel=promptCancelTick.load();
                if((cancel&&now-cancel<=uint32_t(OSMillisecondsToTicks(1600)))||touchCancelEpoch.load()||touchCancelRelease.load()){
                    // A new finger contact while native B is closing the
                    // old dialog belongs to the next selection, not the old hit test.
                    reselectTick=now;reselectEpoch=promptEpoch.load();
                    reselectTouch=0x80000000u|(position.y<<16)|position.x;
                } else {iconTouchTick=now;iconTouchRequest=0xc0000000u|(position.y<<16)|position.x;}
            }
        }
    }
    if(owns&&!promptState.load()&&!directRequestEpoch.load()&&!touchDown&&raw.touched&&raw.validity==VPAD_VALID) {
        {
            VPADTouchData position{};
            VPADGetTPCalibratedPointEx(VPAD_CHAN_0,VPAD_TP_854X480,&position,&raw);
            if(position.touched&&position.validity==VPAD_VALID) {
                const bool left=position.x>=buttonLeft&&position.x<=buttonRight;
                if(left&&position.y>=upperTop&&position.y<=upperBottom) {
                    clearIconTouch();nativeZoomCommand(zoomInDirection,false,true);
                } else if(left&&position.y>=lowerTop&&position.y<=lowerBottom) {
                    clearIconTouch();nativeZoomCommand(zoomOutDirection,false,true);
                } else requestIconTouch(position.x,position.y);
            }
        }
    }
    if(!owns&&(mirrorOwns||inventory)&&!touchDown&&raw.touched&&raw.validity==VPAD_VALID&&
       !preGameMirror.load()&&!loadingMirrorState.load()&&!promptState.load()){
        VPADTouchData position{};
        VPADGetTPCalibratedPointEx(VPAD_CHAN_0,VPAD_TP_854X480,&position,&raw);
        if(position.touched&&position.validity==VPAD_VALID)startMenuTouch(position.x,position.y);
        else if(inventory)equipDiag(17);
    }
    // Raw release rearms the next contact; filtered samples are still drained.
    touchDown=raw.touched;touchDrain=consume&&down;
    if(consume)clearTouchSamples(data,count);
    touchGate.clear();
}
static Surface metadata(const GX2Surface& s) {
    return {s.width,s.height,reinterpret_cast<uintptr_t>(s.image)};
}
// Source: WiiXLaunch BOTW v208 GameScene_Layout draw callback and agl render-buffer layout.
// Descriptor reads are guarded; the image address is metadata only and is never dereferenced.
static Surface layoutTarget(uintptr_t step,uint32_t drawStep,uintptr_t& rb,uintptr_t& color) {
    Surface result{};
    if(drawStep!=1)return result;
    rb=readPtr(step+12);
    if(!rb)return result;
    uintptr_t target=readPtr(rb+0x1C);
    if(!target||!dataPtr(target+0xBC))return result;
    color=target+0xBC;
    const uintptr_t p=color+offsetof(GX2ColorBuffer,surface);
    uint32_t w=0,h=0,image=0;
    if(!readWord(p+offsetof(GX2Surface,width),w)||
       !readWord(p+offsetof(GX2Surface,height),h)||
       !readWord(p+offsetof(GX2Surface,image),image))return result;
    if(!w||!h||w>8192||h>8192||!image)return result;
    return {w,h,image};
}
static bool isPadSize(const Surface& s){return s.h==480&&(s.w==854||s.w==864);}
static bool visiblePane(uintptr_t pane);
static void beginMapSnapFrame(const UI& ui);
static void prepareStampSample(const UI& ui);
static bool startMarkerFrame(uintptr_t tid,const Surface& target) {
    if(!tid||!markerTrial.load()||markerOwner.load())return false;
    markerFrame={};markerFrame.target=target;markerFrame.sequence=++markerFrameIndex;
    const auto ui=inspectUI();
    markerFrame.eligible=ui.modeOK&&(ui.mapMode==0||(ui.proGameplay&&proQueryActive.load()))&&ui.map.nameOK&&ui.icon.nameOK;
    if(markerFrame.eligible&&sensorPixelHookReady.load(std::memory_order_relaxed)){
        const auto tick=sensorLiveTick.load(),now=uint32_t(OSGetTime());
        if(sensorLiveMap!=ui.map.ptr||(sensorLiveHud&&tick&&now-tick>uint32_t(OSMillisecondsToTicks(500)))){
            sensorLiveMap=ui.map.ptr;sensorLiveHud=sensorLiveInfo=sensorLiveRoot=sensorLiveAlpha=slateProHudRoot=0;
            sensorLiveTriedCount=0;sensorLiveTick=0;sensorLiveLevel=0;
        }
    }
    // Keep the confirmed full-screen map route unchanged.
    if(menuMirrorReady.load(std::memory_order_relaxed)&&!loadingMirrorState.load(std::memory_order_relaxed)&&
       ui.modeOK&&ui.mapMode==1&&ui.map.nameOK&&ui.icon.nameOK&&visiblePane(ui.map.ptr))
        menuFrameTick=uint32_t(OSGetTime());
    if(stockPanState.load(std::memory_order_relaxed)!=0||stockActionState.load(std::memory_order_relaxed)!=0) {
        // The original full-map UI must actually be visible in the TV layout
        // pass. This is corroboration, not a request to open or pause it.
        if(ui.modeOK&&ui.mapMode==1&&ui.map.nameOK&&ui.icon.nameOK&&visiblePane(ui.map.ptr))
            stockPanFrameTick=uint32_t(OSGetTime());
        else stockPanFrameTick=0;
    }
    if(markerFrame.eligible) {
        markerFrame.map=ui.map.ptr;markerFrame.placeholder=ui.icon.ptr;
        if(configuredSlatePro.load(std::memory_order_relaxed)&&ui.rawMapMode==0&&target.image){
            auto& cached=slateProMapRootCache;
            if(cached.map!=ui.map.ptr||cached.icon!=ui.icon.ptr){
                cached={ui.map.ptr,ui.icon.ptr,0};
                const auto capture=readPtr(ui.map.ptr+0x0c);
                const auto cut=readPtr(capture+0x0c);
                const auto inout=readPtr(cut+0x0c);
                const auto root=readPtr(inout+0x0c);
                const auto iconCut=readPtr(ui.icon.ptr+0x0c);
                if(named(capture,"N_Capture_00")&&named(cut,"N_Cut_00")&&
                   named(inout,"N_InOut_00")&&named(root,"RootPane")&&!readPtr(root+0x0c)&&
                   named(iconCut,"N_Cut_01")&&readPtr(iconCut+0x0c)==inout)
                    cached.root=root;
            }
            markerFrame.proMapRoot=cached.root;
            markerFrame.proTvImage=target.image;
        }else slateProMapRootCache={};
        if(markerCache.map!=ui.map.ptr||markerCache.placeholder!=ui.icon.ptr)markerCache={};
        const auto& src=sourceDesc.surface; // caller holds capture lock; descriptor is from completed prior TV drawing
        if(src.width==192&&src.height==192&&unsigned(src.format)==0x19)
            markerFrame.sourceImage=reinterpret_cast<uintptr_t>(src.image);
    } else {markerCache={};slateProMapRootCache={};}
    markerOwner.store(tid);
    prepareStampSample(ui);
    beginMapSnapFrame(ui);
    hdBeginFrame();startResolutionFrame();
    return true;
}
// Read stable, finite vectors from named v208 fields only. The player manager
// accessor at 02b62a40 returns the vector at manager+4c; CopyMapPinPosition
// reads record+18; processCmdVec stores the last pin record at mapMgr+4b4.
// Bounds are candidates until correlated against real hardware observations.
static bool sampleActionVector(uintptr_t at,float* out,unsigned count) {
    if(!dataPtr(at)||!count||count>4)return false;
    uint32_t first[4]{},second=0;
    for(unsigned i=0;i<count;++i)
        if(!readWord(at+4*i,first[i]))return false;
    for(unsigned i=0;i<count;++i) {
        if(!readWord(at+4*i,second)||second!=first[i])return false;
        memcpy(out+i,first+i,4);
        if(!std::isfinite(out[i])||std::fabs(out[i])>1000000.0f)return false;
    }
    return true;
}
// Hardware feature trace v63: screen42's N_IconArea_00 and N_Cursor_00
// share N_Cut_01; Pa_Cursor_00 and Pa_MapIconPlayer_00 had identical
// raw XY when Link was selected. Follow only verified native pane links.
// The pane's +0x10 child count, +0x14 first child and +0x0 sibling are
// also corroborated by the original pane/geometry captures.
static uintptr_t stockChild(uintptr_t parent,const char* name) {
    uint32_t count=0;
    if(!dataPtr(parent)||!readWord(parent+0x10,count)||!count||count>128)return 0;
    uintptr_t child=readPtr(parent+0x14);
    for(unsigned i=0;i<count&&child;++i) {
        if(readPtr(child+0x0c)!=parent)return 0;
        if(named(child,name))return child;
        const uintptr_t next=readPtr(child);
        if(next==child)return 0;
        child=next;
    }
    return 0;
}
// Express the origin in the common N_Cut_01 coordinate space. Reject
// rotated/invalid ancestors rather than compare incompatible spaces.
static bool stockCutXY(uintptr_t pane,uintptr_t cut,float (&xy)[2]) {
    if(!pane||!cut||pane==cut||!sampleActionVector(pane+0x1c,xy,2))return false;
    for(unsigned depth=0;depth<12;++depth) {
        const uintptr_t parent=readPtr(pane+0x0c);
        if(parent==cut)return std::fabs(xy[0])<10000.0f&&std::fabs(xy[1])<10000.0f;
        if(!parent||parent==pane)return false;
        float t[2]{},rot[3]{},scale[2]{};
        if(!sampleActionVector(parent+0x1c,t,2)||!sampleActionVector(parent+0x28,rot,3)||
           !sampleActionVector(parent+0x34,scale,2))return false;
        if(std::fabs(rot[0])>0.01f||std::fabs(rot[1])>0.01f||std::fabs(rot[2])>0.01f||
           scale[0]<0.01f||scale[1]<0.01f||scale[0]>16.0f||scale[1]>16.0f)return false;
        xy[0]=xy[0]*scale[0]+t[0];xy[1]=xy[1]*scale[1]+t[1];pane=parent;
    }
    return false;
}
static StockAim sampleStockAim(const UI& ui,const ActionTarget& target,bool automatic=false) {
    StockAim a{};
    if(!ui.modeOK||ui.mapMode!=1||!ui.map.nameOK||!ui.icon.nameOK||
       !target.valid||ui.mapManager!=target.mapManager||ui.map.ptr!=target.mapPane)return a;
    a.cut=readPtr(ui.icon.ptr+0x0c);
    if(!named(a.cut,"N_Cut_01"))return a;
    const uintptr_t cursorRoot=stockChild(a.cut,"N_Cursor_00");
    a.cursor=stockChild(cursorRoot,"Pa_Cursor_00");
    if(!a.cursor||!visiblePane(a.cursor)||!stockCutXY(a.cursor,a.cut,a.cursorXY))return a;
    if(target.markerPane&&!target.pinRoute) {
        // Select the exact original pane instance, not a same-name shrine.
        a.anchor=target.markerPane;
        if(!named(a.anchor,target.name)||!stockCutXY(a.anchor,a.cut,a.targetXY))return a;
        a.source=1;a.valid=1;return a;
    }
    // Terrain has no marker pane. Only authorize the candidate world-to-UI
    // projection after cross-checking the real player anchor against the
    // native terrain origin and scale in this very same map.
    a.anchor=target.playerPane;
    float playerXY[2]{},player[3]{},scale[2]{},translation[2]{},mapScale[2]{};
    const uintptr_t field=stockChild(ui.map.ptr,"N_Field_00");
    const uintptr_t sr=stockChild(field,"N_MapSR_00");
    const uintptr_t tr=stockChild(sr,"N_MapT_00");
    if(!field||!sr||!tr||
       !sampleActionVector(sr+0x34,scale,2)||!sampleActionVector(tr+0x1c,translation,2)||
       !sampleActionVector(ui.map.ptr+0x34,mapScale,2))return a;
    if(scale[0]<0.005f||scale[0]>4.0f||std::fabs(scale[0]-scale[1])>0.001f||
       std::fabs(mapScale[0]-1.0f)>0.01f||std::fabs(mapScale[1]-1.0f)>0.01f)return a;
    a.terrainScale=scale[0];
    const bool closestTerrain=automatic&&target.closestZoom&&!target.pinRoute&&!target.markerPane;
    const bool exactPin=automatic&&target.pinRoute&&target.shrine.markerValid;
    const bool playerPaneOK=named(a.anchor,"Pa_MapIconPlayer_00")&&stockCutXY(a.anchor,a.cut,playerXY);
    const bool playerOK=playerPaneOK&&sampleActionVector(target.playerManager+0x4c,player,3);
    if(closestTerrain&&playerPaneOK&&visiblePane(a.anchor)){
        a.playerAnchorValid=true;
        const float dx=a.cursorXY[0]-playerXY[0],dy=a.cursorXY[1]-playerXY[1];
        a.playerCursorDistance=std::sqrt(dx*dx+dy*dy);
    }
    bool witnessed=false;
    if(playerOK){
        const float px=(2.0f*player[0]+translation[0])*scale[0];
        const float py=(-2.0f*player[2]+translation[1])*scale[1];
        const float ex=px-playerXY[0],ey=py-playerXY[1];
        a.playerResidual=std::sqrt(ex*ex+ey*ey);
        witnessed=std::isfinite(a.playerResidual)&&a.playerResidual<=8.0f;
    }
    if(witnessed){
        a.playerAnchorValid=true;
        const float playerDx=a.cursorXY[0]-playerXY[0],playerDy=a.cursorXY[1]-playerXY[1];
        a.playerCursorDistance=std::sqrt(playerDx*playerDx+playerDy*playerDy);
        a.targetXY[0]=playerXY[0]+2.0f*scale[0]*(target.world[0]-player[0]);
        a.targetXY[1]=playerXY[1]-2.0f*scale[1]*(target.world[2]-player[2]);
        if(exactPin||closestTerrain){
            autoRoute.verifiedSR=sr;autoRoute.verifiedTR=tr;
            autoRoute.verifiedCut=a.cut;autoRoute.verifiedScale=scale[0];
            if(closestTerrain){
                autoRoute.terrainOffsetX=playerXY[0]-(2.0f*player[0]+translation[0])*scale[0];
                autoRoute.terrainOffsetY=playerXY[1]-(-2.0f*player[2]+translation[1])*scale[1];
            }
        }
    }else{
        // A temporarily bounded or animated player icon must not interrupt
        // a closest-zoom terrain departure. Reuse the independently verified
        // native terrain reference, only for this identical layout and scale.
        // The existing exact pin route keeps its original zoom allowance.
        if((!exactPin&&!closestTerrain)||autoRoute.verifiedSR!=sr||autoRoute.verifiedTR!=tr||
           autoRoute.verifiedCut!=a.cut||
           ((closestTerrain||!autoRoute.zoomPhase)&&std::fabs(scale[0]-autoRoute.verifiedScale)>0.001f))return a;
        a.targetXY[0]=(2.0f*target.world[0]+translation[0])*scale[0];
        a.targetXY[1]=(-2.0f*target.world[2]+translation[1])*scale[1];
        if(closestTerrain){
            a.targetXY[0]+=autoRoute.terrainOffsetX;
            a.targetXY[1]+=autoRoute.terrainOffsetY;
        }
    }
    const float limit=target.pinRoute&&target.shrine.markerValid?40000.0f:10000.0f;
    if(!std::isfinite(a.targetXY[0])||!std::isfinite(a.targetXY[1])||
       std::fabs(a.targetXY[0])>limit||std::fabs(a.targetXY[1])>limit)return a;
    a.source=2;a.valid=1;return a;
}
// Passive, bounded event and scene-reload correlation. Never call candidate
// functions ourselves. The real native dispatch is forwarded exactly once.
static bool traceCString(uintptr_t p,char (&out)[64]) {
    out[0]=0;
    if(!p||p<0x10000000u||p>=0xf0000000u)return false;
    for(unsigned i=0;i<sizeof out-1;++i) {
        uint32_t w=0;const uintptr_t at=p+i;
        if(!readWord(at&~uintptr_t(3),w)){out[0]=0;return false;}
        const unsigned c=(w>>(24-8*(at&3)))&255;
        if(!c){out[i]=0;return true;}
        if(c<32||c>126){out[0]=0;return false;}
        out[i]=char(c);
    }
    out[sizeof out-1]=0;return true;
}
static void traceSafeString(uintptr_t p,char (&out)[64]) {
    uint32_t str=0,vt=0;
    if(!dataPtr(p)||!readWord(p,str)||!readWord(p+4,vt))return;
    if(vt!=safeStringVtable&&vt!=translateData(safeStringVtable))return;
    traceCString(str,out);
}
// Read only native SafeString arguments from the existing scene request hook.
// An unknown request never manufactures a shrine identity or enables another map mode.
static unsigned classifyInteriorScene(const char* map,const char* dest) {
    if(!strncmp(map,"MainField/",10)||!strcmp(map,"MainField"))return 1;
    const char* dungeon=nullptr;
    if(!strncmp(map,"CDungeon/",9))dungeon=map+9;
    else if(!strcmp(map,"CDungeon"))dungeon=dest;
    if(dungeon&&strlen(dungeon)==10&&!strncmp(dungeon,"Dungeon",7)&&
        dungeon[7]>='0'&&dungeon[7]<='9'&&dungeon[8]>='0'&&dungeon[8]<='9'&&dungeon[9]>='0'&&dungeon[9]<='9')
        return 1000u+unsigned(dungeon[7]-'0')*100u+unsigned(dungeon[8]-'0')*10u+unsigned(dungeon[9]-'0');
    if(dungeon)return 2;
    if(!strncmp(map,"MainFieldDungeon/",17)||!strcmp(map,"MainFieldDungeon")) {
        const char* name=map[16]=='/'?map+17:dest;
        if(!strcmp(name,"RemainsWater"))return 3;
        if(!strcmp(name,"RemainsFire"))return 4;
        if(!strcmp(name,"RemainsWind"))return 5;
        if(!strcmp(name,"RemainsElectric"))return 6;
        return 2;
    }
    return 0;
}
static void observeInteriorScene(uintptr_t map,uintptr_t dest) {
    if(!enabled||!slateWanted.load()||!verified||!map||!dest)return;
    char m[64]{},d[64]{};traceSafeString(map,m);traceSafeString(dest,d);
    if(!m[0])return;
    const unsigned scene=classifyInteriorScene(m,d);
    if(!scene)return;
    const unsigned previous=interiorScene.exchange(scene);
    if(scene!=previous){fullMapCancelOwner=false;frozenNoticeShown=false;frozenNoticePending=false;frozenMapTick=0;interiorMenuTick=0;retainedMenuButton=0;}
    if(scene>=2&&scene!=previous)interiorNotice=scene;
    else if(scene==1)interiorNotice=0;
}
static void interiorLabel(unsigned scene,char* out,size_t size) {
    if(scene>=1000)snprintf(out,size,"Shrine %03u",scene-1000);
    else snprintf(out,size,"%s",scene==1?"Hyrule":scene==2?"Dungeon":scene==3?"Vah Ruta":scene==4?"Vah Rudania":scene==5?"Vah Medoh":scene==6?"Vah Naboris":"Scene unknown");
}
static void reportInteriorMap() {
    const auto ui=inspectUI();const auto now=uint32_t(OSGetTime());
    const auto source=gameplaySourceTick.load(),draw=touchMapTick.load(),mirror=menuCopyTick.load();
    char label[48]{},msg[164]{};interiorLabel(interiorScene.load(),label,sizeof label);
    snprintf(msg,sizeof msg,"Slate %s: mode %s%u, source %s, draw %s, mirror %s, retained %s, frozen %s",label,ui.modeOK?"":"?",ui.mapMode,
        source&&now-source<=uint32_t(OSMillisecondsToTicks(150))?"yes":"no",
        draw&&now-draw<=uint32_t(OSMillisecondsToTicks(150))?"yes":"no",
        mirror&&now-mirror<=uint32_t(OSMillisecondsToTicks(150))?"yes":"no",
        hdFrameValid.load()?"yes":"no",frozenMapTick.load()?"yes":"no");
    debugNote(msg,5.0f);
}
// Compare native text/label panes on the two existing map layouts, once per
// armed mode. No mutation, text rendering or per-frame traversal.
static void copyPaneName(char (&out)[25],uintptr_t pane);
struct NativeLabelPane { uintptr_t pane,parent,vt; unsigned attrs,mask; char name[25]; uint32_t tail[12]; };
struct NativeLabelLayer { unsigned captured,visited,count; NativeLabelPane panes[32]; };
static NativeLabelLayer nativeLabelLayers[2]{};
static void walkNativeLabels(uintptr_t pane,uintptr_t parent,NativeLabelLayer& layer,unsigned depth) {
    if(!dataPtr(pane)||depth>10||layer.visited>=384)return;
    if(parent&&readPtr(pane+0x0c)!=parent)return;
    ++layer.visited;
    char name[25]{};copyPaneName(name,pane);
    if(layer.count<32&&(!strncmp(name,"T_",2)||strstr(name,"Name")||strstr(name,"Label")||strstr(name,"Location"))) {
        auto& row=layer.panes[layer.count++];row.pane=pane;row.parent=parent;row.vt=readPtr(pane+8);
        strncpy(row.name,name,sizeof row.name-1);readWord(pane+0x44,row.attrs);
        // Known pane sample extent. Raw evidence only, not text-box ABI.
        if(!strncmp(name,"T_",2))for(unsigned i=0;i<12;++i)
            if(readWord(pane+0x90+i*4,row.tail[i]))row.mask|=1u<<i;
    }
    uint32_t count=0;if(!readWord(pane+0x10,count)||count>128)return;
    auto child=readPtr(pane+0x14);
    for(unsigned i=0;i<count&&child&&layer.visited<384;++i) {
        if(readPtr(child+0x0c)!=pane)break;
        const auto next=readPtr(child);walkNativeLabels(child,pane,layer,depth+1);
        if(next==child)break;child=next;
    }
}
static void captureNativeLabels(const UI& ui) {
    if(!ui.modeOK||ui.mapMode>1||!ui.icon.nameOK)return;
    auto& layer=nativeLabelLayers[ui.mapMode];if(layer.captured)return;
    const auto cut=readPtr(ui.icon.ptr+0x0c);
    if(!cut)return;
    layer.captured=1;walkNativeLabels(cut,0,layer,0);
}
// Called with travelTraceGate held; raw words are diagnostic and not a
// claim about the semantic layout of AppMap's selected-marker fields.
static void captureTravelScreen(const UI& ui,unsigned kind,uint32_t now) {
    if(travelSnapshotCount>=travelSnapshotMax||!ui.modeOK||!ui.map.nameOK||!ui.icon.nameOK||
       !dataPtr(ui.screen)||!ui.mapManager)return;
    captureNativeLabels(ui);
    auto& snap=travelSnapshots[travelSnapshotCount++];snap={};
    snap.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    snap.kind=kind;snap.mode=ui.mapMode;snap.screen=unsigned(ui.screen);snap.mapManager=unsigned(ui.mapManager);
    snap.screenVt=unsigned(readPtr(ui.screen+0x0c));
    for(unsigned i=0;i<travelScreenWords;++i) {
        if(readWord(ui.screen+0x1b00+4*i,snap.words[i]))snap.mask[i/32]|=1u<<(i%32);
    }
    if(snap.screenVt)for(unsigned i=0;i<24;++i)
        if(readWord(snap.screenVt+4*i,snap.vtableWords[i]))snap.vtableMask|=1u<<i;
    // Manager +0x640 is a documented field; screen starts at its verified
    // object address. These are raw comparisons, not assumed state layout.
    if(dataPtr(ui.mapManager))for(unsigned i=0;i<travelMapMgrWords;++i)
        if(readWord(ui.mapManager+4*i,snap.managerWords[i]))snap.managerMask[i/32]|=1u<<(i%32);
    for(unsigned i=0;i<travelScreenHeadWords;++i)
        if(readWord(ui.screen+4*i,snap.headWords[i]))snap.headMask[i/32]|=1u<<(i%32);
}
// The event-copy routine documents these three SafeString fields within
// the 0x120-byte entry. Verify the vtable belongs to loaded RPX data;
// never call a string virtual method or alter the original entry.
static void traceEntryString(uintptr_t p,char (&out)[64]) {
    if(!dataPtr(p)||mainModule<0)return;
    uint32_t str=0,vt=0;const auto& m=modules[mainModule];
    if(!readWord(p,str)||!readWord(p+4,vt)||!inside(m.data,m.dataSize,vt,4))return;
    traceCString(str,out);
}
// Freeze the two native local-coordinate words and owner while this
// icon is actually drawn. The pane is a reusable template, not an ID.
// Second hardware-proven layout: a private icon group is at wrapper+0x80,
// wrapper+0 points to wrapper+0x28, and the exact native record is linked
// bidirectionally through wrapper+8/record+0. Require the observed wrapper
// vtable too; the shared icon layout retains the original owner/XY test.
static ShrineTouchEvidence sampleShrineTouch(uintptr_t pane,const char* name) {
    ShrineTouchEvidence e{};e.pane=pane;
    if(!verified||!dataPtr(pane)||!name||strncmp(name,"Pa_MapIcon",10)||!named(pane,name))return e;
    e.owner=readPtr(pane+0xb4);e.hintRecord=readPtr(pane+0xa8);e.hintWrapper=readPtr(pane+0xb8);
    e.parent=readPtr(pane+0xc);
    if(pane>=0x10000080u) {
        const auto wrapper=pane-0x80u;
        const auto vt=readPtr(wrapper+0x18),record=readPtr(wrapper+8);
        if(readPtr(wrapper)==wrapper+0x28u&&
           (vt==0x107221d4u||(vt&&vt==translateData(0x107221d4u)))&&
           record&&readPtr(record)==wrapper&&readPtr(record+4)) {
            e.privateWrapper=wrapper;e.privateRecord=record;
        }
    }
    uint32_t check=0;
    if(e.owner&&readWord(pane+0x1c,e.x)&&readWord(pane+0x20,e.y)&&
       readPtr(pane+0xb4)==e.owner&&readWord(pane+0x1c,check)&&check==e.x&&
       readWord(pane+0x20,check)&&check==e.y)e.valid=1;
    if(e.privateRecord)e.valid=1;
    if(!e.valid)e.reason=1;
    return e;
}
static void copyPaneName(char (&out)[25],uintptr_t pane);
// Only trust a known SafeString vtable, and only promote an unambiguous
// location key. Other strings are evidence, not a guessed place name.
static bool locationKey(const char* text) {
    return !strncmp(text,"Location_",9)&&text[9]&&strncmp(text,"Location_Dungeon",16);
}
static void inspectMarkerLabel(ShrineIdentity& marker,const char* paneName,uintptr_t leaf) {
    auto& ev=marker.labelEvidence;
    strncpy(ev.group,paneName,sizeof ev.group-1);copyPaneName(ev.leaf,leaf);
    ev.params=readPtr(marker.record+0x44);
    for(unsigned i=0;i<22;++i)if(readWord(marker.record+4*i,ev.record[i]))ev.recordMask|=1u<<i;
    if(ev.params)for(unsigned i=0;i<8;++i)if(readWord(ev.params+4*i,ev.param[i]))ev.paramMask|=1u<<i;
    ev.source=marker.nativeLabel[0]&&!strchr(marker.nativeLabel,'#')?1:0;
    const uintptr_t knownVt=0x10765B10u,reloc=translateData(knownVt);
    char alternate[64]{};bool ambiguous=false;
    for(unsigned area=0;area<2;++area) {
        const uint32_t* words=area?ev.param:ev.record;
        const unsigned count=area?8:22,mask=area?ev.paramMask:ev.recordMask;
        for(unsigned i=0;i+1<count;++i) {
            if((mask&(3u<<i))!=(3u<<i))continue;
            const uint32_t vt=words[i+1];
            if(!vt||(vt!=knownVt&&(!reloc||vt!=reloc)&&vt!=safeStringVtable&&vt!=translateData(safeStringVtable)))continue;
            char key[64]{};if(!traceCString(words[i],key)||!key[0])continue;
            if(ev.count<8){auto& k=ev.keys[ev.count++];k.offset=i*4;k.area=area;strncpy(k.text,key,sizeof k.text-1);}
            if(!area&&i!=0x4c/4&&locationKey(key)) {
                if(alternate[0]&&strcmp(alternate,key))ambiguous=true;
                else strncpy(alternate,key,sizeof alternate-1);
            }
        }
    }
    if(!ev.source&&!marker.valid&&alternate[0]&&!ambiguous) {
        snprintf(marker.nativeLabel,sizeof marker.nativeLabel,"%s",alternate);ev.source=2;
    }
    if(!ev.source&&!marker.valid) {
        const char* label=shopLabel(ev.leaf);
        if(!label||!strcmp(label,"Shop"))label=shopLabel(paneName);
        if(label){snprintf(marker.nativeLabel,sizeof marker.nativeLabel,"%s #%u",label,marker.index);ev.source=3;}
    }
}
// One bounded pool traversal per completed touch. The private record
// must also be a live member of the native pool. For non-shrine map icons,
// use the verified native key when available, otherwise a unique pool index.
static bool resolveMarkerIdentity(uintptr_t mgr,ShrineTouchEvidence& e,const char* paneName,ShrineIdentity& out) {
    out={};
    if(!verified||!dataPtr(mgr)||!e.valid){e.reason=e.reason?e.reason:1;return false;}
    const bool shrine=!strncmp(paneName,"Pa_MapIconDungeon_",18);
    uint32_t n=0,cap=0,base=0,w=0;
    if(!readWord(mgr+0x1ec,n)||!readWord(mgr+0x1f0,cap)||!readWord(mgr+0x1f4,base)||
       !n||n>4096||cap<n||cap>4096||!dataPtr(base)||!readWord(base,w)||!readWord(base+4*(n-1),w)){e.reason=2;return false;}
    ShrineIdentity found{};bool privateMatch=false;
    for(unsigned i=0;i<n;++i) {
        const auto record=readPtr(base+4*i);
        if(!record)continue;
        const auto owner=readPtr(record+4);
        const bool privateLink=e.privateRecord==record&&e.privateWrapper&&readPtr(record)==e.privateWrapper&&
            readPtr(e.privateWrapper+8)==record&&owner;
        bool sharedLink=false;
        if(owner&&owner==e.owner) {
            ++e.ownerMatches;uint32_t rx=0,ry=0;
            if(readWord(record+0x24,rx)&&readWord(record+0x28,ry)&&rx==e.x&&ry==e.y){++e.xyMatches;sharedLink=true;}
        }
        if(!privateLink&&!sharedLink)continue;
        uint32_t id=0,flags=0,type=0,actionClass=0;
        if(!readWord(record+0x2c,flags))continue;
        const bool travelFields=readWord(record+0x54,id)&&readWord(record+0xc,type)&&readWord(record+0x14,actionClass);
        char name[64]{};traceEntryString(record+0x4c,name);
        if(shrine) {
            if(!readWord(record+0x54,id)||id>135)continue;
            char expected[24]{},alt[32]{};
            snprintf(expected,sizeof expected,"Dungeon%03u",id);
            snprintf(alt,sizeof alt,"Location_Dungeon%03u",id);
            if(strcmp(name,expected)&&strcmp(name,alt))continue;
        } else if(!strncmp(name,"Dungeon",7)||!strncmp(name,"Location_Dungeon",16))continue;
        ShrineIdentity candidate{};
        if(!sampleActionVector(record+0x18,candidate.world,3)||
           candidate.world[0]<-5000.0f||candidate.world[0]>=5000.0f||
           candidate.world[2]<-4000.0f||candidate.world[2]>=4000.0f)continue;
        const auto vt=readPtr(record+0x3c);if(!vt)continue;
        if(found.markerValid&&found.record!=record){e.reason=4;return false;}
        candidate.markerValid=1;candidate.valid=shrine;candidate.id=id;candidate.index=i;candidate.flags=flags;
        candidate.record=record;candidate.owner=owner;candidate.vtable=vt;
        candidate.recordType=type;candidate.actionClass=actionClass;
        strncpy(candidate.rawKey,name,sizeof candidate.rawKey-1);
        // Category is not eligibility. The verified native confirm code
        // checks bit 0x200 and the record predicate itself; only permit its
        // common travel dialog path, not special action classes.
        candidate.travelCandidate=shrine?(travelFields&&type==2u&&commonNativeTravelClass(actionClass)):
            (travelFields&&(flags&0x200u)&&commonNativeTravelClass(actionClass));
        if(name[0])snprintf(candidate.nativeLabel,sizeof candidate.nativeLabel,"%s",name);
        else snprintf(candidate.nativeLabel,sizeof candidate.nativeLabel,"%s #%u",selectionLabel(paneName),i);
        if(shrine) {
            const unsigned col=unsigned((candidate.world[0]+5000.0f)/1000.0f);
            const unsigned row=unsigned((candidate.world[2]+4000.0f)/1000.0f)+1;
            if(col>=10||row<1||row>8)continue;
            snprintf(candidate.map,sizeof candidate.map,"MainField/%c-%u",'A'+int(col),row);
            snprintf(candidate.spawn,sizeof candidate.spawn,"StartPos_CDungeon%03u",id);
        }
        found=candidate;privateMatch=privateLink;
    }
    if(!found.markerValid){e.reason=3;return false;}
    if(readPtr(mgr+0x1f4)!=base||readPtr(base+4*found.index)!=found.record||
       readPtr(found.record+4)!=found.owner||
       (privateMatch?(readPtr(found.record)!=e.privateWrapper||readPtr(e.privateWrapper+8)!=found.record):
        (!readWord(found.record+0x24,w)||w!=e.x||!readWord(found.record+0x28,w)||w!=e.y))||
       (shrine&&(!readWord(found.record+0x54,w)||w!=found.id))){e.reason=5;return false;}
    e.reason=privateMatch?7:6;out=found;return true;
}
static void capturePending(unsigned kind,uint32_t now) {
    if(pendingCount>=pendingMax||mainModule<0)return;
    const auto root=translateData(travelStateGlobal);
    const auto mgr=root?readPtr(root):0;
    if(!mgr)return;
    auto& row=pendingStates[pendingCount++];row={};
    row.kind=kind;row.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    row.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));row.manager=mgr;
    for(unsigned i=0;i<pendingWords;++i)
        if(readWord(mgr+pendingOffsets[i],row.words[i]))row.mask|=1u<<i;
    if((row.mask&0x180u)==0x180u) {
        traceCString(row.words[7],row.map);traceCString(row.words[8],row.spawn);
    }
}
static unsigned warpLink(uintptr_t pc) {
    if(mainModule<0)return 0;
    const auto& m=modules[mainModule];
    return inside(m.text,m.textSize,pc,4)?unsigned(pc-m.text+0x02000000u):0;
}
static bool warpStackLink(uintptr_t sp,uintptr_t& next) {
    next=0;
    uint32_t p=0;
    if(!dataPtr(sp)||(sp&7u)||!readWord(sp,p)||!dataPtr(p)||(p&7u)||
       p<=sp||p-sp>0x4000u)return false;
    next=p;return true;
}
static bool hdOwner() {
    const auto tid=markerOwner.load(std::memory_order_relaxed);
    return tid&&tid==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
// One completed native terrain pass per manual zoom level. Read existing
// texture descriptors only; no sampler changes, texture copies or new hooks.
struct TerrainDetailSample {
    unsigned w,h,mips,first,views,format,caller,calls;
    unsigned image,desc,bytes,pane,stackCount,stack[8];
};
struct TerrainDetailFrame {
    unsigned terrainCalls,targetCalls,terrainCount,targetCount;
    TerrainDetailSample terrain[4],target[4];
};
static TerrainDetailFrame terrainDetailFrame{},terrainDetailLevels[4]{};
static std::atomic<bool> terrainDetailReady[4]{};
static int terrainDetailLevel=-1; // native map render owner only
static uint32_t terrainDetailZoom=0;
static void beginTerrainDetail() {
    terrainDetailLevel=-1;
    if(!hdRequested.load()||!markerFrame.eligible||interiorScene.load()>=2)return;
    const int z=zoomExpected.load();
    if(z<0||z>3||terrainDetailReady[z].load(std::memory_order_acquire))return;
    const auto tick=nativeZoomRefreshTick.load(),now=uint32_t(OSGetTime());
    if(!tick||now-tick<uint32_t(OSMillisecondsToTicks(900))||
       now-tick>uint32_t(OSMillisecondsToTicks(8000)))return;
    terrainDetailFrame={};terrainDetailZoom=tick;terrainDetailLevel=z;
}
static void terrainDetailRecord(TerrainDetailSample (&rows)[4],unsigned& count,
                                const GX2Texture& t,uintptr_t caller,uintptr_t frame) {
    const auto& x=t.surface;
    TerrainDetailSample sample{};
    sample.w=x.width;sample.h=x.height;sample.mips=x.mipLevels;sample.first=t.viewFirstMip;sample.views=t.viewNumMips;
    sample.format=unsigned(x.format);sample.caller=warpLink(caller);sample.calls=1;
    sample.image=unsigned(reinterpret_cast<uintptr_t>(x.image));sample.desc=unsigned(reinterpret_cast<uintptr_t>(&t));
    sample.bytes=x.imageSize;sample.pane=unsigned(markerFrame.current);
    for(unsigned i=0;i<count;++i){auto& r=rows[i];
        if(r.w==sample.w&&r.h==sample.h&&r.mips==sample.mips&&r.first==sample.first&&
           r.views==sample.views&&r.format==sample.format&&r.caller==sample.caller){++r.calls;return;}}
    if(count<4){
        if(sample.caller)sample.stack[sample.stackCount++]=sample.caller;
        uintptr_t sp=0;uint32_t lr=0;
        if(warpStackLink(frame,sp)&&readWord(sp+4,lr)&&lr==caller){
            while(sample.stackCount<8){uintptr_t next=0;
                if(!warpStackLink(sp,next)||!readWord(next+4,lr))break;
                const auto link=warpLink(lr);if(!link)break;
                sample.stack[sample.stackCount++]=link;sp=next;
            }
        }
        rows[count++]=sample;
    }
}
static void observeTerrainDetail(const GX2Texture* t,unsigned unit,uintptr_t caller,uintptr_t frame) {
    if(terrainDetailLevel<0||!hdBound||!hdOwner()||unit||!t||!t->surface.image||
       reinterpret_cast<uintptr_t>(t->surface.image)==hdFrameSource||
       terrainDetailFrame.targetCalls>=128)return;
    auto& f=terrainDetailFrame;++f.targetCalls;
    terrainDetailRecord(f.target,f.targetCount,*t,caller,frame);
    if(!markerFrame.relocating&&(markerFrame.terrainScope||markerFrame.current==markerFrame.map)){
        ++f.terrainCalls;terrainDetailRecord(f.terrain,f.terrainCount,*t,caller,frame);
    }
}
static void finishTerrainDetail() {
    const int z=terrainDetailLevel;terrainDetailLevel=-1;
    if(z<0||z>3||!hdFrameSource||hdBound||hdPendingSource||!hdFrameValid.load()||
       zoomExpected.load()!=z||nativeZoomRefreshTick.load()!=terrainDetailZoom)return;
    terrainDetailLevels[z]=terrainDetailFrame;
    terrainDetailReady[z].store(true,std::memory_order_release);
}
static void hdBeginFrame() {
    beginTerrainDetail();
    hdBound=hdVP=hdSC=hdFault=false;hdFrameSource=hdPendingSource=0;hdCacheMask=0;
    // One tier per complete native TV layout, including all terrain/marker rebinds.
    hdFrameTier=0;
    if(!hdRequested||!markerFrame.eligible)hdReadySource=0;
}
static void hdEndFrame() {
    finishTerrainDetail();
    if(hdBound){hdBound=false;hdReadySource=0;hdRequested=false;hdMessage=3;}
    if(hdPendingSource){hdPendingSource=0;hdReadySource=0;}
}
static bool hdStockSurface(const GX2Surface& x) {
    return x.width==192&&x.height==192&&x.depth==1&&x.mipLevels==1&&
        unsigned(x.format)==0x19&&unsigned(x.aa)==0&&unsigned(x.tileMode)==4&&
        x.pitch==192&&x.imageSize==0x24000u&&x.image;
}
static bool hdAllocate(unsigned tier,const GX2ColorBuffer* b,const GX2Texture& t) {
    if(tier>=hdTierCount)return false;
    auto& target=hdTargets[tier];auto& allocation=target.allocation;const auto size=hdSizes[tier];
    if(target.allocated)return true;
    if(target.failed&&tier)return false;
    allocation=b->surface;
    allocation.width=size.width;allocation.height=size.height;allocation.pitch=0;
    allocation.image=nullptr;allocation.imageSize=0;allocation.mipmaps=nullptr;allocation.mipmapSize=0;
    allocation.use=GX2SurfaceUse(3);
    const auto flags=GX2RResourceFlags(GX2R_RESOURCE_BIND_TEXTURE|GX2R_RESOURCE_BIND_COLOR_BUFFER|
        GX2R_RESOURCE_USAGE_GPU_READ|GX2R_RESOURCE_USAGE_GPU_WRITE|GX2R_RESOURCE_USAGE_CPU_WRITE);
    if(!GX2RCreateSurface(&allocation,flags)){target.failed=true;allocation={};return false;}
    if(!allocation.image||allocation.width!=size.width||allocation.height!=size.height||
       allocation.pitch<size.width||allocation.imageSize<size.width*size.height*4u||
       unsigned(allocation.tileMode)!=4||!allocation.alignment||
       (reinterpret_cast<uintptr_t>(allocation.image)&(allocation.alignment-1))) {
        GX2RDestroySurfaceEx(&allocation,GX2R_RESOURCE_BIND_NONE);allocation={};target.failed=true;return false;
    }
    target.color=*b;target.color.surface=allocation;target.color.surface.use=GX2SurfaceUse(2);
    target.texture=t;target.texture.surface=allocation;target.texture.surface.use=GX2SurfaceUse(1);
    GX2InitColorBufferRegs(&target.color);GX2InitTextureRegs(&target.texture);
    memset(allocation.image,0,allocation.imageSize);DCFlushRange(allocation.image,allocation.imageSize);
    target.allocated=true;target.failed=false;return true;
}
static const GX2ColorBuffer* hdChooseColor(const GX2ColorBuffer* b,unsigned slot,uintptr_t caller) {
    if(!hdOwner()||!b||slot)return b;
    const auto image=reinterpret_cast<uintptr_t>(b->surface.image);
    const bool sameMap=hdFrameSource&&image==hdFrameSource&&hdStockSurface(b->surface)&&
        !b->viewMip&&!b->viewFirstSlice&&b->viewNumSlices==1&&!b->aaBuffer&&!b->aaSize;
    // A repeated native bind of the identical stock map is not the end of
    // its composite. Preserve the selected target and already mapped viewport.
    if(hdBound&&sameMap)return &hdTargets[hdFrameTier].color;
    if(hdBound) {
        // The next native target bind ends the map render. Its original
        // dimensions and state forwarding remain untouched.
        hdBound=false;
        if(hdVP&&hdSC&&!hdFault) {
            // Wait until the first known source bind; native cache operations
            // may already provide the entire handoff after the target switch.
            hdPendingSource=hdFrameSource;hdCacheMask=0;
        } else {hdReadySource=0;hdRequested=false;hdMessage=3;}
    }
    // Preserve the plugin-owned outdoor allocation, never the scene-owned texture.
    // A real interior source can still use the original native stock target.
    if(interiorScene.load()>=2||!hdRequested||!markerFrame.eligible||markerFrame.sourceImage!=image||
       (warpLink(caller)!=0x03A7701Cu&&!(sameMap&&hdPendingSource==image))||!hdStockSurface(b->surface)||
       !hdStockSurface(sourceDesc.surface)||sourceDesc.surface.image!=b->surface.image||
       b->viewMip||b->viewFirstSlice||b->viewNumSlices!=1||b->aaBuffer||b->aaSize||
       sourceDesc.compMap!=0x00010205u)return b;
    const unsigned tier=0;
    if(!hdAllocate(tier,b,sourceDesc)){hdRequested=false;hdReadySource=0;hdMessage=2;return b;}
    hdFrameTier=tier;hdFrameValid=false;
    hdFrameSource=image;hdPendingSource=0;hdCacheMask=0;hdBound=true;hdVP=hdSC=hdFault=false;
    return &hdTargets[hdFrameTier].color;
}
static bool hdViewport(float& x,float& y,float& w,float& h,float n,float z,uintptr_t caller) {
    if(!hdOwner()||!hdBound)return false;
    const auto size=hdSizes[hdFrameTier];
    if(x==0&&y==0&&n==0&&z==1){
        if(w==size.width&&h==size.height){hdVP=true;return false;}
        // A native full-map viewport is equivalent regardless of which layer
        // submits it, but only inside the already signature-verified target.
        if(w==192&&h==192&&(warpLink(caller)||hdVP)){
            hdVP=true;w=float(size.width);h=float(size.height);return true;
        }
    }
    if(warpLink(caller))hdFault=true;
    return false;
}
static bool hdScissor(uint32_t& x,uint32_t& y,uint32_t& w,uint32_t& h,uintptr_t caller) {
    if(!hdOwner()||!hdBound)return false;
    const auto size=hdSizes[hdFrameTier];
    if(!x&&!y&&w==size.width&&h==size.height){hdSC=true;return false;}
    if(!x&&!y&&w==192&&h==192&&(warpLink(caller)||hdSC)){
        hdSC=true;w=size.width;h=size.height;return true;
    }
    // Zoom may use a clipped logical rectangle after the full target state.
    // Transform only bounded, native 192-space subrects; never other targets.
    if(hdSC&&warpLink(caller)&&x<=192&&y<=192&&w<=192-x&&h<=192-y){
        const uint32_t left=x*size.width/192,top=y*size.height/192;
        const uint32_t right=w?((x+w)*size.width+191)/192:left,bottom=h?((y+h)*size.height+191)/192:top;
        x=left;y=top;w=right-left;h=bottom-top;return true;
    }
    if(warpLink(caller))hdFault=true;
    return false;
}
// Only redirect cache operations that belong to this exact map image
// after the last map draw. Never alter other surfaces or CPU cache modes.
static bool hdNativeCache(GX2InvalidateMode mode,void* buffer,uint32_t size,void*& replacement,uint32_t& bytes) {
    if(!hdRequested||!hdOwner()||hdBound||!hdPendingSource||!hdTargets[hdFrameTier].allocated||
       reinterpret_cast<uintptr_t>(buffer)!=hdPendingSource||size!=0x24000u)return false;
    const unsigned bits=unsigned(mode);
    if(bits!=hdCacheBoth&&bits!=hdCacheColor&&bits!=hdCacheTexture)return false;
    // Texture invalidation must follow color flush, not precede it.
    if(bits==hdCacheTexture&&!(hdCacheMask&hdCacheColor))return false;
    const auto& allocation=hdTargets[hdFrameTier].allocation;
    replacement=allocation.image;bytes=allocation.imageSize;
    if(bits&hdCacheColor)hdCacheMask=0;
    hdCacheMask|=bits;return true;
}
static void hdCompleteCache(const GX2Texture& t) {
    if(!hdRequested||!hdOwner()||hdBound||!hdPendingSource||
       reinterpret_cast<uintptr_t>(t.surface.image)!=hdPendingSource||
       !hdStockSurface(t.surface)||t.compMap!=0x00010205u)return;
    const unsigned nativeMask=hdCacheMask;
    if((nativeMask&hdCacheBoth)!=hdCacheBoth) {
        // Safe fallback matching the confirmed v104 cache handoff. If a
        // native color flush was already redirected, only texture is missing.
        const unsigned missing=(nativeMask&hdCacheColor)?hdCacheTexture:hdCacheBoth;
        const auto& allocation=hdTargets[hdFrameTier].allocation;
        GX2Invalidate(GX2InvalidateMode(missing),allocation.image,allocation.imageSize);
    }
    const unsigned mode=nativeMask==hdCacheBoth?1u:nativeMask?2u:3u;
    if(mode!=hdCachePrevious){hdCachePrevious=mode;hdCacheNotice=mode;}
    const bool tierChanged=hdCompletedTier.exchange(hdFrameTier)!=hdFrameTier;
    if(hdReadySource.exchange(hdPendingSource)!=hdPendingSource||tierChanged)hdMessage=1;
    hdFrameValid=true;
    hdPendingSource=0;hdCacheMask=0;
}
static const GX2Texture* hdSampling(const GX2Texture& tex) {
    if(interiorScene.load()>=2||!hdRequested.load()||hdReadySource.load()!=reinterpret_cast<uintptr_t>(tex.surface.image)||!hdStockSurface(tex.surface)||tex.compMap!=0x00010205u)return nullptr;
    const auto tier=hdCompletedTier.load();
    return tier<hdTierCount?&hdTargets[tier].texture:nullptr;
}
static bool resolutionActive() {
    return resolutionState.load(std::memory_order_relaxed)==2&&
        markerOwner.load(std::memory_order_relaxed)==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
static void startResolutionFrame() {
    if(resolutionState.load(std::memory_order_relaxed)!=1||!markerFrame.eligible||!markerFrame.sourceImage)return;
    unsigned expected=1;if(!resolutionState.compare_exchange_strong(expected,2))return;
    resolutionTrace.owner=markerOwner.load();resolutionTrace.source=markerFrame.sourceImage;
}
static void finishResolutionFrame() {
    if(resolutionActive())resolutionState.store(3);
}
static ResolutionRow* resolutionRow(unsigned kind,uintptr_t caller,uintptr_t ptr=0) {
    if(!resolutionActive())return nullptr;
    auto& t=resolutionTrace;
    const bool essential=kind==1||kind==2||kind==10||kind==11;
    const unsigned limit=essential?48u:32u;
    if(t.count>=limit){++t.dropped;return nullptr;}
    auto& r=t.rows[t.count++];r={};r.kind=kind;r.phase=t.targetSeen;r.caller=warpLink(caller);r.ptr=unsigned(ptr);return &r;
}
static void resolutionWords(ResolutionRow& row,uintptr_t p,unsigned n) {
    if(!p)return;
    if(n>128)n=128;
    for(;row.words<n;++row.words)if(!readWord(p+4*row.words,row.data[row.words]))break;
}
static void resolutionStack(ResolutionRow& row,uintptr_t caller,uintptr_t frame) {
    if(!row.caller)return;
    row.stack[row.stackCount++]=row.caller;
    uintptr_t sp=0;uint32_t lr=0;
    if(!warpStackLink(frame,sp)||!readWord(sp+4,lr)||lr!=caller)return;
    while(row.stackCount<8) {
        uintptr_t next=0;
        if(!warpStackLink(sp,next)||!readWord(next+4,lr)||!warpLink(lr))break;
        row.stack[row.stackCount++]=warpLink(lr);sp=next;
    }
}
static void resolutionColor(const GX2ColorBuffer* b,unsigned slot,uintptr_t caller,uintptr_t frame) {
    if(!resolutionActive()||!b||slot)return;
    const auto& surf=b->surface;
    auto& tr=resolutionTrace;
    const uintptr_t image=reinterpret_cast<uintptr_t>(surf.image);
    const bool match=image==tr.source&&surf.width==192&&surf.height==192;
    const bool leaving=tr.bound&&!match;
    tr.bound=match;
    if(!match&&!leaving)return;
    if(match){++tr.targetSeen;tr.color=*b;}
    auto* r=resolutionRow(1,caller,reinterpret_cast<uintptr_t>(b));if(!r)return;
    r->w=surf.width;r->h=surf.height;r->image=unsigned(image);
    if(match)resolutionStack(*r,caller,frame);
    resolutionWords(*r,reinterpret_cast<uintptr_t>(b),sizeof(GX2ColorBuffer)/4);
}
static void resolutionTexture(const GX2Texture* t,unsigned unit,uintptr_t caller) {
    if(!resolutionActive()||!t||unit)return;
    auto& tr=resolutionTrace;
    const auto image=reinterpret_cast<uintptr_t>(t->surface.image);
    const bool source=image==tr.source&&t->surface.width==192&&t->surface.height==192;
    const bool terrain=tr.bound&&!source&&tr.terrainTextures<6;
    if(!source&&!terrain)return;
    if(source){if(tr.sourceSeen++)return;tr.texture=*t;}
    else ++tr.terrainTextures;
    if(auto* r=resolutionRow(source?2:3,caller,reinterpret_cast<uintptr_t>(t))) {
        r->w=t->surface.width;r->h=t->surface.height;r->image=unsigned(image);
        resolutionWords(*r,reinterpret_cast<uintptr_t>(t),sizeof(GX2Texture)/4);
    }
}
static void resolutionViewport(float x,float y,float w,float h,float n,float z,uintptr_t caller) {
    if(!resolutionActive()||!resolutionTrace.bound||!warpLink(caller))return;
    if(auto* r=resolutionRow(4,caller)){const float v[]={x,y,w,h,n,z};memcpy(r->data,v,sizeof v);r->words=6;}
}
static void resolutionScissor(uint32_t x,uint32_t y,uint32_t w,uint32_t h,uintptr_t caller) {
    if(!resolutionActive()||!resolutionTrace.bound||!warpLink(caller))return;
    if(auto* r=resolutionRow(5,caller)){r->data[0]=x;r->data[1]=y;r->data[2]=w;r->data[3]=h;r->words=4;}
}
static void resolutionList(const void* list,uint32_t bytes,uintptr_t caller,bool direct) {
    if(!resolutionActive()||!resolutionTrace.bound||!list||!bytes||resolutionTrace.lists>=6)return;
    // Context and target setup lists, not every icon/terrain picture list.
    if(resolutionTrace.targetSeen&&markerFrame.target.image!=resolutionTrace.source)return;
    if(auto* r=resolutionRow(direct?8:7,caller,reinterpret_cast<uintptr_t>(list))) {
        ++resolutionTrace.lists;r->w=bytes;resolutionWords(*r,reinterpret_cast<uintptr_t>(list),bytes/4);
    }
}
static void resolutionDepth(const GX2DepthBuffer* b,uintptr_t caller) {
    if(!resolutionActive()||(!resolutionTrace.bound&&(!b||b->surface.width!=192||b->surface.height!=192)))return;
    if(auto* r=resolutionRow(9,caller,reinterpret_cast<uintptr_t>(b)))if(b) {
        r->w=b->surface.width;r->h=b->surface.height;r->image=unsigned(reinterpret_cast<uintptr_t>(b->surface.image));
        resolutionWords(*r,reinterpret_cast<uintptr_t>(b),sizeof(GX2DepthBuffer)/4);
    }
}
static void resolutionClear(const GX2ColorBuffer* b,const GX2DepthBuffer* d,uintptr_t caller,unsigned kind,uintptr_t frame) {
    if(!resolutionActive()||!b||reinterpret_cast<uintptr_t>(b->surface.image)!=resolutionTrace.source)return;
    if(auto* r=resolutionRow(kind,caller,reinterpret_cast<uintptr_t>(b))) {
        r->w=b->surface.width;r->h=b->surface.height;r->image=unsigned(resolutionTrace.source);
        r->data[0]=unsigned(reinterpret_cast<uintptr_t>(d));r->words=1;
        resolutionStack(*r,caller,frame);
    }
}
// Read only the live singleton's small known state block. The dispatch
// observer is a fast filter while armed, never a marker enumeration.
static void sampleRouteState(uintptr_t self,RouteStateSample& out) {
    out={};
    for(unsigned k=0;k<pendingWords;++k)
        if(readWord(self+pendingOffsets[k],out.words[k]))out.mask|=1u<<k;
    if((out.mask&0x180u)==0x180u) {
        traceCString(out.words[7],out.map);traceCString(out.words[8],out.spawn);
    }
}
static RouteToken beginRouteCapture(unsigned kind,uintptr_t caller,uintptr_t self,uintptr_t hookFrame) {
    RouteToken token{};
    if(kind>=2||travelTraceState.load(std::memory_order_relaxed)!=1||travelTraceGate.test_and_set())return token;
    struct Unlock {~Unlock(){travelTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||!verified||!dataPtr(self)||!warpLink(caller))return token;
    const auto root=translateData(travelStateGlobal);
    if(!root||readPtr(root)!=self)return token;
    ++routeCalls[kind];
    if(kind==0)captureProducerFinal(caller,self);
    // Only record dispatch frames with a queued destination or state 4.
    // Reserve most rows for actual pointer payloads, even during a long
    // native transition with empty destination fields.
    uint32_t state=0,map=0,spawn=0;
    if(!readWord(self+0x40808u,state)||!readWord(self+0x40c70u,map)||!readWord(self+0x40c74u,spawn))return token;
    const bool payload=map&&spawn;
    if(kind==1&&state!=4&&!payload)return token;
    if(!payload&&routeEmpty[kind]>=4)return token;
    if(routeCount>=routeRowMax||routeKept[kind]>=routeRowMax/2){++routeDropped;return token;}
    if(!payload)++routeEmpty[kind];
    token={routeCount,routeEpoch,1};
    auto& r=routeRows[routeCount++];r={};++routeKept[kind];
    r.ms=uint32_t(OSTicksToMilliseconds(uint32_t(OSGetTime())-travelTraceStart));
    r.kind=kind;r.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    r.caller=warpLink(caller);r.manager=unsigned(self);
    sampleRouteState(self,r.before);
    r.frames[r.frameCount++]=r.caller;
    uintptr_t sp=0;uint32_t saved=0;
    if(warpStackLink(hookFrame,sp)&&readWord(sp+4,saved)&&saved==caller) {
        r.trust=1;
        while(r.frameCount<routeFrames) {
            uintptr_t next=0;
            if(!warpStackLink(sp,next)||!readWord(next+4,saved)||!warpLink(saved))break;
            r.frames[r.frameCount++]=warpLink(saved);sp=next;
        }
    }
    return token;
}
static void endRouteCapture(RouteToken token,uintptr_t self,unsigned result) {
    if(!token.valid||travelTraceState.load(std::memory_order_relaxed)!=1||travelTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){travelTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||token.epoch!=routeEpoch||token.index>=routeCount)return;
    auto& r=routeRows[token.index];
    const auto root=translateData(travelStateGlobal);
    if(!root||readPtr(root)!=self||r.manager!=self||
        r.thread!=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread())))return;
    sampleRouteState(self,r.after);r.afterValid=1;r.result=result;
}
// Snapshot a bounded receiver chain only inside the proven native producer.
// Do not traverse unrelated UI objects on this native callback thread.
static void sampleProducerObject(uintptr_t self,ProducerObject& o) {
    o={};o.self=self;
    if(!dataPtr(self))return;
    for(unsigned i=0;i<16;++i)if(readWord(self+4*i,o.head[i]))o.selfMask|=1u<<i;
    if(readWord(self+0x230,o.gateWord))o.mask|=1u;
    o.wrapper=readPtr(self+0x2a8);
    if(o.wrapper) {
        for(unsigned i=0;i<8;++i)if(readWord(o.wrapper+4*i,o.wrapperWords[i]))o.wrapperMask|=1u<<i;
        o.record=readPtr(o.wrapper+8);
    }
    if(!o.record)return;
    for(unsigned i=0;i<24;++i)if(readWord(o.record+4*i,o.recordWords[i]))o.recordMask|=1u<<i;
    o.owner=readPtr(o.record+4);o.vt=readPtr(o.record+0x3c);o.params=readPtr(o.record+0x44);
    if(readWord(o.record+0xc,o.type))o.mask|=2u;
    if(readWord(o.record+0x10,o.mode))o.mask|=4u;
    if(readWord(o.record+0x54,o.id))o.mask|=8u;
    traceEntryString(o.record+0x4c,o.name);
    if(o.params) {
        if(readWord(o.params+0x18,o.mapPtr)){o.mask|=16u;traceCString(o.mapPtr,o.map);}
        if(readWord(o.params+0x1c,o.spawnPtr)){o.mask|=32u;traceCString(o.spawnPtr,o.spawn);}
    }
    const auto& id=travelSelectedShrine;
    o.recordMatch=id.valid&&o.record==id.record;
    o.ownerMatch=id.valid&&o.owner==id.owner;
    o.vtMatch=id.valid&&o.vt==id.vtable;
}
// 03605C54(screen,1,0) is the observed native indexed collection getter.
// Reproduce only its bounded read-only lookup, after checking the entry
// and tail signatures. No native function call or selection write.
static uintptr_t readMapReceiver(uintptr_t screen) {
    const auto entry=translateText(0x03605c54u),tail=translateText(0x03605cd4u),call=translateText(0x02f68284u);
    static constexpr uint32_t head[]={0x7C6A1B78u,0x800A0164u,0x7C040040u,0x40800018u,0x818A0168u,0x5489103Au,0x7CCC482Eu,0x7C062800u};
    static constexpr uint32_t end[]={0x38600000u,0x7C004040u,0x4C800020u,0x80EA0160u,0x5406103Au,0x7C66382Eu,0x4E800020u};
    uint32_t w=0;if(!entry||!tail||!call||!readWord(call,w)||w!=0x4869D9D1u)return 0;
    for(unsigned i=0;i<8;++i)if(!readWord(entry+4*i,w)||w!=head[i])return 0;
    for(unsigned i=0;i<7;++i)if(!readWord(tail+4*i,w)||w!=end[i])return 0;
    uint32_t groups=0,total=0,first=0,second=0;
    const auto counts=readPtr(screen+0x168),array=readPtr(screen+0x160);
    if(!counts||!array||!readWord(screen+0x164,groups)||groups<2||groups>64||
       !readWord(screen+0x158,total)||!total||total>256||!readWord(counts,first)||
       !readWord(counts+4,second)||!second||first>=total||second>total-first)return 0;
    return readPtr(array+4*first);
}
// Input-thread snapshots only: one arm and bounded ordinary A edges.
// Record registry pointers, not a marker enumeration or dereference of slots.
static void captureSelectionContext(const UI& ui,unsigned kind,uint32_t now) {
    if(selectionContextCount>=selectionContextMax||!ui.modeOK||!ui.icon.nameOK||!ui.map.nameOK)return;
    auto& c=selectionContexts[selectionContextCount++];c={};
    c.ms=unsigned(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    c.kind=kind;c.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    c.mode=ui.mapMode;c.modeOK=ui.modeOK;c.manager=ui.manager;c.screen=ui.screen;c.mapManager=ui.mapManager;
    c.receiver=readMapReceiver(ui.screen);
    static constexpr unsigned receiverOffsets[]={0xc,0x1f4,0x1fc,0x230,0x2a4,0x2a8,0x2ac,0x2b0};
    if(c.receiver)for(unsigned i=0;i<8;++i)if(readWord(c.receiver+receiverOffsets[i],c.receiverWords[i]))c.receiverMask|=1u<<i;
    static constexpr unsigned offsets[]={0xc,0x10,0x230,0x2a8,0x21ac,0x216c,0x2170,0x2ac};
    for(unsigned i=0;i<8;++i)if(readWord(ui.screen+offsets[i],c.screenWords[i]))c.screenMask|=1u<<i;
    if(ui.manager&&ui.count<=256) {
        c.array=readPtr(ui.manager+0x18);
        if(c.array){c.count=ui.count;for(unsigned i=0;i<c.count;++i)c.slots[i]=unsigned(readPtr(c.array+4*i));}
    }
}
static RouteToken beginProducerCapture(uintptr_t caller,uintptr_t self) {
    RouteToken token{};
    if(travelTraceState.load(std::memory_order_relaxed)!=1||warpLink(caller)!=producerCaller+4||
       travelTraceGate.test_and_set())return token;
    struct Unlock {~Unlock(){travelTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||!verified||!dataPtr(self))return token;
    ++producerCalls;
    producerLiveSelf=self;producerLiveThread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    // Keep two early rows; a confirmed stock A edge unlocks remaining rows.
    // Even suppressed calls preserve live receiver context for the nested
    // finalizer observer; the sentinel is not an array index.
    token={producerMax,routeEpoch,1};
    if(producerCount>=2&&travelConfirmCount<2){++producerSuppressed;return token;}
    if(producerCount>=producerMax){++producerDropped;return token;}
    token.index=producerCount;auto& r=producerRows[producerCount++];r={};
    r.ms=unsigned(OSTicksToMilliseconds(uint32_t(OSGetTime())-travelTraceStart));
    r.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));r.caller=warpLink(caller);
    sampleProducerObject(self,r.before);
    const auto root=translateData(travelStateGlobal);
    r.managerBefore=root?readPtr(root):0;
    if(r.managerBefore)sampleRouteState(r.managerBefore,r.beforeState);
    return token;
}
static void endProducerCapture(RouteToken token,uintptr_t self,unsigned result) {
    if(!token.valid||travelTraceState.load(std::memory_order_relaxed)!=1||travelTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){travelTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||token.epoch!=routeEpoch)return;
    if(producerLiveSelf==self&&producerLiveThread==unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()))) {
        producerLiveSelf=0;producerLiveThread=0;
    }
    if(token.index>=producerCount)return;
    auto& r=producerRows[token.index];
    if(r.before.self!=self||r.thread!=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread())))return;
    // The native function clears its own gate; do not follow a potentially
    // replaced selection chain after the call. Only sample the still-live
    // global manager when its identity is unchanged.
    r.afterValid=1;r.result=result;
    const auto root=translateData(travelStateGlobal);
    r.managerAfter=root?readPtr(root):0;
    if(r.managerAfter&&r.managerAfter==r.managerBefore)sampleRouteState(r.managerAfter,r.afterState);
}
// Only the exact dynamic producer's nested finalizer, on the same native
// thread. Retain this separately even when producer entry rows are full.
static void captureProducerFinal(uintptr_t caller,uintptr_t manager) {
    const unsigned tid=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    if(producerFinalValid||warpLink(caller)!=0x02edb904u||!producerLiveSelf||producerLiveThread!=tid)return;
    auto& r=producerFinal;r={};r.ms=unsigned(OSTicksToMilliseconds(uint32_t(OSGetTime())-travelTraceStart));
    r.caller=warpLink(caller);r.thread=tid;r.managerBefore=manager;
    sampleProducerObject(producerLiveSelf,r.before);sampleRouteState(manager,r.beforeState);
    producerFinalValid=1;
    // A one-shot bounded search of already validated UI object extents,
    // only on the game thread corroborated by an ordinary stock-map A.
    bool sameInputThread=false;
    for(unsigned i=0;i<selectionContextCount;++i)if(selectionContexts[i].kind==3&&selectionContexts[i].thread==tid)sameInputThread=true;
    if(!sameInputThread)return;
    const auto ui=inspectUI();if(!ui.modeOK||!ui.icon.nameOK||!ui.map.nameOK)return;
    receiverScreen=ui.screen;receiverMapManager=ui.mapManager;
    const auto record=r.before.record,wrapper=r.before.wrapper,self=r.before.self;
    auto scan=[&](uintptr_t base,unsigned bytes,unsigned source) {
        if(!dataPtr(base))return;
        for(unsigned off=0;off<bytes;off+=4) {
            uint32_t w=0;if(!readWord(base+off,w)||!w||(w!=self&&w!=record&&w!=wrapper))continue;
            if(receiverLinkCount>=sizeof receiverLinks/sizeof receiverLinks[0]){++receiverLinksDropped;continue;}
            receiverLinks[receiverLinkCount++]={source,off,w};
        }
    };
    scan(ui.screen,0x2174,1);scan(ui.mapManager,0x644,2);
    // 02F681D0 loads its separate UI registry at this exact global.
    const auto root=translateData(0x10980850u);receiverRegistry=root?readPtr(root):0;
    uint32_t n=0;
    if(receiverRegistry&&readWord(receiverRegistry+0x14,n)&&n&&n<=256) {
        receiverRegistryCount=n;const auto arr=readPtr(receiverRegistry+0x18);
        scan(arr,4*n,3);
    }
}
static void captureWarpPath(const TravelRow& r,uintptr_t hookFrame) {
    if(warpPathCount||r.kind!=4||r.linkCaller!=0x02de0424u||strcmp(r.name,"Demo005_0")||
       !r.request||!r.entryPtr||mainModule<0)return;
    warpPathMs=r.ms;warpHookFrame=hookFrame;warpDispatchReq=r.request;warpDispatchEntry=r.entryPtr;warpNativeThread=r.thread;
    // Recover the calling frame only when its saved LR matches the
    // compiler-reported native return address. Otherwise retain the known
    // code window only; do not infer or follow a questionable chain.
    uintptr_t sp=0;uint32_t saved=0;
    if(warpStackLink(hookFrame,sp)&&readWord(sp+4,saved)&&saved==r.caller)warpPathTrust=1;
    else sp=0;
    uintptr_t lr=r.caller;
    const auto& m=modules[mainModule];
    for(unsigned k=0;k<warpPathMax&&warpLink(lr);++k) {
        auto& f=warpPath[warpPathCount++];f={};
        f.lr=lr;f.link=warpLink(lr);f.sp=sp;f.storedLR=sp?saved:0;
        const uintptr_t before=4u*warpCodeBefore;
        f.codeBase=lr>=m.text+before?lr-before:m.text;
        for(unsigned i=0;i<warpCodeWords;++i) {
            const uintptr_t at=f.codeBase+4*i;
            if(inside(m.text,m.textSize,at,4)&&readWord(at,f.code[i]))f.codeMask[i/32]|=1u<<(i%32);
        }
        if(!sp||!warpStackLink(sp,f.nextSp))break;
        const uintptr_t bytes=f.nextSp-sp;
        f.stackCount=unsigned(bytes/4);
        if(f.stackCount>warpStackWords)f.stackCount=warpStackWords;
        for(unsigned i=0;i<f.stackCount;++i)if(readWord(sp+4*i,f.stack[i]))f.stackMask[i/32]|=1u<<(i%32);
        // v89 shows this wrapper creates two SafeStrings in +8 and +16
        // before dispatch. Resolve them while the trusted frame is live.
        if(f.link==0x0307d754u&&f.stackCount>=6) {
            for(unsigned i=0;i<4;++i)warpNamedArgWords[i]=f.stack[2+i];
            traceSafeString(sp+8,warpNamedMap);traceSafeString(sp+16,warpNamedPos);
            warpNamedArgsValid=warpNamedMap[0]&&warpNamedPos[0];
        }
        if(!readWord(f.nextSp+4,saved)||!warpLink(saved)||saved==lr)break;
        sp=f.nextSp;lr=saved;
    }
}
// Verify the exact native named-travel wrapper and internal dispatch from
// the v89 hardware capture. These read-only guards are evidence for a
// later implementation, not permission to invoke anything yet.
static void captureTravelCode() {
    static constexpr uintptr_t gates[]={0x02e19614u,0x02e19634u,0x02ebcc64u,0x02e19214u,0x03047edcu,0x03089ab0u};
    if(!verified||mainModule<0)return;
    const auto& m=modules[mainModule];
    for(unsigned k=0;k<6;++k) {
        auto& g=travelGateCode[k];g={};g.link=gates[k];const auto p=translateText(g.link);
        for(unsigned i=0;p&&i<travelGateCodeWords;++i)if(inside(m.text,m.textSize,p+4*i,4)&&readWord(p+4*i,g.words[i]))g.mask[i/32]|=1u<<(i%32);
    }
    static constexpr uint32_t wrapper[]={0x7C0802A6u,0x9421FFE0u,0x93E1001Cu,0x90010024u,0x2C030000u,0x418200A8u,0x2C040000u,0x418200A0u};
    static constexpr uint32_t dispatch[]={0x9421FE70u,0xBF410178u,0x7C0802A6u,0x7C7A1B78u,0x7C9B2378u,0x90010194u,0x7CBD2B78u,0x3FE01097u};
    const auto p=translateText(namedTravelSite),q=translateText(namedDispatchSite);
    if(!p||!q)return;
    for(unsigned i=0;i<8;++i) {
        uint32_t w=0,v=0;
        if(!inside(m.text,m.textSize,p+4*i,4)||!inside(m.text,m.textSize,q+4*i,4)||
           !readWord(p+4*i,w)||!readWord(q+4*i,v)||w!=wrapper[i]||v!=dispatch[i])return;
    }
    const auto pc=translateText(0x030482b8u),inner=translateText(0x0307d750u);
    uint32_t a=0,b=0;
    if(!pc||!inner||!readWord(pc,a)||!readWord(inner,b)||a!=0x480353F5u||b!=0x4BD62BD9u)return;
    const int32_t da=int32_t(a&0x03fffffcu),db=int32_t((b&0x03fffffcu)|0xfc000000u);
    if(uintptr_t(int64_t(pc)+da)==p&&uintptr_t(int64_t(inner)+db)==q)warpNamedVerified=1;
}
static void fillMarkerRecord(MarkerProbeRecord& m,uintptr_t p,unsigned index,const char* name,unsigned id) {
    m={};m.ptr=p;m.id=id;m.index=index;strncpy(m.name,name,sizeof m.name-1);
    for(unsigned k=0;k<markerProbeWords;++k)if(readWord(p+4*k,m.words[k])) {
        m.mask|=1u<<k;
        if(markerProbePane&&m.words[k]==markerProbePane)m.links|=1;
        if(markerProbeChild&&m.words[k]==markerProbeChild)m.links|=2;
        if(markerProbeParent&&m.words[k]==markerProbeParent)m.links|=4;
        if(k==1&&markerProbeOwner&&m.words[k]==markerProbeOwner)m.links|=8;
    }
    if((m.links&8u)&&(m.mask&0x600u)==0x600u&&(markerProbePaneMask[0]&0x180u)==0x180u&&m.words[9]==markerProbePaneWords[7]&&m.words[10]==markerProbePaneWords[8])m.links|=16;
}
// v89 hardware showed a PtrArray at +0x1ec, not a two-word Buffer:
// count/capacity 2397, pointer at +0x1f4. Validate both bounds and the
// array endpoints. Retain the old layout only when independently valid.
static void captureMarkerPool(const ActionTarget& target) {
    if(!dataPtr(target.mapManager)||!target.markerPane)return;
    markerProbeMgr=target.mapManager;markerProbePane=target.markerPane;
    for(unsigned i=0;i<12;++i)if(readWord(markerProbeMgr+0x1e0+4*i,markerProbeHeader[i]))markerProbeHeaderMask|=1u<<i;
    if(dataPtr(markerProbePane)&&named(markerProbePane,target.name)) {
        for(unsigned i=0;i<48;++i)if(readWord(markerProbePane+4*i,markerProbePaneWords[i]))markerProbePaneMask[i/32]|=1u<<(i%32);
        markerProbeChild=readPtr(markerProbePane+0x14);markerProbeParent=readPtr(markerProbePane+0x0c);markerProbeOwner=readPtr(markerProbePane+0xb4);
    }
    uint32_t n=0,second=0,third=0,edge=0;
    if(!readWord(markerProbeMgr+0x1ec,n)||!readWord(markerProbeMgr+0x1f0,second)||!readWord(markerProbeMgr+0x1f4,third))return;
    markerProbePoolCount=n;
    if(n&&n<=4096&&second>=n&&second<=4096&&dataPtr(third)) {
        markerProbeCapacity=second;markerProbeArray=third;markerProbeLayout=2;
    } else if(n&&n<=4096&&dataPtr(second)) {
        markerProbeCapacity=n;markerProbeArray=second;markerProbeLayout=1;
    } else return;
    const uintptr_t ptr=markerProbeArray;
    if(!readWord(ptr,edge)||!readWord(ptr+4*(n-1),edge)){markerProbeLayout=0;return;}
    for(unsigned i=0;i<n;++i) {
        uintptr_t p=readPtr(ptr+4*i);++markerProbeScanned;
        if(!p)continue;
        char name[64]{};traceEntryString(p+0x4c,name);
        if(markerPoolSampleCount<markerPoolSampleMax)
            fillMarkerRecord(markerPoolSample[markerPoolSampleCount++],p,i,name,0xFFFFFFFFu);
        const char* digits=nullptr;
        if(!strncmp(name,"Dungeon",7))digits=name+7;
        else if(!strncmp(name,"Location_Dungeon",16))digits=name+16;
        if(!digits||digits[0]<'0'||digits[0]>'9'||digits[1]<'0'||digits[1]>'9'||
           digits[2]<'0'||digits[2]>'9'||digits[3])continue;
        const unsigned id=unsigned(digits[0]-'0')*100+unsigned(digits[1]-'0')*10+unsigned(digits[2]-'0');
        uint32_t stored=0;
        if(id>135||!readWord(p+0x54,stored)||stored!=id)continue;
        bool seen=false;for(unsigned k=0;k<markerProbeCount;++k)if(markerProbe[k].ptr==p){seen=true;break;}
        if(seen)continue;
        if(markerProbeCount>=markerProbeMax){++markerProbeOverflow;continue;}
        auto& r=markerProbe[markerProbeCount++];fillMarkerRecord(r,p,i,name,id);
        if((r.links&24u)==24u)++markerProbePointerMatches;
    }
}
static bool travelRepeatOf(const TravelRow& a,const TravelRow& b) {
    return a.kind==b.kind&&a.linkCaller==b.linkCaller&&a.thread==b.thread&&a.mode==b.mode&&a.modeOK==b.modeOK&&
        a.request==b.request&&a.mask==b.mask&&a.nestedMask==b.nestedMask&&a.tailMask==b.tailMask&&
        a.entryPtr==b.entryPtr&&!memcmp(a.args,b.args,sizeof a.args)&&!memcmp(a.words,b.words,sizeof a.words)&&
        !memcmp(a.nested,b.nested,sizeof a.nested)&&!memcmp(a.tail,b.tail,sizeof a.tail)&&
        !strcmp(a.name,b.name)&&!strcmp(a.other,b.other)&&!strcmp(a.third,b.third);
}
static void captureTravel(unsigned kind,uintptr_t caller,uintptr_t a=0,uintptr_t b=0,unsigned c=0,unsigned d=0,uintptr_t hookFrame=0) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||travelTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){travelTraceGate.clear();}} unlock;
    const uint32_t now=uint32_t(OSGetTime());
    if(travelTraceState.load()!=1||now-travelTraceStart>uint32_t(OSMillisecondsToTicks(travelMaxMs)))return;
    if(!kind||kind>=7)return;
    unsigned link=0;
    if(mainModule>=0&&inside(modules[mainModule].text,modules[mainModule].textSize,caller,4))
        link=unsigned(caller-modules[mainModule].text+0x02000000u);
    // v87 proved this one exact caller generates a request every frame,
    // both during gameplay and during the map. Keep a count, not rows.
    if(kind==1&&link==travelPollCaller){
        ++travelPollSuppressed;
        const unsigned tid=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
        for(unsigned i=0;i<8;++i)if(!travelPollThreads[i]||travelPollThreads[i]==tid) {
            travelPollThreads[i]=tid;++travelPollThreadCounts[i];
            if(travelCachedModeOK&&travelCachedMode<2)travelPollThreadModes[i]|=1u<<travelCachedMode;
            return;
        }
        ++travelPollThreadOverflow;return;
    }
    // Native callbacks may run on a different thread from VPAD. Do not
    // traverse live UI objects there; use the last input-path mode sample.
    UI ui{};
    if(kind==3) {
        ui=inspectUI();travelCachedMode=ui.mapMode;travelCachedModeOK=ui.modeOK;
        if(ui.modeOK&&ui.mapMode==1&&(a&VPAD_BUTTON_A)) {
            travelSawConfirm=true;++travelConfirmCount;travelConfirmTick=now;captureTravelScreen(ui,kind,now);captureSelectionContext(ui,kind,now);
        }
    }
    if(kind==2)travelSawScene=true;
    // Independent quotas, with room reserved until the first native A.
    // Counts sum below the global capacity, so ambient event traffic
    // cannot consume scene, warp or confirmation slots.
    static constexpr unsigned early[]={0,12,8,24,16,16,8};
    static constexpr unsigned late[]={0,32,16,24,64,64,16};
    if(travelTraceCount>=travelTraceMax||travelKindCount[kind]>=(travelSawConfirm?late[kind]:early[kind])){++travelTraceDropped;return;}
    auto& r=travelTrace[travelTraceCount];r={};
    r.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    r.lastMs=r.ms;r.repeat=1;r.kind=kind;r.caller=unsigned(caller);r.linkCaller=link;
    r.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    r.mode=travelCachedMode;r.modeOK=travelCachedModeOK;
    r.args[0]=unsigned(a);r.args[1]=unsigned(b);r.args[2]=c;r.args[3]=d;
    if(kind==1&&dataPtr(a)) {
        r.request=unsigned(a);
        for(unsigned i=0;i<12;++i)if(readWord(a+4*i,r.words[i]))r.mask|=1u<<i;
        // Native event request layout: +0c payload, +28 SafeString.
        if((r.mask&0xC00u)==0xC00u)traceSafeString(a+0x28,r.name);
        if((r.mask&8u)&&dataPtr(r.words[3])) {
            for(unsigned i=0;i<12;++i)if(readWord(r.words[3]+4*i,r.nested[i]))r.nestedMask|=1u<<i;
            traceSafeString(r.words[3],r.other);
        }
    } else if(kind==2) {
        // Preserve both raw SafeString fields even if the vtable/string
        // validation fails; never follow or write an unverified pointer.
        if(dataPtr(a))for(unsigned n=0;n<2;++n)if(readWord(a+4*n,r.words[n]))r.mask|=1u<<n;
        if(dataPtr(b))for(unsigned n=0;n<2;++n)if(readWord(b+4*n,r.nested[n]))r.nestedMask|=1u<<n;
        traceSafeString(a,r.name);traceSafeString(b,r.other);
    } else if(kind==4&&mainModule>=0&&dataPtr(a)&&dataPtr(b)) {
        // EventMgr request (mgr, request): confirm the receiver against the
        // research-documented live singleton, then observe 0x40 bytes.
        const auto& m=modules[mainModule];
        const uintptr_t root=translateData(travelMgrGlobal);
        const bool managerOK=(root&&readPtr(root)==a)||
            (inside(m.data,m.dataSize,travelMgrGlobal,4)&&readPtr(travelMgrGlobal)==a);
        if(managerOK) {
            r.request=unsigned(b);
            for(unsigned i=0;i<12;++i)if(readWord(b+4*i,r.words[i]))r.mask|=1u<<i;
            for(unsigned i=0;i<4;++i)if(readWord(b+0x30+4*i,r.tail[i]))r.tailMask|=1u<<i;
            if((r.tailMask&2u)&&dataPtr(r.tail[1])) {
                r.entryPtr=r.tail[1];
                for(unsigned i=0;i<12;++i)if(readWord(r.entryPtr+4*i,r.nested[i]))r.nestedMask|=1u<<i;
                traceEntryString(r.entryPtr+0x14,r.name);
                traceEntryString(r.entryPtr+0x60,r.other);
                traceEntryString(r.entryPtr+0xec,r.third);
            }
        }
    } else if(kind==5) {
        // Event-entry constructor's three C-string arguments, as documented.
        r.entryPtr=unsigned(a);traceCString(b,r.name);traceCString(c,r.other);traceCString(d,r.third);
    } else if(kind==6&&dataPtr(a)) {
        // Common WarpPlayer enter(this, params). Record common object
        // header only; never assume which derived action is executing.
        r.request=unsigned(a);
        for(unsigned i=0;i<12;++i)if(readWord(a+4*i,r.words[i]))r.mask|=1u<<i;
    } else if(kind==3&&ui.modeOK&&ui.map.nameOK&&ui.icon.nameOK&&ui.screen) {
        // Button timing and raw screen state, not presumed destination IDs.
        constexpr unsigned offsets[]={0xd0,0xd4,0xd8,0xdc,0x1b70,0x1bd4,0x1bd8,0x1be0,0x1c00,0x1c3c,0x216c,0x2170};
        for(unsigned i=0;i<12;++i)if(readWord(ui.screen+offsets[i],r.words[i]))r.mask|=1u<<i;
        r.request=unsigned(ui.screen);
    }
    if(kind==3||kind==2||(kind==4&&r.linkCaller==0x02de0424u&&!strcmp(r.name,"Demo005_0")))capturePending(kind,now);
    if(kind==4)captureWarpPath(r,hookFrame);
    if(kind!=3&&travelLastKind[kind]) {
        auto& prev=travelTrace[travelLastKind[kind]-1];
        if(r.ms-prev.lastMs<=250&&travelRepeatOf(r,prev)) {
            ++prev.repeat;prev.lastMs=r.ms;++travelRepeatSuppressed;return;
        }
    }
    ++travelKindCount[kind];travelLastKind[kind]=++travelTraceCount;travelLastActivity=now;
}
static void capturePanTrace(const PanInput& raw,const PanInput& rawLast,
                            const PanInput& output,const PanInput& outputLast,
                            unsigned reads,unsigned stageBefore,bool request,uintptr_t caller,bool actionPress,bool actionRelease) {
    if(panTraceState.load(std::memory_order_relaxed)!=1||panTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){panTraceGate.clear();}} unlock;
    if(panTraceState.load()!=1||panTraceCount>=panTraceMax)return;
    const uint32_t now=uint32_t(OSGetTime());
    if(now-panTraceStart>uint32_t(OSMillisecondsToTicks(30000)))return;
    const unsigned after=stockPanState.load();
    const unsigned kind=actionPress?4u:actionRelease?5u:request?1u:(std::fabs(raw.lx)>0.15f||std::fabs(raw.ly)>0.15f||
        std::fabs(rawLast.lx)>0.15f||std::fabs(rawLast.ly)>0.15f)?2u:
        (raw.lx!=output.lx||raw.ly!=output.ly||rawLast.lx!=outputLast.lx||rawLast.ly!=outputLast.ly)?3u:0u;
    if(panTraceLast&&now-panTraceLast<uint32_t(OSMillisecondsToTicks(80))&&
       kind==panTraceLastKind&&after==panTraceLastStage&&!request&&stageBefore==after)return;
    panTraceLast=now;panTraceLastKind=kind;panTraceLastStage=after;
    auto& a=panTrace[panTraceCount++];a={};
    a.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-panTraceStart)));
    a.stageBefore=stageBefore;a.stageAfter=after;a.reads=reads;a.request=request;a.caller=unsigned(caller);
    a.actionStage=stockActionState.load();a.actionPress=actionPress;a.actionRelease=actionRelease;
    a.raw=raw;a.rawLast=rawLast;a.output=output;a.outputLast=outputLast;
    for(unsigned i=0;i<3;++i)a.target[i]=panTraceTarget[i];
    const auto ui=inspectUI();a.modeOK=ui.modeOK;a.mode=ui.mapMode;a.manager=ui.mapManager;a.screen=ui.screen;
    if(ui.modeOK&&ui.map.nameOK&&ui.icon.nameOK&&ui.mapManager) {
        a.boundsOK=sampleActionVector(ui.mapManager+0x4d4,a.bounds,4);
        const unsigned offsets[]={0x1b70,0x1bd4,0x1bd8,0x1be0,0x1c00,0x1c3c};
        for(unsigned i=0;i<6;++i)if(ui.screen&&readWord(ui.screen+offsets[i],a.screenWords[i]))a.screenMask|=1u<<i;
        // Try-lock only: requestStockMap takes openMapGate before panTraceGate.
        // Never wait on either gate or read target state during another request.
        if(ui.mapMode==1&&!openMapGate.test_and_set()) {
            a.aim=sampleStockAim(ui,stockPanTarget);
            a.pulse=stockPanPulseCount;a.pulseMs=stockPanPulseMs;a.pulseNeutral=stockPanNeutralTick!=0;
            a.misses=stockPanMisses;a.noMotion=stockPanNoMotion;a.gain=stockPanGain;
            a.smoothPhase=stockSmoothPhase;a.smoothStrength=stockSmoothStrength;
            a.smoothVx=stockSmoothVx;a.smoothVy=stockSmoothVy;
            strncpy(a.targetName,stockPanTarget.name,sizeof a.targetName-1);
            openMapGate.clear();
        }
    }
}
static bool glowingPinName(const char* name) {
    return name&&(!strncmp(name,"Pa_MapIconPin_",14)||!strcmp(name,"Pa_MapIconPin")||
                  !strncmp(name,"P_PinIcon_",10));
}
// Some user-pin records are not in the general world-marker table.
// Accept the native draw's own private wrapper only when its exact
// identity and world position can still be verified. Never use the
// last-created-pin slot or infer a distant pin's world position from
// its bounded minimap icon.
static bool resolvePrivatePin(const ShrineTouchEvidence& e,ShrineIdentity& out){
    const auto w=e.privateWrapper,r=e.privateRecord;
    if(!e.valid||!w||!r||readPtr(w+8u)!=r||readPtr(r)!=w||
       readPtr(w)!=w+0x28u)return false;
    const auto vt=readPtr(w+0x18u),owner=readPtr(r+4u);
    if(!owner||!vt||(vt!=0x107221d4u&&vt!=translateData(0x107221d4u)))return false;
    ShrineIdentity pin{};
    if(!sampleActionVector(r+0x18u,pin.world,3)||
       pin.world[0]<-5000.0f||pin.world[0]>=5000.0f||
       pin.world[2]<-4000.0f||pin.world[2]>=4000.0f||
       readPtr(w+8u)!=r||readPtr(r)!=w||readPtr(r+4u)!=owner)return false;
    pin.markerValid=1;pin.record=r;pin.owner=owner;pin.vtable=readPtr(r+0x3cu);
    strncpy(pin.nativeLabel,"Pin",sizeof pin.nativeLabel-1);
    out=pin;return true;
}
static bool readAffine(uintptr_t at,float (&m)[12]);
// Invert the actual rendered terrain transform, using the native player
// position as an independent calibration witness. Neither the map manager
// cull width nor its height is necessarily the visible world span.
static bool liveTerrainWorldScale(const UI& ui,const ActionSample& a,float& sx,float& sy){
    tapScaleSource=0;tapScaleX1000=0;tapScaleY1000=0;tapScaleResidual100=0;
    const auto field=stockChild(ui.map.ptr,"N_Field_00");
    const auto sr=stockChild(field,"N_MapSR_00");
    const auto tr=stockChild(sr,"N_MapT_00");
    if(!field||!sr||!tr||!a.playerOK||!a.playerSeen)return false;
    const auto check=[&](float x,float y,float tx,float ty,unsigned source){
        if(x<0.002f||x>4.0f||y<0.002f||y>4.0f||
           !std::isfinite(x)||!std::isfinite(y)||!std::isfinite(tx)||!std::isfinite(ty))return false;
        const float px=2.0f*a.playerWorld[0]*x+tx,py=-2.0f*a.playerWorld[2]*y+ty;
        const float dx=px-a.playerX,dy=py-a.playerY,err=std::sqrt(dx*dx+dy*dy);
        if(!std::isfinite(err))return false;
        tapScaleResidual100=unsigned(std::fmin(err*100.0f,1000000.0f));
        if(err>6.0f)return false;
        sx=1.0f/(2.0f*x);sy=1.0f/(2.0f*y);
        tapScaleSource=source;tapScaleX1000=unsigned(sx*1000.0f);tapScaleY1000=unsigned(sy*1000.0f);return true;
    };
    float m[12]{},root[12]{};
    if(readAffine(tr+0x48,m)&&std::fabs(m[1])+std::fabs(m[4])+std::fabs(m[2])+std::fabs(m[6])<0.01f){
        if(check(m[0],m[5],m[3],m[7],1))return true;
        // In a layout whose terrain root is translated to screen space,
        // compare against its actual capture-relative origin instead.
        if(readAffine(ui.map.ptr+0x48,root)&&check(m[0],m[5],m[3]-root[3],m[7]-root[7],2))return true;
    }
    float scale[2]{},translation[2]{},mapScale[2]{};
    const bool local=sampleActionVector(sr+0x34,scale,2)&&sampleActionVector(tr+0x1c,translation,2)&&
       sampleActionVector(ui.map.ptr+0x34,mapScale,2);
    if(local&&std::fabs(mapScale[0]-1.0f)<0.01f&&std::fabs(mapScale[1]-1.0f)<0.01f&&
       check(scale[0],scale[1],translation[0]*scale[0],translation[1]*scale[1],3))return true;
    // A gameplay capture may have a different absolute origin from the
    // TV pane. For relative taps the independently visible Link position
    // is already the origin. Accept the rendered slope if it agrees with
    // the layout's native scale and has a sane visible world span.
    const float span=(a.bounds[3]-a.bounds[1])/192.0f;
    if(local&&readAffine(tr+0x48,m)&&
       m[0]>=0.002f&&m[0]<=4.0f&&m[5]>=0.002f&&m[5]<=4.0f&&
       std::fabs(m[1])+std::fabs(m[4])+std::fabs(m[2])+std::fabs(m[6])<0.01f&&
       scale[0]>0.0f&&scale[1]>0.0f&&mapScale[0]>0.0f&&mapScale[1]>0.0f&&
       std::fabs(m[0]-scale[0]*mapScale[0])<=std::fmax(0.002f,m[0]*0.05f)&&
       std::fabs(m[5]-scale[1]*mapScale[1])<=std::fmax(0.002f,m[5]*0.05f)){
        const float x=1.0f/(2.0f*m[0]),y=1.0f/(2.0f*m[5]);
        if(x>=span*0.12f&&x<=span*1.05f&&y>=span*0.12f&&y<=span*1.05f){
            sx=x;sy=y;tapScaleSource=4;
            tapScaleX1000=unsigned(x*1000.0f);tapScaleY1000=unsigned(y*1000.0f);return true;
        }
    }
    return false;
}
static void captureActionSample(const MarkerFrame& f,unsigned status,ShrineIdentity& resolved) {
    resolved={};
    if(actionProbeGate.test_and_set())return;
    struct Unlock { ~Unlock(){actionProbeGate.clear();} } unlock;
    if(f.pick.selectionEpoch!=actionSelectionEpoch.load())return;
    actionTarget={};actionTarget.epoch=f.pick.selectionEpoch;actionTarget.shrineTouch=f.pick.shrineTouch;
    const auto ui=inspectUI();
    if(!verified||!ui.modeOK||ui.mapMode!=0||!ui.map.nameOK||
       !ui.icon.nameOK||ui.map.ptr!=f.map||!ui.mapManager)return;
    ActionSample a{};
    const auto& p=f.pick;
    a.status=status;a.frame=f.sequence;a.mode=ui.mapMode;
    a.mapManager=ui.mapManager;a.selectedPane=p.bestPane;a.selectedGroup=p.bestGroup;
    a.touchX=p.x;a.touchY=p.y;a.iconX=p.bestX;a.iconY=p.bestY;
    a.playerSeen=p.playerSeen;a.playerX=p.playerX;a.playerY=p.playerY;
    a.flipY=iconTouchFlipY.load();
    strncpy(a.name,p.bestName,sizeof a.name-1);
    a.boundsOK=sampleActionVector(ui.mapManager+0x4d4,a.bounds,4);
    if(a.boundsOK&&!(a.bounds[0]<a.bounds[2]&&a.bounds[1]<a.bounds[3]))a.boundsOK=0;
    const uintptr_t playerGlobal=ui.rootEA==screenMgrGlobal?0x10463f38u:translateData(0x10463f38u);
    if(playerGlobal)a.playerManager=readPtr(playerGlobal);
    if(a.playerManager)a.playerOK=sampleActionVector(a.playerManager+0x4c,a.playerWorld,3);
    // Only read the optional last pin record in explicit diagnostic mode.
    if(p.calibrate&&actionProbeState.load()==1&&actionSampleCount<actionSampleMax) {
        a.pinRecord=readPtr(ui.mapManager+0x4b4);
        if(a.pinRecord)a.pinOK=sampleActionVector(a.pinRecord+0x18,a.pinWorld,3);
        if(a.pinOK&&std::fabs(a.pinWorld[0])>=99999.0f)a.pinOK=0; // unset slot sentinel
        actionSamples[actionSampleCount++]=a;
    }
    const auto pane=status==1?(p.bestGroup?p.bestGroup:p.bestPane):0;
    ShrineIdentity exact{};
    actionTarget.mapManager=ui.mapManager;actionTarget.mapPane=f.map;actionTarget.markerPane=pane;
    strncpy(actionTarget.name,a.name,sizeof actionTarget.name-1);
    const bool glowing=status==1&&glowingPinName(a.name);
    if(pane&&((glowing&&resolvePrivatePin(actionTarget.shrineTouch,exact))||
       resolveMarkerIdentity(ui.mapManager,actionTarget.shrineTouch,a.name,exact))) {
        if(glowing){exact.valid=0;exact.travelCandidate=0;strncpy(exact.nativeLabel,"Pin",sizeof exact.nativeLabel-1);}
        else inspectMarkerLabel(exact,a.name,p.bestPane);
        actionTarget.pinRoute=glowing;
        resolved=exact;
        actionTarget.mapManager=ui.mapManager;actionTarget.mapPane=f.map;
        actionTarget.markerPane=pane;actionTarget.playerPane=p.playerGroup;
        actionTarget.playerManager=a.playerManager;actionTarget.epoch=p.selectionEpoch;
        actionTarget.tick=uint32_t(OSGetTime());actionTarget.shrine=exact;
        memcpy(actionTarget.world,exact.world,sizeof exact.world);
        strncpy(actionTarget.name,a.name,sizeof actionTarget.name-1);
        actionTarget.valid=1;return;
    }
    // A locally visible pin can use the same calibrated world projection
    // as a terrain tap. Edge-bounded pins require the exact record above.
    if(glowing&&(a.iconX*a.iconX+a.iconY*a.iconY>=64.0f*64.0f))return;
    if(!a.boundsOK||!a.playerOK||!a.playerSeen||
       std::fabs(a.playerX)>2.0f||std::fabs(a.playerY)>2.0f)return;
    const float width=a.bounds[2]-a.bounds[0],height=a.bounds[3]-a.bounds[1];
    if(width<10.0f||width>30000.0f||height<10.0f||height>30000.0f||
       std::fabs(width/height-740.0f/460.0f)>0.02f)return;
    const float cx=(a.bounds[0]+a.bounds[2])*0.5f,cz=(a.bounds[1]+a.bounds[3])*0.5f;
    const float tol=width*0.005f>1.0f?width*0.005f:1.0f;
    if(std::fabs(cx-a.playerWorld[0])>tol||std::fabs(cz-a.playerWorld[2])>tol)return;
    // Capture the actual native closest level at the originating live tap.
    actionTarget.closestZoom=std::fabs(width-740.0f)<=74.0f;
    // Use the inverse of the verified native terrain model. The inverse
    // widescreen projection was already applied at hit-test time.
    const float ix=status==1?a.iconX:a.touchX,iy=status==1?a.iconY:a.touchY;
    if(!std::isfinite(ix)||!std::isfinite(iy)||std::fabs(ix)>96.0f/(f.aspectProjection?slateAspectX:1.0f)||std::fabs(iy)>96.0f)return;
    float worldPerX=0,worldPerY=0;
    if(!liveTerrainWorldScale(ui,a,worldPerX,worldPerY)){
        // Restore automatic entry even when this layout's absolute matrix
        // cannot be authenticated. User reported the previous height-based
        // estimate still overshot; use a conservative, visibly testable
        // reduction until a native slope is available. Exact pin records
        // bypass this entirely; no automatic placement is performed.
        worldPerX=worldPerY=height/192.0f*0.65f;
        tapScaleSource=5;tapScaleX1000=tapScaleY1000=unsigned(worldPerX*1000.0f);
    }
    actionTarget.world[0]=a.playerWorld[0]+(ix-a.playerX)*worldPerX;
    actionTarget.world[1]=a.playerWorld[1];
    actionTarget.world[2]=a.playerWorld[2]-(iy-a.playerY)*worldPerY;
    if(strstr(a.name,"Player")) {
        // First trial is exact Link position rather than estimated from marker.
        for(unsigned i=0;i<3;++i)actionTarget.world[i]=a.playerWorld[i];
    }
    if(std::fabs(actionTarget.world[0])>6000.0f||std::fabs(actionTarget.world[2])>4500.0f)return;
    actionTarget.mapManager=ui.mapManager;actionTarget.mapPane=f.map;
    actionTarget.markerPane=status==1?(p.bestGroup?p.bestGroup:p.bestPane):0;
    actionTarget.playerPane=p.playerGroup;
    actionTarget.playerManager=a.playerManager;actionTarget.epoch=p.selectionEpoch;
    actionTarget.tick=uint32_t(OSGetTime());
    if(status==1)strncpy(actionTarget.name,a.name,sizeof actionTarget.name-1);
    else strncpy(actionTarget.name,"terrain",sizeof actionTarget.name-1);
    actionTarget.pinRoute=glowing;
    actionTarget.valid=1;
}
static void captureFullscreenMapGeometry();
static void updateMenuAim();
static bool worldMarkerChrome(const char* name) {
    return strstr(name,"Btn")||strstr(name,"Cursor")||strstr(name,"Guide")||
        strstr(name,"Label")||strstr(name,"Window")||strstr(name,"Select");
}
static bool worldMarkerType(const char* name) {
    return !strncmp(name,"Pa_MapIcon",10)&&name[10]&&name[10]!='_'&&!worldMarkerChrome(name);
}
static bool stampCandidateName(const char* name) {
    return strstr(name,"Stamp")||strstr(name,"User")||strstr(name,"Custom")||
        strstr(name,"Mark")||strstr(name,"Quest")||strstr(name,"Objective")||strstr(name,"Challenge");
}
// Classify actual world-marker callbacks by ancestry, rather than matching
// the stamp menu's P_StampIcon_00 / N_MapStampBtn_00 button artwork.
static bool worldMarkerScope(uintptr_t pane,const char* name,uintptr_t cut,char (&group)[25]) {
    group[0]=0;bool mapRoot=false;
    if(worldMarkerChrome(name))return false;
    if(worldMarkerType(name))strncpy(group,name,sizeof group-1);
    auto p=pane;
    for(unsigned depth=0;p&&depth<20;++depth){
        p=readPtr(p+0x0c);
        if(p==cut)return group[0]||mapRoot||stampCandidateName(name);
        if(!p)return false;
        char ancestor[25]{};copyPaneName(ancestor,p);
        if(worldMarkerChrome(ancestor))return false;
        if(!group[0]&&worldMarkerType(ancestor))memcpy(group,ancestor,sizeof group);
        if(!strcmp(ancestor,"N_MapIcon_00")||!strcmp(ancestor,"Pa_MapIcon_00"))mapRoot=true;
    }
    return false;
}
static bool stampLeafName(const char* name) {
    return !strncmp(name,"P_",2)&&stampCandidateName(name)&&!worldMarkerChrome(name);
}
static bool stampGroupName(const char* name) {
    return worldMarkerType(name)&&stampCandidateName(name);
}
static void censusMarker(const char* name,bool groupCall,bool moved) {
    auto& f=markerFrame;
    char key[25]{};strncpy(key,name,sizeof key-1);
    // Reused numbered panes collapse into one marker class.
    char* suffix=strrchr(key,'_');
    if(suffix&&suffix[1]){
        bool numeric=true;
        for(const char* c=suffix+1;*c;++c)if(*c<'0'||*c>'9'){numeric=false;break;}
        if(numeric)*suffix=0;
    }
    unsigned index=0;
    for(;index<f.stampCensusCount;++index)if(!strcmp(markerCensusWorking[index].name,key))break;
    if(index==f.stampCensusCount){
        if(index>=markerCensusLimit){++f.stampCensusOverflow;return;}
        markerCensusWorking[index]={};
        memcpy(markerCensusWorking[index].name,key,sizeof key);
        ++f.stampCensusCount;
    }
    auto& row=markerCensusWorking[index];
    if(groupCall)++row.groups;else ++row.pictures;
    if(moved&&!groupCall)++row.moved;
}
static void prepareStampSample(const UI& ui) {
    const unsigned phase=stampProbePhase.load(std::memory_order_relaxed);
    if(phase!=StampWaitFull&&phase!=StampWaitLive){stampProbeStablePhase=StampIdle;return;}
    const auto now=uint32_t(OSGetTime());
    const auto cut=ui.icon.nameOK?readPtr(ui.icon.ptr+0x0c):0;
    const auto tick=gameplaySourceTick.load(),menuTick=menuFrameTick.load(),
        copyTick=menuCopyTick.load(),touchTick=touchMapTick.load();
    const auto fresh=[now](uint32_t value){return value&&now-value<=uint32_t(OSMillisecondsToTicks(150));};
    // Use the proven full-map mirror or explicit native Minus ownership.
    // raw mode 1 also occurs in Pro HUD: proGameplay alone is not a veto.
    const bool fullEvidence=fresh(menuTick)||(menuTouchKind.load()==1&&fresh(copyTick))||
        (fullMapTouchOwned()&&ui.rawMapMode==1);
    const bool full=phase==StampWaitFull&&ui.modeOK&&fullEvidence;
    const bool live=phase==StampWaitLive&&ui.modeOK&&ui.mapMode==0&&
        !fullMapTouchOwned()&&(fresh(tick)||fresh(touchTick));
    if(stampProbeStablePhase!=phase){stampProbeStablePhase=phase;stampProbeStableSince=0;}
    if(configMenuOpen.load()||preGameMirror.load()||loadingMirrorState.load()||
       (!full&&!live)||!ui.map.nameOK||!named(cut,"N_Cut_01"))return;
    // Do not discard the first observation when an interleaved layout pass
    // briefly changes the map's visibility. The named cut still guards reads.
    if(!stampProbeStableSince){stampProbeStableSince=now;return;}
    if(now-stampProbeStableSince<uint32_t(OSMillisecondsToTicks(200)))return;
    markerFrame.stampSample=phase;markerFrame.stampCut=cut;
}
static void initStampDetail(StampDrawDetail& d,uintptr_t pane,const char* name) {
    d={};strncpy(d.leaf,name,sizeof d.leaf-1);
    copyPaneName(d.parent,readPtr(pane+0x0c));
    uint32_t attrs=0,x=0,y=0;
    if(readWord(pane+0x44,attrs))d.alpha=(attrs>>8)&255u;
    // Display lists may upload matrix constants internally; keep the
    // independently observed pane world XY even when no register hook fires.
    if(readWord(pane+0x48+3*4,x)&&readWord(pane+0x48+7*4,y)){
        float px=0,py=0;memcpy(&px,&x,4);memcpy(&py,&y,4);
        if(std::isfinite(px)&&std::isfinite(py)&&std::fabs(px)<100000.0f&&std::fabs(py)<100000.0f){
            d.x=px;d.y=py;
        }
    }
}
struct StampDrawScope {
    bool active=false,drc=false;
    unsigned previous=0;
    explicit StampDrawScope(void* p) {
        const unsigned phase=stampProbePhase.load(std::memory_order_relaxed);
        if(phase==StampWaitOverlay){
            const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
            if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!pad.stampOverlay)return;
            const auto pane=reinterpret_cast<uintptr_t>(p);
            char name[25]{};copyPaneName(name,pane);
            if(!visiblePane(pane)||!strcmp(name,"Nt_GamePadBG_00"))return;
            if(strncmp(name,"P_",2)&&!stampCandidateName(name)&&!strstr(name,"Pin")&&!strstr(name,"MapIcon"))return;
            ++stampDrcWorking.calls;previous=pad.stampIndex;pad.stampIndex=0;active=drc=true;
            if(stampDrcWorking.detailCount<stampDetailLimit){
                auto& d=stampDrcWorking.details[stampDrcWorking.detailCount];
                pad.stampIndex=++stampDrcWorking.detailCount;
                initStampDetail(d,pane,name);
            }
            return;
        }
        if(phase!=StampWaitFull&&phase!=StampWaitLive)return;
        const auto owner=markerOwner.load(std::memory_order_relaxed);
        if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
        auto& f=markerFrame;
        if(!f.stampSample||!f.stampCut)return;
        const auto pane=reinterpret_cast<uintptr_t>(p);
        char name[25]{};copyPaneName(name,pane);
        const bool groupCall=worldMarkerType(name);
        const bool picture=!strncmp(name,"P_",2);
        if((!groupCall&&!picture)||!visiblePane(pane))return;
        char group[25]{};
        const bool world=worldMarkerScope(pane,name,f.stampCut,group);
        if(world)censusMarker(group[0]?group:name,groupCall,f.relocating);
        if(groupCall)return;
        // Include specifically named stamp/quest pictures outside N_Cut_01
        // in the detail sample, without polluting the world-marker census.
        if(!world){
            char parent[25]{};copyPaneName(parent,readPtr(pane+0x0c));
            if((!stampCandidateName(name)&&!stampCandidateName(parent))||
               worldMarkerChrome(name)||worldMarkerChrome(parent))return;
            memcpy(group,parent,sizeof group);
        }
        // Detailed shader state only for probable stamp/quest objects.
        // Generic icon classes still appear in the census, even if their
        // artwork has no descriptive name.
        if(!stampLeafName(name)&&!stampCandidateName(group))return;
        {
            ++f.stampDrawCalls;
            if(f.relocating)++f.stampRelocatedCalls;
            // Each native invocation gets its own row, including repeated
            // use of the same template by several player-placed stamps.
            previous=f.stampDetailIndex;f.stampDetailIndex=0;active=true;
            if(f.stampDetailCount<stampDetailLimit){
                auto& d=stampWorkingDetails[f.stampDetailCount];
                f.stampDetailIndex=++f.stampDetailCount;
                initStampDetail(d,pane,name);
            }
            return;
        }
    }
    ~StampDrawScope(){if(active){if(drc)pad.stampIndex=previous;else markerFrame.stampDetailIndex=previous;}}
};
static bool stampDrcScope(){
    if(stampProbePhase.load(std::memory_order_relaxed)!=StampWaitOverlay)return false;
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    return owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&pad.stampOverlay;
}
static StampDrawDetail* stampDrawDetail(){
    const unsigned phase=stampProbePhase.load(std::memory_order_relaxed);
    if(phase==StampWaitOverlay){
        if(!stampDrcScope()||!pad.stampIndex||pad.stampIndex>stampDetailLimit)return nullptr;
        return &stampDrcWorking.details[pad.stampIndex-1];
    }
    if(phase!=StampWaitFull&&phase!=StampWaitLive)return nullptr;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||
       !markerFrame.stampDetailIndex||markerFrame.stampDetailIndex>stampDetailLimit)return nullptr;
    return &stampWorkingDetails[markerFrame.stampDetailIndex-1];
}
struct StampTreeCounts {unsigned groups,leaves,visible,visited;bool limited;};
static void inspectStampTree(uintptr_t pane,bool parentVisible,unsigned depth,StampTreeCounts& result) {
    if(!dataPtr(pane))return;
    if(depth>20||result.visited>=4096){result.limited=true;return;}
    ++result.visited;
    const bool visible=parentVisible&&visiblePane(pane);
    char name[25]{};copyPaneName(name,pane);
    if(stampGroupName(name)||stampLeafName(name)){
        char group[25]{};
        if(worldMarkerScope(pane,name,markerFrame.stampCut,group)){
            if(stampGroupName(name))++result.groups;
            if(stampLeafName(name)){++result.leaves;if(visible)++result.visible;}
        }
    }
    uint32_t count=0;
    if(!readWord(pane+0x10,count)||!count)return;
    if(count>4096){result.limited=true;return;}
    auto child=readPtr(pane+0x14);
    for(unsigned i=0;i<count&&child;++i){
        if(result.visited>=4096){result.limited=true;break;}
        if(readPtr(child+0x0c)!=pane){result.limited=true;break;}
        inspectStampTree(child,visible,depth+1,result);
        const auto next=readPtr(child);
        if(next==child){result.limited=true;break;}
        child=next;
    }
}
static void finishStampSample() {
    const auto& f=markerFrame;
    const unsigned phase=f.stampSample;
    if(!phase||stampProbePhase.load()!=phase||!f.stampCut)return;
    StampTreeCounts counts{};
    inspectStampTree(f.stampCut,true,0,counts);
    auto& r=stampProbeResults[phase==StampWaitFull?0:1];
    r.groups=counts.groups;r.leaves=counts.leaves;r.visible=counts.visible;
    r.calls=f.stampDrawCalls;r.relocated=f.stampRelocatedCalls;r.limited=counts.limited?1u:0u;
    r.detailCount=f.stampDetailCount;
    for(unsigned i=0;i<r.detailCount;++i)r.details[i]=stampWorkingDetails[i];
    r.censusCount=f.stampCensusCount;r.censusOverflow=f.stampCensusOverflow;
    for(unsigned i=0;i<r.censusCount;++i)r.census[i]=markerCensusWorking[i];
    stampProbeStablePhase=StampIdle;
    stampProbePhase.store(phase==StampWaitFull?StampWaitLive:StampWaitOverlay);
}
static void publishAutoStockAim();
static void finishMarkerFrame() {
    finishStampSample();
    publishAutoStockAim();
    updateMenuAim();
    captureFullscreenMapGeometry();
    auto& f=markerFrame;
    if(f.corrected)markerCorrected.fetch_add(f.corrected,std::memory_order_relaxed);
    if(f.alreadyLocal)markerLocal.fetch_add(f.alreadyLocal,std::memory_order_relaxed);
    if(f.rejected)markerReject.fetch_add(f.rejected,std::memory_order_relaxed);
    if(f.eligible&&f.rootSeen&&f.childSeen&&f.cut1&&f.sawPlaceholder&&!f.moved)
        markerCache={f.map,f.placeholder,f.cut1,f.rootSeen,f.childSeen,f.info};
    if(f.moved&&(!f.suppressed||f.targetChanged)) {
        ++markerFaults;markerTrial=false;markerDone=true; // preserve stock markers after a fault
    }
    if(f.eligible&&!f.rootSeen)markerCache={};
    // A relocated root must have had its original invocation suppressed.
    // Disable only the experimental secondary path on a mismatch.
    if(f.navigationMovedCount!=f.navigationSuppressed)navigationMoveFault=true;
    navigationCache={};
    if(f.eligible&&f.cut1){
        navigationCache.map=f.map;navigationCache.cut=f.cut1;
        navigationCache.sequence=f.sequence;navigationCache.count=f.navigationSeenCount;
        for(unsigned i=0;i<f.navigationSeenCount;++i)navigationCache.roots[i]=f.navigationSeen[i];
    }
    if(f.pick.active) {
        iconPickListening=false;
        if(f.pick.bestSecondary&&f.navigationMovedCount!=f.navigationSuppressed){
            // A secondary hit is valid only if its original invocation
            // was suppressed by the same guarded relocation transaction.
            if(!f.pick.cancelOnly)publishIconResult(3,nullptr,f.pick.selectionEpoch);
        }else if(f.pick.cancelOnly){
            if(f.moved&&f.suppressed&&!f.targetChanged&&!f.rejected&&markerTrial&&
               !f.pick.bestPane&&promptState.load()&&promptEpoch.load()==f.pick.selectionEpoch&&
               actionSelectionEpoch.load()==f.pick.selectionEpoch){
                touchCancelTick=uint32_t(OSGetTime());touchCancelEpoch=f.pick.selectionEpoch;
            }
        } else {
        // Only publish a hit if the complete native relocation and later
        // original-draw suppression both succeeded.
        if(f.moved&&f.suppressed&&!f.targetChanged&&!f.rejected&&markerTrial) {
            ShrineIdentity resolved{};captureActionSample(f,f.pick.bestPane?1u:2u,resolved);
            if(f.pick.bestPane) {
                iconPulseUntil=uint32_t(OSGetTime())+uint32_t(OSMillisecondsToTicks(1200));
                iconPulsePane=f.pick.bestPane;
                publishIconResult(1,f.pick.bestName,f.pick.selectionEpoch,&resolved);
            } else publishIconResult(2,nullptr,f.pick.selectionEpoch);
        } else publishIconResult(3,nullptr,f.pick.selectionEpoch);
        }
    }
    hdEndFrame();finishResolutionFrame();
    markerOwner.store(0);
}
static bool startFeature(uintptr_t tid,unsigned pass,const Surface& target) {
    if(!tid||liveRoute||!features||featureOwner.load()||(featureDone[0]&&featureDone[1]))return false;
    const UI ui=inspectUI();
    if(!ui.modeOK||ui.mapMode>1){featureLastMode=featureNone;featureStable=0;return false;}
    const unsigned mode=ui.mapMode;
    if(featureLastMode!=mode){featureLastMode=mode;featureStable=0;}
    if(featureDone[mode])return false;
    ++features[mode].seen;
    // Wait for several native callbacks so the UI can settle after opening/closing the map.
    if(++featureStable<8)return false;
    auto& f=features[mode];
    f.map=ui.map.ptr;f.icon=ui.icon.ptr;f.target=target;f.pass=pass;
    featureMode=mode;featureTarget=target;featureCurrent=featureNone;
    featureOwner.store(tid);
    return true;
}
static void finishFeature() {
    featureDone[featureMode].store(true);
    featureCurrent=featureNone;featureOwner.store(0);
}
static LayoutToken enterLayout(const int* step) {
    LayoutToken token{};
    if(state!=recording)return token;
    const uintptr_t tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(tid) {
        for(auto& slot:scopes) {
            if(slot.owner.load()==tid) {
                token={&slot,slot.index,slot.epoch,false};
                break;
            }
        }
        if(!token.scope)for(auto& slot:scopes) {
            uintptr_t free=0;
            if(slot.owner.compare_exchange_strong(free,tid)) {
                token={&slot,noLayout,0,true};
                break;
            }
        }
    }
    // Suppress an outer association even when a nested entry loses the sampling lock.
    if(token.scope){token.scope->index=noLayout;token.scope->epoch=0;}
    if(liveRoute) {
        const auto ptr=reinterpret_cast<uintptr_t>(step);
        uint32_t drawStep=0,pass=0;
        if(!dataPtr(ptr)||!readWord(ptr,drawStep)||drawStep!=1||!readWord(ptr+20,pass)||(pass!=8&&pass!=9))return token;
    }
    if(lock.test_and_set()){++drops;return token;}
    if(state!=recording){lock.clear();return token;}
    if(!token.scope){++scopeMisses;lock.clear();return token;}
    auto& slot=*token.scope;
    slot.epoch=generation;
    ++current.layoutCalls;
    const uintptr_t ptr=reinterpret_cast<uintptr_t>(step);
    uint32_t drawStep=0,pass=0;
    if(!dataPtr(ptr)||!readWord(ptr,drawStep)||!readWord(ptr+20,pass)) {
        ++layoutReadFailures;lock.clear();return token;
    }
    uintptr_t rb=0,color=0;
    Surface target=layoutTarget(ptr,drawStep,rb,color);
    if(drawStep==1) {
        if(!target.image)++layoutReadFailures;
        if(pass==8)++current.layoutHUD;
        if(isPadSize(target))++current.layoutPad;
        else if(target.w>=1000)++current.layoutWide;
        else ++current.layoutUnknown;
    }
    unsigned index=0;
    for(;index<layoutUsed;++index) {
        const auto& r=layouts[index];
        if(r.step==drawStep&&r.pass==pass&&r.target.w==target.w&&r.target.h==target.h)break;
    }
    if(index==layoutUsed) {
        if(layoutUsed>=maxLayouts){++layoutOverflow;lock.clear();return token;}
        layouts[layoutUsed++]={drawStep,pass,0,0,rb,color,target,{}};
    }
    auto& row=layouts[index];
    ++row.count;row.rb=rb;row.color=color;row.target=target;
    slot.index=index;
    const bool trial=previewMode.load()!=0;
    const bool tvDraw=drawStep==1&&pass==8&&target.w==1280&&target.h==720;
    token.previewTV=trial&&tvDraw;
    const bool live=liveRoute.load();
    if(!live&&previewRequest==0&&paneActive&&tvDraw)token.featureTV=startFeature(tid,pass,target);
    if(live&&token.previewTV) {
        uintptr_t free=0;
        token.previewTV=routeTvOwner.compare_exchange_strong(free,tid);
    }
    if(paneActive&&tvDraw&&traceFrames<8&&(!live||(token.previewTV&&!capturePane.load()))) {
        uintptr_t free=0;
        if(traceOwner.compare_exchange_strong(free,tid)) {
            tracePane=0;token.traceTV=true;++traceFrames;
        }
    }
    if(token.previewTV) {
        preview={};preview.owner=tid;preview.epoch=generation;preview.sampledTier=hdTierCount;
        ++previewTVFrames;
        if(live&&markerTrial.load())token.markerTV=startMarkerFrame(tid,target);
    }
    token.probeDrc=!live&&paneActive&&drawStep==1&&isPadSize(target)&&
        (row.drcSamples<maxDrcSamplesPerPass||(trial&&previewMode.load()!=textureRouteMode&&pass==9));
    if(trial&&previewMode.load()==textureRouteMode&&drawStep==1&&pass==9&&isPadSize(target)) {
        uintptr_t free=0;
        if(routeDrcOwner.compare_exchange_strong(free,tid)) {
            pad={0,generation,false,false,false,false,false,false,false,0};
            if(stampProbePhase.load()==StampWaitOverlay){pad.stampOverlay=true;stampDrcWorking={};}
            token.routeDrc=true;++routePasses;
        }
    }
    lock.clear();
    return token;
}
static void leaveLayout(const LayoutToken& t) {
    if(!t.scope)return;
    t.scope->index=t.previous;t.scope->epoch=t.epoch;
    if(t.root)t.scope->owner.store(0);
}
static void associateLayout(const Surface& bindTarget) {
    // Only candidate binds call this, under the same capture lock as layout row creation.
    const uintptr_t tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(!tid)return;
    for(auto& slot:scopes) {
        if(slot.owner.load()!=tid||slot.epoch!=generation||slot.index>=layoutUsed)continue;
        auto& row=layouts[slot.index];
        ++row.candidates;row.lastBind=bindTarget;
        ++current.scopedCandidates;
        if(row.step==1&&row.pass==8)++current.hudCandidates;
        if(isPadSize(row.target))++current.padCandidates;
        else if(row.target.w>=1000)++current.wideCandidates;
        return;
    }
}
// Only retain a completed plugin-owned frame in the known wide-zoom gameplay
// path. Real menus, loading, title changes, prompts and interiors are excluded.
static bool wideZoomHoldAllowed(){
    const int zoom=terrainFileIntent.load();
    if(zoom<0||zoom>1||!liveRoute.load()||!slateWanted.load()||!hdRequested.load()||
       !hdFrameValid.load()||interiorScene.load()>=2||preGameMirror.load()||loadingMirrorState.load()||
       configMenuOpen.load()||retainedMenuButton.load()||inventoryReceiver.load()||promptState.load()||
       fullMapTouchOwned())return false;
    const auto now=uint32_t(OSGetTime()),menu=menuFrameTick.load(),intent=inventoryIntentTick.load();
    return !(menu&&now-menu<=uint32_t(OSMillisecondsToTicks(150)))&&
           !(intent&&now-intent<=uint32_t(OSMillisecondsToTicks(4000)));
}
static void previewFinishTV(const LayoutToken& token) {
    if(!token.previewTV||state!=recording||!previewMode.load()||lock.test_and_set())return;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    const bool sourceReady=previewMode.load()==textureRouteMode?preview.captured:
                           preview.map&&preview.icon&&preview.mapInfo&&preview.mapInfo==preview.iconInfo;
    if(liveRoute&&preview.owner==tid&&preview.epoch==generation) {
        if(sourceReady)sourceMisses=0;
        else if(++sourceMisses>=4){capturePane=0;traceFrames=0;sourceMisses=0;}
    }
    if(state==recording&&preview.owner==tid&&preview.epoch==generation&&sourceReady) {
        preview.finished=OSGetTime();preview.complete=true;++previewPairs;
        if(previewMode.load()==textureRouteMode) {
            const uintptr_t map=watchedMap.load(),icon=watchedIcon.load(),picture=capturePane.load();
            if(map&&icon&&picture&&sourceDesc.surface.image) {
                if(routeSourceLock.test_and_set())++publishBusy;
                else {
                    // During a manual zoom, a brief stock-resolution capture must not
                    // replace a still-valid native HD frame from the same map session.
                    // Do not renew its timestamp. The wide-zoom streaming guard is bounded to 1200ms.
                    // Each completed fresh HD render is published immediately.
                    const auto zoom=nativeZoomRefreshTick.load();
                    const bool farHold=wideZoomHoldAllowed();
                    const bool hold=preview.sampledTier>=hdTierCount&&liveRoute&&hdRequested.load()&&
                        hdFrameValid.load()&&interiorScene.load()<2&&!loadingMirrorState.load()&&!preGameMirror.load()&&
                        (farHold||(zoom&&uint32_t(preview.finished)-zoom<=uint32_t(OSMillisecondsToTicks(250))))&&
                        published.serial&&published.epoch==generation&&published.pane==picture&&
                        published.map==map&&published.icon==icon&&
                        published.desc.surface.image==hdTargets[0].texture.surface.image&&
                        hdSupportedSize(published.desc.surface.width,published.desc.surface.height)&&
                        preview.finished>=published.tick&&preview.finished-published.tick<=OSMillisecondsToTicks(farHold?1200:80);
                    if(hold){routeSourceLock.clear();lock.clear();return;}
                    // Publish exactly the texture the native TV picture used in this pass.
                    // The DRC never re-resolves a mutable global tier for an older ticket.
                    published.desc=preview.sampledTier<hdTierCount?hdTargets[preview.sampledTier].texture:sourceDesc;
                    published.pane=picture;published.map=map;published.icon=icon;
                    published.tick=preview.finished;published.epoch=generation;published.serial=++publishSerial;
                    ++publishedCount;routeSourceLock.clear();
                    if(liveRoute)gameplaySourceTick=uint32_t(preview.finished);
                    if(loadingMirrorState.load(std::memory_order_relaxed))
                        loadingTvMapTick=uint32_t(preview.finished);
                }
            }
        }
    }
    lock.clear();
}
static LayoutRecord* currentLayout(uintptr_t tid) {
    for(auto& slot:scopes) {
        if(tid&&slot.owner.load()==tid&&slot.epoch==generation&&slot.index<layoutUsed)
            return &layouts[slot.index];
    }
    return nullptr;
}
static bool visiblePane(uintptr_t pane) {
    uint32_t attrs=0;
    return readWord(pane+0x44,attrs)&&(attrs&0x01000000u)&&(attrs&0x0000FF00u);
}
// v0.0.63 observed N_Cut_00 / N_Cut_01 sharing translation/scale, and Pa_Map_00 /
// Pa_MapIcon_00 sharing local transforms. Compare the entire known transform region before moving.
static bool equalTransform(uintptr_t a,uintptr_t b) {
    if(!a||!b)return false;
    for(unsigned off=0x1C;off<=0x38;off+=4) {
        uint32_t x=0,y=0;if(!readWord(a+off,x)||!readWord(b+off,y)||x!=y)return false;
    }
    return true;
}
static bool geoActive() {
    if(geoState.load(std::memory_order_relaxed)!=1||!geoTrace)return false;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    return owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&markerFrame.sequence<=3;
}
static unsigned readGeoWords(uintptr_t p,uint32_t* out,unsigned cap) {
    if(!dataPtr(p))return 0;
    unsigned i=0;for(;i<cap;++i)if(!readWord(p+i*4,out[i]))break;
    return i;
}
static void geoSnapshot(const char* name,uintptr_t pane,uintptr_t info) {
    if(!geoActive())return;
    if(geoTrace->paneCount>=sizeof geoTrace->panes/sizeof geoTrace->panes[0]){++geoTrace->paneOverflow;return;}
    auto& r=geoTrace->panes[geoTrace->paneCount++];r={};
    r.frame=markerFrame.sequence;r.moved=markerFrame.relocating;r.pane=pane;r.info=info;
    strncpy(r.name,name,sizeof r.name-1);r.target=markerFrame.target;r.gpu=markerFrame.gpu;
    r.paneRead=readGeoWords(pane,r.paneWords,sizeof r.paneWords/sizeof r.paneWords[0]);
    r.infoRead=readGeoWords(info,r.infoWords,sizeof r.infoWords/sizeof r.infoWords[0]);
}
static void geoViewport(float x,float y,float w,float h,float n,float z) {
    if(!geoActive())return;
    auto& g=markerFrame.gpu;g.viewport[0]=x;g.viewport[1]=y;g.viewport[2]=w;g.viewport[3]=h;g.viewport[4]=n;g.viewport[5]=z;++g.vpSeen;
}
static void geoScissor(uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    if(!geoActive())return;
    auto& g=markerFrame.gpu;g.scissor[0]=x;g.scissor[1]=y;g.scissor[2]=w;g.scissor[3]=h;++g.scSeen;
}
static void geoContext(const void* p) {
    if(geoActive()){++markerFrame.gpu.contextChanges;markerFrame.gpu.context=reinterpret_cast<uintptr_t>(p);}
}
static void geoUniform(bool block,unsigned offset,unsigned count,const void* data) {
    // Keep only the observed model/projection register uploads, not unrelated uniforms.
    if(block||!((count==12&&(offset==12||offset==16))||(count==16&&(offset==28||offset==32))))return;
    if(!geoActive()||!markerFrame.geoFocus||markerFrame.geoFocus!=markerFrame.current||!data)return;
    if(geoTrace->uniformCount>=sizeof geoTrace->uniforms/sizeof geoTrace->uniforms[0]){++geoTrace->uniformOverflow;return;}
    auto& r=geoTrace->uniforms[geoTrace->uniformCount++];r={};
    r.frame=markerFrame.sequence;r.moved=markerFrame.relocating;r.pane=markerFrame.current;r.block=block;r.offset=offset;r.requested=count;
    unsigned words=block?count/4:count;if(words>48)words=48;
    for(;r.copied<words;++r.copied)if(!readWord(reinterpret_cast<uintptr_t>(data)+r.copied*4,r.words[r.copied]))break;
}
static void copyPaneName(char (&out)[25],uintptr_t pane);
static bool navigationRootName(const char* name) {
    // Only native named group nodes under the independently verified N_Cut_01.
    // Never include generic icon containers, cursor, selection or button chrome.
    if(strncmp(name,"N_",2)&&strncmp(name,"Pa_",3))return false;
    if(strstr(name,"Btn")||strstr(name,"Cursor")||strstr(name,"Label")||
       strstr(name,"Select")||strstr(name,"Guide")||strstr(name,"Window"))return false;
    return strstr(name,"Stamp")||strstr(name,"Pin")||strstr(name,"Quest")||
           strstr(name,"Objective")||strstr(name,"Challenge");
}
static bool observeNavigationRoot(uintptr_t pane,uintptr_t info,uintptr_t parent) {
    auto& f=markerFrame;
    if(!f.cut1||parent!=f.cut1||readPtr(pane+0x0c)!=f.cut1||
       !dataPtr(info)||!visiblePane(pane))return false;
    char name[25]{};copyPaneName(name,pane);
    if(!navigationRootName(name))return false;
    bool present=false;
    for(unsigned i=0;i<f.navigationSeenCount;++i)
        if(f.navigationSeen[i].pane==pane){present=true;break;}
    if(!present&&f.navigationSeenCount<navigationRootLimit)
        f.navigationSeen[f.navigationSeenCount++]={pane,info};
    for(unsigned i=0;i<f.navigationMovedCount;++i){
        auto& root=f.navigationMoved[i];
        if(root.pane==pane&&root.info==info){
            // Suppress exactly one matched original invocation.
            root.pane=0;++f.navigationSuppressed;return true;
        }
    }
    return false;
}
static bool iconGroupName(const char* name) {
    return !strncmp(name,"Pa_MapIcon",10)&&name[10]&&name[10]!='_'&&strncmp(name+10,"Btn",3);
}
static bool iconLeafName(const char* name,uintptr_t group) {
    // Only actual icon pictures, not glow, shadow, flash, cursor or label panes.
    return (group&&!strncmp(name,"P_Icon_",7))||!strncmp(name,"P_StampIcon_",12)||
        !strncmp(name,"P_KologIcon_",12)||!strncmp(name,"P_PinIcon_",10);
}
// Same named pin ancestry the edge-clamp renderer already verifies.
// Capture the group while its native instance is being drawn, because
// the game's panes and parameter objects can be reused between pins.
static uintptr_t livePinGroup(uintptr_t pane){
    for(unsigned depth=0;pane&&depth<12;++depth){
        if(pane==markerCache.root||pane==markerCache.child||pane==markerCache.cut)break;
        char name[25]{};copyPaneName(name,pane);
        if(!strncmp(name,"Pa_MapIconPin_",14)||!strcmp(name,"Pa_MapIconPin"))return pane;
        const auto parent=readPtr(pane+0x0c);
        if(parent==pane)break;
        pane=parent;
    }
    return 0;
}
static void scoreIconPick(const IconPickVisit& v) {
    auto& p=markerFrame.pick;
    if(!p.active||!v.candidate||(!v.bound&&!(v.pin&&(v.drawn||v.modelWitness)))||!v.modelOK||!visiblePane(v.pane))return;
    uint32_t wb=0,hb=0;
    if(!readWord(v.pane+0x3C,wb)||!readWord(v.pane+0x40,hb))return;
    float w=0,h=0;memcpy(&w,&wb,4);memcpy(&h,&hb,4);
    if(!std::isfinite(w)||!std::isfinite(h)||w<=0||h<=0||w>256||h>256)return;
    const auto* m=v.model;
    // Orthographic native capture spans -96..+96 in both axes.
    // Touch position is normalized into this same 192x192 capture space.
    if(!v.pin&&(std::fabs(m[3])>96.0f/(markerFrame.aspectProjection?slateAspectX:1.0f)||std::fabs(m[7])>96.0f))return;
    if(!v.pin&&!v.secondary){
        char groupName[25]{};
        copyPaneName(groupName,v.group?v.group:v.pane);
        if(strstr(groupName,"Player")) {
            const float d=m[3]*m[3]+m[7]*m[7];
            if(!p.playerSeen||d<p.playerDist) {
                p.playerSeen=true;p.playerDist=d;p.playerPane=v.pane;p.playerGroup=v.group;
                p.playerX=m[3];p.playerY=m[7];
            }
        }
    }
    const float halfX=(std::fabs(m[0])*w+std::fabs(m[1])*h)*0.5f;
    const float halfY=(std::fabs(m[4])*w+std::fabs(m[5])*h)*0.5f;
    float rx=halfX+4.0f,ry=halfY+4.0f;
    rx=rx<7?7:rx>26?26:rx;ry=ry<7?7:ry>26?26:ry;
    const float dx=p.x-m[3],dy=p.y-m[7],distance=dx*dx+dy*dy;
    unsigned priority=1;
    if(v.pin){
        // The beam and glow are separate native pictures. Test their
        // displayed geometry, not just the small base icon or raw pane XY.
        // A real pin picture hit outranks the ordinary marker tolerance.
        const float px=std::fmin(halfX,30.0f),py=std::fmin(halfY,48.0f);
        rx=std::fmax(9.0f,px+4.0f);ry=std::fmax(10.0f,py+4.0f);
        if(std::fabs(dx)>rx||std::fabs(dy)>ry)return;
        if(std::fabs(dx)<=px+1.0f&&std::fabs(dy)<=py+1.0f)priority=2;
    }else if(dx*dx/(rx*rx)+dy*dy/(ry*ry)>1.0f)return;
    if(priority<p.bestPriority||(priority==p.bestPriority&&distance>=p.bestDist))return;
    p.bestPriority=priority;p.bestSecondary=v.secondary;
    p.bestDist=distance;p.bestPane=v.pane;
    p.bestGroup=v.group;p.bestX=m[3];p.bestY=m[7];
    copyPaneName(p.bestName,v.group?v.group:v.pane);
    p.shrineTouch=sampleShrineTouch(v.group?v.group:v.pane,p.bestName);
    if(v.pin&&v.group){
        // Use the pin's base position for the existing local-world
        // fallback, not a touched beam's visual midpoint.
        float anchor[12]{};
        if(readAffine(v.group+0x48,anchor)){
            float x=anchor[3]+markerFrame.rebase[0],y=anchor[7]+markerFrame.rebase[1];
            const float bx=(96.0f-28.0f*192.0f/854.0f)/(markerFrame.aspectProjection?slateAspectX:1.0f);
            const float by=96.0f-28.0f*192.0f/480.0f;
            const float ratio=std::fmax(std::fabs(x)/bx,std::fabs(y)/by);
            if(ratio>0.0f&&(ratio>1.0f||x*x+y*y>=66.0f*66.0f)){x/=ratio;y/=ratio;}
            if(std::isfinite(x)&&std::isfinite(y)){p.bestX=x;p.bestY=y;}
        }
    }
}
struct MarkerVisit {
    uintptr_t previous=0,pane=0,info=0,previousFocus=0,previousGroup=0;
    IconPickVisit sample;IconPickVisit* previousVisit=nullptr;
    bool active=false,mapPoint=false,suppress=false,pickScoped=false,previousProMapScope=false,previousTerrainScope=false;
    MarkerVisit(void* p,void* i,uintptr_t caller) {
        const auto owner=markerOwner.load(std::memory_order_relaxed);
        if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.eligible)return;
        auto& f=markerFrame;
        previous=f.current;pane=reinterpret_cast<uintptr_t>(p);info=reinterpret_cast<uintptr_t>(i);
        f.current=pane;active=true;previousFocus=f.geoFocus;f.geoFocus=0;
        previousProMapScope=f.proMapScope;previousTerrainScope=f.terrainScope;
        if(f.proMapRoot&&pane==f.proMapRoot)f.proMapScope=true;
        if(f.relocating) {
            if(f.pick.active) {
                auto& p=f.pick;pickScoped=true;previousGroup=p.group;previousVisit=p.visit;sample={};
                char name[25]{};copyPaneName(name,pane);
                if(iconGroupName(name))p.group=pane;
                sample.pane=pane;sample.group=p.group;sample.secondary=f.secondaryPick;
                if(!strncmp(name,"P_",2)){
                    const auto pin=livePinGroup(pane);
                    if(pin){sample.pin=true;sample.group=pin;}
                    else if(!strncmp(name,"P_PinIcon_",10)){sample.pin=true;sample.group=0;}
                }
                sample.candidate=sample.pin||(!f.secondaryPick&&iconLeafName(name,p.group));
                p.visit=&sample;
            }
            return;
        }
        if(caller==markerCutCaller) {
            if(named(pane,"N_Cut_00"))f.cut0=pane;
            else if(named(pane,"N_Cut_01"))f.cut1=pane;
        }
        if(caller!=previewTextCaller.load())return;
        // Move earlier than v64: when the real terrain subtree returns, still inside Pa_Map_00.
        if(previous==f.map&&f.cut0&&named(pane,"N_Field_00")&&named(previous,"Pa_Map_00")){
            mapPoint=true;f.terrainScope=true;
        }
        if(f.cut1&&previous==f.cut1) {
            if(observeNavigationRoot(pane,info,previous)){suppress=true;return;}
            if(pane==f.placeholder&&named(pane,"N_IconArea_00"))f.sawPlaceholder=true;
            if(named(pane,"N_MapIcon_00")&&f.sawPlaceholder) {
                f.rootSeen=pane;f.info=info;
                if(f.moved&&!f.suppressed&&pane==f.movedRoot&&info==markerCache.info) {
                    f.suppressed=true;suppress=true;++markerSkipped;
                }
            }
        }
        if(f.rootSeen&&previous==f.rootSeen&&named(pane,"Pa_MapIcon_00"))f.childSeen=pane;
    }
    ~MarkerVisit(){
        if(active) {
            if(pickScoped) {
                scoreIconPick(sample);
                markerFrame.pick.group=previousGroup;markerFrame.pick.visit=previousVisit;
            }
            markerFrame.current=previous;markerFrame.geoFocus=previousFocus;markerFrame.proMapScope=previousProMapScope;
            markerFrame.terrainScope=previousTerrainScope;
        }
    }
};
// 0.0.65 confirmed the pane's 3x4 world matrix at +0x48 and native model
// register uploads (offset 12 or 16, 12 words). Do not change pane memory or projection.
// Rebase only the forwarded existing native model upload to the live capture origin.
static bool readAffine(uintptr_t at,float (&m)[12]) {
    if(!at||(at&3u)||!mapped(at)||!mapped(at+44))return false;
    memcpy(m,reinterpret_cast<const void*>(at),sizeof m);
    for(float x:m)if(!std::isfinite(x))return false;
    return true;
}
static bool nearModel(float a,float b) {
    return std::isfinite(a)&&std::isfinite(b)&&std::fabs(a-b)<=0.004f+0.00002f*std::fabs(b);
}
static bool readControlFloats(const void* data,float* dest,unsigned count) {
    uintptr_t p=reinterpret_cast<uintptr_t>(data);
    if(!p||(p&3u)||!mapped(p)||!mapped(p+(count-1)*4))return false;
    memcpy(dest,data,count*4);
    for(unsigned i=0;i<count;++i)if(!std::isfinite(dest[i]))return false;
    return true;
}
// Capture only forwarded state while the matched native stamp picture is
// executing. No shader or GPU state changes are made by these helpers.
static void stampVertexState(uint32_t offset,uint32_t count,const void* data){
    if(auto* d=stampDrawDetail()){
        float m[16]{};
        if(count==12&&(offset==12||offset==16)&&readControlFloats(data,m,12)){
            d->modelSeen=1;d->x=m[3];d->y=m[7];
        }else if(count==16&&(offset==28||offset==32)&&readControlFloats(data,m,16)){
            d->projectionSeen=1;d->projX=m[0];d->projY=m[5];
        }
    }
}
static void stampPixelState(uint32_t offset,uint32_t count,const void* data){
    if(offset!=4||count!=4)return;
    if(auto* d=stampDrawDetail()){
        float color[4]{};
        if(readControlFloats(data,color,4)){d->pixelSeen=1;d->pixelAlpha=color[3];}
    }
}
static void stampTextureState(const GX2Texture* tex,uint32_t unit){
    if(unit||!tex||!tex->surface.image)return;
    if(auto* d=stampDrawDetail()){
        ++d->textureBinds;d->texW=tex->surface.width;d->texH=tex->surface.height;
    }
}
static void finishStampDrcSample(){
    if(!stampDrcScope()||!pad.touchMapReady||pad.frozen)return;
    stampDrcResult=stampDrcWorking;
    stampProbePhase=StampComplete;
}
static void stampActualDraw(bool list=false,uintptr_t caller=0){
    // At distant zoom levels a pin can reuse the already-bound texture.
    // Accept the actual native draw as proof, without requiring a new
    // redundant texture bind in that individual picture callback.
    if(iconPickListening.load(std::memory_order_relaxed)&&
       markerOwner.load(std::memory_order_relaxed)==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&
       markerFrame.relocating&&markerFrame.pick.active){
        auto* v=markerFrame.pick.visit;
        if(v&&v->pin&&v->pane==markerFrame.current)v->drawn=true;
    }
    if(auto* d=stampDrawDetail()){
        if(list)++d->lists;else ++d->draws;
        if(stampDrcScope()){d->drawW=854;d->drawH=480;d->hd=0;}
        else {d->drawW=markerFrame.target.w;d->drawH=markerFrame.target.h;d->hd=hdBound?1u:0u;}
    }else if(stampDrcScope()&&pad.touchMapReady){
        if(list)++stampDrcWorking.looseLists;else ++stampDrcWorking.looseDraws;
        if(!stampDrcWorking.looseCaller)stampDrcWorking.looseCaller=warpLink(caller);
    }
}
static void recordControlUniform(uint32_t offset,uint32_t count,const void* data) {
    // The exact v0.0.72 picture shader uploaded projection (28,16), model
    // (12,12), and local rectangle (56,4). Revalidate all three every draw.
    if(!controlScope())return;
    auto& q=controlQuad;
    if(offset<24&&offset+count>12) {
        q.modelOK=offset==12&&count==12&&readControlFloats(data,q.model,12);
        if(q.modelOK) {
            float paneModel[12]{};
            q.modelOK=readAffine(routeBgPane.load()+0x48,paneModel);
            for(unsigned i=0;i<12&&q.modelOK;++i)q.modelOK=nearModel(q.model[i],paneModel[i]);
            // The observed native pane has unit axis-aligned basis, zero XY
            // translation and Z depth near -989.09. Refuse other transforms.
            for(unsigned i=0;i<12&&q.modelOK;++i) {
                if(i==11)q.modelOK=q.model[i]<-980.0f&&q.model[i]>-1000.0f;
                else q.modelOK=nearModel(q.model[i],(i==0||i==5||i==10)?1.0f:0.0f);
            }
        }
    }
    if(offset<44&&offset+count>28) {
        q.projectionOK=offset==28&&count==16&&readControlFloats(data,q.projection,16);
        if(q.projectionOK) {
            const auto* p=q.projection;
            q.projectionOK=p[0]>1.5f&&p[0]<1.6f&&p[5]>2.7f&&p[5]<2.8f&&
                nearModel(p[10],-1.0002f)&&nearModel(p[11],-2.0002f)&&nearModel(p[14],-1.0f);
            for(unsigned i=0;i<16&&q.projectionOK;++i)
                if(i!=0&&i!=5&&i!=10&&i!=11&&i!=14)q.projectionOK=nearModel(p[i],0.0f);
        }
    }
    if(offset<60&&offset+count>56) {
        q.rectangleOK=offset==56&&count==4&&readControlFloats(data,q.rectangle,4)&&
            nearModel(q.rectangle[0],1280.0f)&&nearModel(q.rectangle[1],720.0f)&&
            nearModel(q.rectangle[2],-640.0f)&&nearModel(q.rectangle[3],360.0f);
    }
}
static bool makeControlModels(GX2PrimitiveMode mode,uint32_t count,const void* indices,uint32_t offset,
                              uint32_t instances,float (&out)[3][12]) {
    // The native Tap-to-play text stops drawing at its breathing trough.
    // Its cached pane is cleared at that point; it is not evidence for the
    // zoom controls. The already-validated live map picture is sufficient.
    if(!controlScope()||!liveRoute||state!=recording||previewMode.load()!=textureRouteMode||
       !didBind)return false;
    auto& q=controlQuad;
    if(q.attempted)return false;
    q.attempted=true;
    if(q.binds!=1||!q.bound||!q.projectionOK||!q.rectangleOK||!q.modelOK||unsigned(mode)!=19||
       count!=4||offset!=0||instances!=1||!indices||
       (swapDesc.regs[2]&selectorMask)!=mapSelectors)return false;
    const float w=q.rectangle[0],h=q.rectangle[1],depth=-q.model[11];
    // Confirm that the original model and projection cover the known 854x480
    // viewport before deriving the smaller local rectangle.
    if(std::fabs(q.projection[0]*w*0.5f/depth-1.0f)>0.01f||
       std::fabs(q.projection[5]*h*0.5f/depth-1.0f)>0.01f)return false;
    // The actual glyphs are 34x34 and 34x6 pixels, centered within the
    // same larger touch hit zones; all other map pixels remain unobscured.
    const float cx=float(buttonLeft+buttonRight)*0.5f;
    const float cyPlus=float(upperTop+upperBottom)*0.5f;
    const float cyMinus=float(lowerTop+lowerBottom)*0.5f;
    const float strokes[3][4]={{cx,cyPlus,34.0f,6.0f},{cx,cyPlus,6.0f,34.0f},{cx,cyMinus,34.0f,6.0f}};
    for(unsigned stroke=0;stroke<3;++stroke) {
        const float sx=strokes[stroke][2]/854.0f,sy=strokes[stroke][3]/480.0f;
        const float dx=q.rectangle[2]+w*strokes[stroke][0]/854.0f;
        const float dy=q.rectangle[3]-h*strokes[stroke][1]/480.0f;
        for(unsigned row=0;row<3;++row) {
            unsigned i=row*4;
            out[stroke][i]=q.model[i]*sx;out[stroke][i+1]=q.model[i+1]*sy;out[stroke][i+2]=q.model[i+2];
            out[stroke][i+3]=q.model[i+3]+q.model[i]*dx+q.model[i+1]*dy;
        }
    }
    return true;
}
static bool deriveMarkerRebase(uintptr_t terrain,uintptr_t icon) {
    float a[12]{},b[12]{};
    if(!dataPtr(terrain)||!dataPtr(icon)||!readAffine(terrain+0x48,a)||!readAffine(icon+0x48,b))return false;
    // These two verified panes share local transform and world linear basis. Only origin differs.
    for(unsigned i=0;i<12;++i)if(i%4!=3&&!nearModel(a[i],b[i]))return false;
    for(unsigned row=0;row<3;++row) {
        const unsigned i=row*4+3;
        const float delta=a[i]-b[i];
        if(!std::isfinite(delta)||std::fabs(delta)>4096.0f)return false;
        markerFrame.rebase[row]=delta;
    }
    return true;
}
static bool observeIconModel(float (&model)[12]) {
    auto& f=markerFrame;
    if(f.pick.active&&f.pick.visit&&f.pick.visit->candidate) {
        auto& v=*f.pick.visit;memcpy(v.model,model,sizeof v.model);v.modelOK=true;
    }
    // Selection feedback is an ephemeral enlargement of only the verified
    // icon picture in the existing capture, not an extra draw or pane write.
    if(iconPulsePane.load(std::memory_order_relaxed)!=f.current||
       int32_t(iconPulseUntil.load()-uint32_t(OSGetTime()))<=0)return false;
    constexpr float scale=1.24f;
    for(unsigned row=0;row<3;++row) {
        model[row*4]*=scale;model[row*4+1]*=scale;
    }
    return true;
}
static void observeIconTexture(const GX2Texture* tex,uint32_t unit) {
    if(!iconPickListening.load(std::memory_order_relaxed)||unit||!tex||!tex->surface.image)return;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.relocating||!markerFrame.pick.active)return;
    auto* v=markerFrame.pick.visit;
    if(v&&v->candidate&&v->pane==markerFrame.current)v->bound=true;
}
static void startIconPick(uintptr_t info) {
    auto& f=markerFrame;
    if(!iconTouchRequest.load(std::memory_order_relaxed))return;
    const uint32_t touch=iconTouchRequest.exchange(0);
    if(!touch)return;
    const bool cancelOnly=(touch&0x40000000u)!=0;
    if(cancelOnly&&(!promptState.load()||promptEpoch.load()!=actionSelectionEpoch.load()))return;
    if(uint32_t(OSGetTime())-iconTouchTick.load()>uint32_t(OSMillisecondsToTicks(250))){if(!cancelOnly)publishIconResult(3);return;}
    float proj[16]{};
    if(!readControlFloats(reinterpret_cast<const void*>(info),proj,16)||
       std::fabs(proj[0]*96.0f-1.0f)>0.01f||std::fabs(proj[5]*96.0f-1.0f)>0.01f||
       !nearModel(proj[15],1.0f)||!nearModel(proj[3],0.0f)||!nearModel(proj[7],0.0f)||
       !nearModel(proj[1],0.0f)||!nearModel(proj[4],0.0f)||
       !nearModel(proj[12],0.0f)||!nearModel(proj[13],0.0f)||!nearModel(proj[14],0.0f)) {
        if(!cancelOnly)publishIconResult(3);return;
    }
    auto& p=f.pick;p={};p.active=true;p.cancelOnly=cancelOnly;p.bestDist=1.0e10f;
    p.calibrate=actionProbeState.load(std::memory_order_relaxed)==1;
    p.selectionEpoch=actionSelectionEpoch.load();
    p.x=(float(touch&0xFFFFu)*192.0f/854.0f-96.0f)/(f.aspectProjection?slateAspectX:1.0f);
    const float y=96.0f-float((touch>>16)&0x3FFFu)*192.0f/480.0f;
    p.y=iconTouchFlipY?-y:y;iconPickListening=true;
}
// Only the existing orthographic projection upload in the verified native
// 854x480 map target is modified. Preserve the vertical extent and expand
// horizontal coverage; do not alter pane memory, target size or stock menus.
static const void* widescreenMapProjection(uint32_t offset,uint32_t count,const void* data,float (&out)[16]) {
    if(count!=16||(offset!=28&&offset!=32)||!hdOwner()||!hdBound)return data;
    auto& f=markerFrame;
    if(!f.eligible||!f.sourceImage||f.target.image!=f.sourceImage||
       f.target.w!=192||f.target.h!=192)return data;
    const bool terrain=!f.relocating&&(f.terrainScope||f.current==f.map);
    // Do not move markers alone if the terrain's native projection did not
    // match. Both use the same original logical coordinate system.
    if(!terrain&&(!f.relocating||!f.aspectProjection))return data;
    if(!readControlFloats(data,out,16)||std::fabs(out[0]*96.0f-1.0f)>0.01f||
       std::fabs(out[5]*96.0f-1.0f)>0.01f||!nearModel(out[15],1.0f))return data;
    for(unsigned i=0;i<16;++i)
        if(i!=0&&i!=5&&i!=10&&i!=11&&i!=15&&!nearModel(out[i],0.0f))return data;
    out[0]*=slateAspectX;
    if(terrain)f.aspectProjection=true;
    return out;
}
// Only adjust existing native pin pictures in the live capture. A shared
// pin group anchor gives each glow/beam/base picture the same translation.
// Intersect the ray with the inset screen rectangle, preserving bearing.
static bool clampLivePinModel(float (&model)[12]){
    auto& f=markerFrame;
    if(!f.eligible||!f.relocating||!f.sourceImage||f.target.image!=f.sourceImage||
       f.target.w!=192||f.target.h!=192||!hdOwner()||!hdBound)return false;
    char leaf[25]{};
    copyPaneName(leaf,f.current);
    if(strncmp(leaf,"P_",2))return false;
    uintptr_t group=0,p=f.current;
    for(unsigned depth=0;p&&depth<12;++depth){
        if(p==markerCache.root||p==markerCache.child||p==markerCache.cut)break;
        char name[25]{};copyPaneName(name,p);
        if(!strncmp(name,"Pa_MapIconPin_",14)||!strcmp(name,"Pa_MapIconPin")){
            group=p;break;
        }
        p=readPtr(p+0x0c);
    }
    float x=model[3],y=model[7];
    if(group){
        float anchor[12]{};
        if(!readAffine(group+0x48,anchor))return false;
        x=anchor[3]+f.rebase[0];y=anchor[7]+f.rebase[1];
    }else if(strncmp(leaf,"P_PinIcon_",10))return false;
    if(!std::isfinite(x)||!std::isfinite(y)||std::fabs(x)>100000.0f||std::fabs(y)>100000.0f)return false;
    // The game already bounds distant pins to its small minimap ring.
    // Hardware image places that ring around 70-80 logical units. Trial:
    // treat the outer ring as directional, then intersect the panel rectangle.
    // Equal 28-pixel physical insets on all edges of the 854x480 display.
    const float bx=(96.0f-28.0f*192.0f/854.0f)/(f.aspectProjection?slateAspectX:1.0f);
    const float by=96.0f-28.0f*192.0f/480.0f;
    const float ratio=std::max(std::fabs(x)/bx,std::fabs(y)/by);
    constexpr float stockRingTrial=66.0f;
    const bool clamp=ratio>0.0f&&(ratio>1.0f||x*x+y*y>=stockRingTrial*stockRingTrial);
    if(clamp){model[3]+=x/ratio-x;model[7]+=y/ratio-y;}
    // This is the validated model upload actually used for the displayed
    // pin in the current capture. Some native leaf draws bypass the
    // regular picture visit or reuse an existing texture binding.
    // Capture its group here, before the game's reused pane moves on.
    if(f.pick.active&&visiblePane(f.current)&&(group||!strncmp(leaf,"P_PinIcon_",10))){
        IconPickVisit hit{};
        hit.pane=f.current;hit.group=group;hit.candidate=hit.modelOK=hit.pin=hit.modelWitness=true;
        hit.secondary=f.secondaryPick;
        memcpy(hit.model,model,sizeof hit.model);
        scoreIconPick(hit);
    }
    return clamp;
}
static const void* correctedMarkerUpload(uint32_t offset,uint32_t count,const void* data,float (&out)[12]) {
    if(count!=12||(offset!=12&&offset!=16)||!data)return data;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.relocating)return data;
    auto& f=markerFrame;float world[12]{};
    if(!dataPtr(f.current)||!readAffine(f.current+0x48,world)||
       !readAffine(reinterpret_cast<uintptr_t>(data),out)) {
        ++f.rejected;return data;
    }
    bool native=true,local=true;
    for(unsigned i=0;i<12;++i) {
        native=native&&nearModel(out[i],world[i]);
        const float expect=world[i]+(i%4==3?f.rebase[i/4]:0.0f);
        local=local&&nearModel(out[i],expect);
    }
    if(local){++f.alreadyLocal;const bool clamped=clampLivePinModel(out);const bool changed=observeIconModel(out);return clamped||changed?out:data;}
    if(!native){++f.rejected;return data;}
    out[3]+=f.rebase[0];out[7]+=f.rebase[1];out[11]+=f.rebase[2];
    ++f.corrected;
    clampLivePinModel(out);
    observeIconModel(out);
    return out;
}
static void* takeMarkerMove(const MarkerVisit& v) {
    if(!v.mapPoint||!markerTrial.load()||state!=recording||previewMode.load()!=textureRouteMode)return nullptr;
    auto& f=markerFrame;
    const auto& c=markerCache;
    if(f.moved||f.relocating)return nullptr;
    // Existing target only. Never set a color buffer, clear a target, or change viewport/projection.
    if(!f.sourceImage||f.target.w!=192||f.target.h!=192||f.target.image!=f.sourceImage) {
        ++markerTargetMiss;return nullptr;
    }
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0||ui.map.ptr!=f.map||ui.icon.ptr!=f.placeholder||
       c.map!=f.map||c.placeholder!=f.placeholder||!c.root||!c.child||!c.cut||
       c.info!=v.info||!dataPtr(v.info)||!mapped(v.info)||
       !named(f.cut0,"N_Cut_00")||!named(c.cut,"N_Cut_01")||
       !named(c.root,"N_MapIcon_00")||!named(c.child,"Pa_MapIcon_00")||
       !visiblePane(c.root)||!visiblePane(c.child)||
       !equalTransform(f.cut0,c.cut)||!equalTransform(f.map,c.child)) {
        ++markerGuard;return nullptr;
    }
    const auto slots=drawSlots(c.root);
    if(!slots.valid||slots.delta||slots.selfDelta||slots.draw!=paneEntry.address||
       slots.drawSelf!=translateText(0x03C4ABDCu)) {++markerGuard;return nullptr;}
    if(!(geoHooksMask&(1u<<5))||!deriveMarkerRebase(f.map,c.child)){++markerGuard;return nullptr;}
    f.movedRoot=c.root;f.relocating=true;
    startIconPick(v.info);
    return reinterpret_cast<void*>(c.root);
}
static void completeMarkerMove() {
    auto& f=markerFrame;f.relocating=false;++markerMoved;
    if(f.targetChanged||f.rejected||(!f.corrected&&!f.alreadyLocal)) {
        // One guarded attempt may have run. Preserve the original TV icons and stop if it was not validated.
        f.moved=false;++markerFaults;markerTrial=false;markerDone=true;return;
    }
    f.moved=true;
}
// Secondary roots use the same validated cut-to-capture rebase as the
// primary icon tree. Each root must have been drawn by the game in the
// immediately preceding eligible gameplay frame and still be visible.
static void* takeNavigationMove(const MarkerVisit& v,unsigned index) {
    auto& f=markerFrame;
    const auto& c=markerCache;
    const auto& nav=navigationCache;
    if(navigationMoveFault||!markerTrial.load()||!v.mapPoint||!f.moved||
       f.relocating||f.targetChanged||nav.sequence+1u!=f.sequence||
       nav.map!=f.map||nav.cut!=c.cut||index>=nav.count||
       f.target.w!=192||f.target.h!=192||f.target.image!=f.sourceImage)return nullptr;
    const auto root=nav.roots[index];
    if(!root.pane||root.pane==c.root||root.info!=v.info||
       readPtr(root.pane+0x0c)!=c.cut||!visiblePane(root.pane))return nullptr;
    char name[25]{};copyPaneName(name,root.pane);
    if(!navigationRootName(name))return nullptr;
    const auto slots=drawSlots(root.pane);
    if(!slots.valid||slots.delta||slots.selfDelta||slots.draw!=paneEntry.address||
       slots.drawSelf!=translateText(0x03C4ABDCu))return nullptr;
    return reinterpret_cast<void*>(root.pane);
}
static void markerColor(const GX2ColorBuffer* b) {
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!b)return;
    auto& f=markerFrame;
    const auto t=metadata(b->surface);
    if(f.relocating&&(t.w!=f.target.w||t.h!=f.target.h||t.image!=f.target.image))f.targetChanged=true;
    f.target=t;
}
static void markerTexture() {
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&markerFrame.relocating)++markerBinds;
}
static void previewObserve(unsigned kind,uintptr_t pane,uintptr_t info,uintptr_t caller,
                           uintptr_t tid,const LayoutRecord& row) {
    // Caller already holds capture lock. Compare only live callback arguments.
    if(!previewMode.load()||preview.epoch!=generation||preview.owner!=tid||row.step!=1)return;
    if(row.pass==8&&row.target.w==1280&&row.target.h==720&&kind&&
       dataPtr(info)&&mapped(info)&&visiblePane(pane)) {
        if(kind==1){preview.map=pane;preview.mapInfo=info;}
        else {preview.icon=pane;preview.iconInfo=info;}
        return;
    }
    if(previewMode.load()==textureRouteMode||row.pass!=9||!isPadSize(row.target)||!preview.complete)return;
    if(!preview.root&&caller==previewRootCaller.load()&&named(pane,"RootPane")&&dataPtr(info)&&mapped(info)) {
        preview.root=pane;preview.rootInfo=info;preview.normal=preview.bg=false;
        ++previewRoots;
        return;
    }
    if(preview.root&&info==preview.rootInfo&&visiblePane(pane)) {
        if(!preview.normal&&named(pane,"N_NormalMode_00"))preview.normal=true;
        if(!preview.bg&&named(pane,"Nt_GamePadBG_00"))preview.bg=true;
    }
}
static PreviewArgs takePreview(void* p,void* drawInfo,uintptr_t caller) {
    PreviewArgs args{};
    if(!previewMode.load()||previewMode.load()==textureRouteMode||state!=recording||!drcInterest.load()||replayOwner.load()||
       caller!=previewTextCaller.load()||lock.test_and_set())return args;
    const uintptr_t pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(state!=recording||!preview.complete||!preview.root||preview.rootInfo!=info||
       tid!=preview.owner||preview.epoch!=generation||!preview.normal||!preview.bg||
       !named(pane,"T_Text_00")||!visiblePane(pane)) {lock.clear();return args;}
    const auto textSlots=drawSlots(pane);
    if(!textSlots.valid||textSlots.delta||textSlots.selfDelta||textSlots.draw!=paneEntry.address||
       textSlots.drawSelf!=previewTextSelf) {++previewSkipGuard;lock.clear();return args;}
    preview.complete=false;preview.root=0; // replace at most one text draw per fresh TV/DRC pair
    const auto mode=previewMode.load();
    auto* layout=currentLayout(tid);
    if(!preview.normal||!preview.bg||!layout||layout->pass!=9||layout->step!=1||
       !isPadSize(layout->target)||OSGetTime()-preview.finished>OSMillisecondsToTicks(100)||
       !mode||!dataPtr(info)||!mapped(info)) {
        ++previewSkipGuard;lock.clear();return args;
    }
    ++previewBackgrounds;
    // Validate the live U-King screen, name, visibility, version and same-frame source pointers.
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0){++previewSkipMode;lock.clear();return args;}
    const auto ms=drawSlots(ui.map.ptr),is=drawSlots(ui.icon.ptr);
    if(!ui.map.nameOK||!ui.icon.nameOK||ui.map.ptr!=preview.map||ui.icon.ptr!=preview.icon||
       !visiblePane(ui.map.ptr)||!visiblePane(ui.icon.ptr)||!ms.valid||!is.valid||
       ms.delta||is.delta||ms.draw!=paneEntry.address||is.draw!=paneEntry.address) {
        ++previewSkipGuard;lock.clear();return args;
    }
    // Optional third trial: compare the just-used AppMap DrawInfo, from the same frame and thread.
    const uintptr_t replayInfo=mode==3?preview.mapInfo:info;
    if(!dataPtr(replayInfo)||!mapped(replayInfo)){++previewSkipGuard;lock.clear();return args;}
    args={preview.map,preview.icon,replayInfo,mode};
    lock.clear();
    return args;
}
static bool beginCapturePane(void* pane) {
    const auto p=reinterpret_cast<uintptr_t>(pane);
    if(previewMode.load()!=textureRouteMode||state!=recording||!p||p!=capturePane.load())return false;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    uintptr_t free=0;
    return tid&&captureOwner.compare_exchange_strong(free,tid);
}
static void captureSource(const GX2Texture* tex,uintptr_t caller) {
    // Called under capture lock, after exact 192x192 candidate filter and while native texture is live.
    if(previewMode.load()!=textureRouteMode||caller!=captureTextureCaller||!tex)return;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    auto* row=currentLayout(tid);
    if(!row||row->step!=1||row->pass!=8||preview.owner!=tid||preview.epoch!=generation)return;
    uintptr_t pane=0;
    if(traceOwner.load()==tid)pane=tracePane.load();
    else if(captureOwner.load()==tid)pane=capturePane.load();
    if(!pane||!named(pane,"P_MapCapture_00")||!visiblePane(pane))return;
    const auto slots=drawSlots(pane);
    if(!slots.valid||slots.delta||slots.draw!=paneEntry.address)return;
    capturePane=pane;
    sourceDesc=*tex; // keep original 192x192 descriptor for exact native target identity
    preview.sampledTier=hdTierCount;
    if(hdOwner()&&warpLink(caller)==0x03C58160u&&hdSampling(*tex))preview.sampledTier=hdCompletedTier.load();
    preview.captured=true;++sourceUpdates;
}
static bool knownEditState(uintptr_t p,unsigned& id);
static uintptr_t selectorOverlayRoot(const UI& ui){
    if(!selectorOverlayArmed.load()||!enabled||!liveRoute||state!=recording||
       configMenuOpen.load()||preGameMirror.load()||loadingMirrorState.load()||promptState.load())return 0;
    if(!fullMapTouchOwned()||!ui.modeOK||ui.mapMode!=1||!ui.screen||
       ui.screen!=liveSelectorScreen.load()||!ui.icon.nameOK){
        if(selectorOverlaySeen.load())selectorOverlayArmed=false;
        return 0;
    }
    unsigned id=0;
    if(!knownEditState(readPtr(ui.screen+0xc8u),id)||id!=0x37u){
        if(selectorOverlaySeen.load()||
           uint32_t(OSGetTime())-liveSelectorTick.load()>uint32_t(OSMillisecondsToTicks(2000)))
            selectorOverlayArmed=false;
        return 0;
    }
    const auto cut=readPtr(ui.icon.ptr+0xc);
    if(!named(cut,"N_Cut_01"))return 0;
    const auto root=stockChild(cut,"Pa_StampBox_00");
    return root&&visiblePane(root)&&readPtr(root+0xc)==cut?root:0;
}
static bool selectorOverlayProjection(uintptr_t info){
    float p[16]{};
    return readControlFloats(reinterpret_cast<const void*>(info),p,16)&&
           std::fabs(p[0]-1.545456f)<0.04f&&std::fabs(p[5]-2.747478f)<0.04f;
}
// Observe only native, verified TV callbacks. Keep the TV selector and
// all its touch/focus sampling intact until the DRC replay is proven.
static void captureSelectorOverlay(void* raw,void* drawInfo,uintptr_t caller){
    if(!selectorOverlayArmed.load(std::memory_order_relaxed))return;
    const auto tid=routeTvOwner.load(std::memory_order_relaxed);
    if(!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=reinterpret_cast<uintptr_t>(raw),info=reinterpret_cast<uintptr_t>(drawInfo);
    if(warpLink(caller)!=0x03c4aba4u||!visiblePane(pane))return;
    const bool stamp=named(pane,"Pa_StampBox_00"),focus=named(pane,"Pa_Cursor_00");
    if(!stamp&&!focus)return;
    const auto ui=inspectUI();const auto root=selectorOverlayRoot(ui);
    if(!root||!selectorOverlayProjection(info))return;
    if(stamp&&pane!=root)return;
    if(focus){
        const auto array=ui.count>68&&ui.count<=256?readPtr(ui.manager+0x18):0;
        const auto cursor=array?readPtr(array+68*4):0;
        if(!cursor||pane!=cursor+0x460u||info!=cursor+0x1c4u||
           !named(cursor+0x3b8u,"RootPane")||readPtr(cursor+0x3b8u+0xc)||
           readPtr(pane+0xc)!=cursor+0x3b8u)return;
    }
    const auto slots=drawSlots(pane);
    if(!slots.valid||slots.delta||slots.selfDelta||slots.draw!=paneEntry.address)return;
    if(selectorOverlayGate.test_and_set())return;
    auto& t=selectorOverlayTicket;
    if(t.screen!=ui.screen||t.epoch!=generation||t.root!=root){t={};t.screen=ui.screen;t.root=root;t.epoch=generation;}
    if(stamp){t.info=info;t.owner=tid;t.tick=uint32_t(OSGetTime());selectorOverlaySeen=true;++selectorOverlayTV;}
    else {t.focus=pane;t.focusInfo=info;t.focusOwner=tid;t.focusTick=uint32_t(OSGetTime());}
    selectorOverlayGate.clear();
}
static SelectorOverlayTicket freshSelectorOverlay(const UI& ui,uintptr_t tid){
    SelectorOverlayTicket t{};
    const auto root=selectorOverlayRoot(ui);
    if(!root||selectorOverlayGate.test_and_set())return t;
    t=selectorOverlayTicket;selectorOverlayGate.clear();
    const auto now=uint32_t(OSGetTime());
    if(t.root!=root||t.screen!=ui.screen||t.epoch!=generation||t.owner!=tid||
       !t.tick||now-t.tick>uint32_t(OSMillisecondsToTicks(120))||
       !selectorOverlayProjection(t.info))return {};
    const auto slots=drawSlots(root);
    if(!slots.valid||slots.delta||slots.selfDelta||slots.draw!=paneEntry.address)return {};
    if(t.focus){
        const auto array=ui.count>68&&ui.count<=256?readPtr(ui.manager+0x18):0;
        const auto cursor=array?readPtr(array+68*4):0;
        const auto fs=drawSlots(t.focus);
        if(t.focusOwner!=tid||!t.focusTick||now-t.focusTick>uint32_t(OSMillisecondsToTicks(120))||
           !cursor||t.focus!=cursor+0x460u||t.focusInfo!=cursor+0x1c4u||
           !named(t.focus,"Pa_Cursor_00")||!visiblePane(t.focus)||readPtr(t.focus+0xc)!=cursor+0x3b8u||
           !fs.valid||fs.delta||fs.selfDelta||fs.draw!=paneEntry.address||
           !selectorOverlayProjection(t.focusInfo)){t.focus=0;t.focusInfo=0;}
    }
    return t;
}
static bool prepareSelectorBackground(uintptr_t owner,uintptr_t info,const UI& ui){
    if(!hdFrameValid.load()||!freshSelectorOverlay(ui,owner).root)return false;
    const auto tier=hdCompletedTier.load();if(tier>=hdTierCount)return false;
    swapDesc=hdTargets[tier].texture;
    if(!swapDesc.surface.image||!hdSupportedSize(swapDesc.surface.width,swapDesc.surface.height))return false;
    pad.info=info;pad.used=true;pad.swapped=false;pad.frozen=true;pad.selector=true;
    controlQuad={};didBind=false;++swapPrepared;swapOwner=owner;replayOwner=owner;
    return true;
}
static bool prepareFrozenInterior(uintptr_t owner,uintptr_t info,const UI& ui) {
    if(!liveRoute||!slateWanted.load()||!hdFrameValid.load()||
       loadingMirrorState.load()||preGameMirror.load()||(ui.modeOK&&ui.mapMode==1))return false;
    // Hardware: shrine gameplay can retain MainField identity and map mode 0
    // even though its native map source stops. Trust the actual source gap.
    const auto source=gameplaySourceTick.load(),clock=uint32_t(OSGetTime());
    if(interiorScene.load()<2&&(!ui.modeOK||ui.mapMode!=0||!source||
       clock-source<=uint32_t(OSMillisecondsToTicks(250))))return false;
    const auto now=uint32_t(OSGetTime()),frame=menuFrameTick.load(),intent=inventoryIntentTick.load(),menu=interiorMenuTick.load();
    if(retainedMenuButton.load()||(frame&&now-frame<=uint32_t(OSMillisecondsToTicks(150)))||inventoryReceiver.load()||
       (intent&&now-intent<=uint32_t(OSMillisecondsToTicks(4000)))||
       (menu&&now-menu<=uint32_t(OSMillisecondsToTicks(1500))))return false;
    // The HD texture descriptor is initialized before hdFrameValid is published;
    // its allocation remains plugin-owned. A new HD render invalidates the
    // retained-frame ticket before writing and publishes it on cache completion.
    const auto tier=hdCompletedTier.load();
    if(tier>=hdTierCount)return false;
    swapDesc=hdTargets[tier].texture;
    if(!swapDesc.surface.image||!hdSupportedSize(swapDesc.surface.width,swapDesc.surface.height))return false;
    pad.info=info;pad.used=true;pad.swapped=false;pad.frozen=true;
    controlQuad={};didBind=false;++swapPrepared;swapOwner=owner;replayOwner=owner;
    return true;
}
static bool prepareSwap(void* p,void* drawInfo,uintptr_t caller) {
    if(previewMode.load()!=textureRouteMode||state!=recording||swapOwner.load()||
       caller!=previewTextCaller.load())return false;
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    if(!owner)return false;
    const auto pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto known=routeBgPane.load(std::memory_order_relaxed);
    if(known&&known!=pane)return false;
    if(owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||pad.used||
       !dataPtr(info)||!mapped(info)||!named(pane,"Nt_GamePadBG_00")||!visiblePane(pane))return false;
    const auto v=drawSlots(pane);
    if(!v.valid||v.delta||v.selfDelta||v.draw!=paneEntry.address||v.drawSelf!=backgroundSelf) {
        ++swapGuard;return false;
    }
    routeBgPane=pane;pad.seenBg=true;++routeBgCalls;
    const auto ui=inspectUI();
    const bool zoomGuard=wideZoomHoldAllowed();
    const bool proZoomGap=zoomGuard&&ui.modeOK&&ui.proGameplay&&proQueryActive.load();
    if(!ui.modeOK||(ui.mapMode!=0&&!proZoomGap)){
        ++routeModeSkip;
        if(ui.modeOK&&ui.mapMode==1&&prepareSelectorBackground(owner,info,ui))return true;
        return prepareFrozenInterior(owner,info,ui);
    }
    if(!ui.map.nameOK||!ui.icon.nameOK){++routeIdentitySkip;return prepareFrozenInterior(owner,info,ui);}
    if(liveRoute&&(watchedMap.load()!=ui.map.ptr||watchedIcon.load()!=ui.icon.ptr)) {
        watchedMap=ui.map.ptr;watchedIcon=ui.icon.ptr;
        ++routeIdentitySkip;return prepareFrozenInterior(owner,info,ui); // next TV publication carries the refreshed UI identity
    }
    if(routeSourceLock.test_and_set()){++routeBusy;return prepareFrozenInterior(owner,info,ui);}
    // Reuse the latest completed TV source across DRC callbacks, never across a capture/session.
    const auto now=OSGetTime();
    if(!published.serial||published.epoch!=pad.epoch||!published.desc.surface.image) {
        ++routeNoSource;routeSourceLock.clear();return prepareFrozenInterior(owner,info,ui);
    }
    const bool stale=now>=published.tick&&now-published.tick>OSMillisecondsToTicks(120);
    const bool zoomRetained=zoomGuard&&(stale||ui.mapMode!=0)&&now>=published.tick&&
        now-published.tick<=OSMillisecondsToTicks(1200)&&
        published.desc.surface.image==hdTargets[0].texture.surface.image&&
        hdSupportedSize(published.desc.surface.width,published.desc.surface.height);
    if(now<published.tick||((stale||ui.mapMode!=0)&&!zoomRetained)){
        ++routeExpired;routeSourceLock.clear();return prepareFrozenInterior(owner,info,ui);
    }
    if(published.map!=ui.map.ptr||published.icon!=ui.icon.ptr) {
        ++routeIdentitySkip;routeSourceLock.clear();return prepareFrozenInterior(owner,info,ui);
    }
    const uintptr_t sourcePane=published.pane;
    const unsigned serial=published.serial;
    swapDesc=published.desc; // immutable descriptor from the completed TV ticket
    routeSourceLock.clear();
    // Fresh source identity and exact native picture; do not retain stale pointers on title/UI transitions.
    if(!named(sourcePane,"P_MapCapture_00")||(!zoomRetained&&!visiblePane(sourcePane))||
       previewMode.load()!=textureRouteMode||state!=recording) {
        ++routeIdentitySkip;return prepareFrozenInterior(owner,info,ui);
    }
    if(serial==lastUsedSerial)++routeReuse;
    lastUsedSerial=serial;
    pad.info=info;pad.used=true;pad.swapped=false;pad.zoomHeld=zoomRetained;
    controlQuad={};
    if(liveRoute&&visualControls) {
        const auto* layout=currentLayout(owner);
        controlQuad.active=layout&&layout->step==1&&layout->pass==9&&
            layout->target.w==854&&layout->target.h==480&&layout->target.image;
    }
    didBind=false;++swapPrepared;swapOwner=owner;replayOwner=owner;
    return true;
}
static const GX2Texture* chooseBackgroundTexture(const GX2Texture* tex,uint32_t unit,uintptr_t caller) {
    const auto owner=swapOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!tex||
       state!=recording||previewMode.load()!=textureRouteMode)return tex;
    ++bgBinds;
    // The capture contained exactly one native unit-0 bind. Any subsequent
    // binding in this picture invalidates the optional extra quad.
    if(controlScope()) {
        ++controlQuad.binds;
        if(unit||didBind.load())controlQuad.bound=false;
    }
    if(unit)return tex;
    ++bgUnit0;
    if(didBind.load()||!tex->surface.image||!tex->surface.width||!tex->surface.height||
       tex->surface.width>8192||tex->surface.height>8192)return tex;
    originalW=tex->surface.width;originalH=tex->surface.height;
    originalImage=reinterpret_cast<uintptr_t>(tex->surface.image);originalCaller=caller;
    if(controlScope())controlQuad.bound=tex->surface.width==854&&tex->surface.height==480&&
        unsigned(tex->surface.format)==52&&tex->compMap==0x00000005u&&
        ((swapDesc.surface.width==192&&swapDesc.surface.height==192)||hdSupportedSize(swapDesc.surface.width,swapDesc.surface.height))&&
        swapDesc.compMap==0x00010205u;
    didBind=true;++swapBinds;
    return &swapDesc;
}
static void finishSwap(void* drawInfo) {
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    const bool bound=didBind.load();
    replayOwner=0;swapOwner=0;
    if(bound) {
        ++swapReturned;
        if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&
           pad.info==reinterpret_cast<uintptr_t>(drawInfo)&&state==recording) {
            pad.swapped=true;
            if(pad.selector){ /* Retained background belongs to a native selector, not live gameplay. */ }
            else if(pad.zoomHeld){ /* Keep the picture, but do not accept map touches on old coordinates. */ }
            else if(pad.frozen){pad.frozenDrawn=true;frozenMapTick=uint32_t(OSGetTime());if(!frozenNoticeShown.exchange(true))frozenNoticePending=true;}
            else {
                frozenScanTick=0; // a real new native map draw is ready
                if(liveRoute&&touchZoomEnabled){
                    pad.touchMapReady=true;
                    touchMapTick=uint32_t(OSGetTime());
                }
            }
        }
    }
}
static SelectorOverlayTicket takeSelectorOverlay(){
    const auto tid=routeDrcOwner.load();
    if(!pad.selector||!pad.swapped||!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return {};
    const auto* layout=currentLayout(tid);
    if(!layout||layout->pass!=9||layout->step!=1||!isPadSize(layout->target)){++selectorOverlayGuard;return {};}
    const auto t=freshSelectorOverlay(inspectUI(),tid);
    if(!t.root)++selectorOverlayGuard;
    return t;
}
static bool selectorOverlayScanReady(uint32_t now){
    const auto tick=selectorOverlayReadyTick.load();
    if(!tick||now-tick>uint32_t(OSMillisecondsToTicks(100)))return false;
    return selectorOverlayRoot(inspectUI())!=0;
}
static bool suppressText(void* p,void* drawInfo,uintptr_t caller) {
    if(previewMode.load()!=textureRouteMode||state!=recording||caller!=previewTextCaller.load())return false;
    const auto owner=routeDrcOwner.load(std::memory_order_relaxed);
    if(!owner)return false;
    const auto pane=reinterpret_cast<uintptr_t>(p),info=reinterpret_cast<uintptr_t>(drawInfo);
    const auto known=routeTextPane.load(std::memory_order_relaxed);
    if(known&&known!=pane)return false;
    if(owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!pad.swapped||pad.info!=info||
       !named(pane,"T_Text_00")||!visiblePane(pane))return false;
    const auto v=drawSlots(pane);
    const bool hide=v.valid&&!v.delta&&!v.selfDelta&&v.draw==paneEntry.address&&v.drawSelf==previewTextSelf;
    if(hide){
        routeTextPane=pane;pad.swapped=false;++textSuppressed;
        // This frame already sampled the live map and suppressed stock text.
        // Touch permission follows the proven map draw, independent of artwork.
        if(liveRoute&&touchZoomEnabled&&!pad.frozen) {pad.touchMapReady=true;touchMapTick=uint32_t(OSGetTime());if(frozenNoticeShown.load())frozenNoticeShown=false;}
    }
    return hide;
}
static void copyPaneName(char (&out)[25],uintptr_t pane) {
    out[0]=0;
    if(!dataPtr(pane))return;
    for(unsigned i=0;i<24;++i) {
        auto a=pane+0x80+i;
        if((i==0||(a&3u)==0)&&!mapped(a))break;
        unsigned c=*reinterpret_cast<const volatile unsigned char*>(a);
        if(!c)break;
        out[i]=c>=32&&c<127?char(c):'?';out[i+1]=0;
    }
}
// One native callback tree per map mode. Parent IDs are the live call ancestry, not guessed offsets.
struct FeatureVisit {
    bool active=false;
    unsigned previous=featureNone;
    FeatureVisit(void* p,void* info,uintptr_t caller) {
        const auto owner=featureOwner.load(std::memory_order_relaxed);
        if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
        auto& f=features[featureMode];
        previous=featureCurrent;active=true;
        if(f.paneCount>=featurePaneMax){++f.paneOverflow;featureCurrent=featureNone;return;}
        featureCurrent=f.paneCount++;
        auto& row=f.panes[featureCurrent];row={};
        row.pane=reinterpret_cast<uintptr_t>(p);row.info=reinterpret_cast<uintptr_t>(info);
        row.caller=caller;row.parent=previous;
        copyPaneName(row.name,row.pane);
        if(dataPtr(row.pane)) {
            readWord(row.pane+0x44,row.attrs);
            readWord(row.pane+0x1C,row.x);readWord(row.pane+0x20,row.y);
            readWord(row.pane+0x34,row.sx);readWord(row.pane+0x38,row.sy);
        }
    }
    ~FeatureVisit(){if(active)featureCurrent=previous;}
};
static void featureTexture(const GX2Texture* t,uint32_t unit,uintptr_t caller) {
    const auto owner=featureOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||
       featureCurrent==featureNone||!t)return;
    auto& f=features[featureMode];
    if(f.bindCount>=featureBindMax){++f.bindOverflow;return;}
    const auto& x=t->surface;
    f.binds[f.bindCount++]={featureCurrent,unit,unsigned(x.format),unsigned(x.tileMode),x.pitch,
                           caller,metadata(x),featureTarget};
}
static void featureColor(const GX2ColorBuffer* b) {
    const auto owner=featureOwner.load(std::memory_order_relaxed);
    if(owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&b)featureTarget=metadata(b->surface);
}
static void traceCandidate(const GX2Surface& surf,uintptr_t caller) {
    const auto tid=traceOwner.load(std::memory_order_relaxed);
    if(!tid||tid!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=tracePane.load(std::memory_order_relaxed);
    for(unsigned i=0;i<traceUsed;++i)if(bindPanes[i].pane==pane&&bindPanes[i].caller==caller){
        ++bindPanes[i].count;bindPanes[i].source=metadata(surf);return;
    }
    if(traceUsed>=sizeof bindPanes/sizeof bindPanes[0]){++traceOverflow;return;}
    auto& r=bindPanes[traceUsed++];r={};r.pane=pane;r.caller=caller;r.source=metadata(surf);r.count=1;
    copyPaneName(r.name,pane);
}
static void observePane(void* p,void* drawInfo,uintptr_t caller) {
    const auto pane=reinterpret_cast<uintptr_t>(p);
    const unsigned kind=(pane==watchedMap.load()&&pane)?1:(pane==watchedIcon.load()&&pane)?2:0;
    if(!kind&&!drcInterest.load())return;
    if(lock.test_and_set()){++drops;return;}
    if(state!=recording){lock.clear();return;}
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    LayoutRecord* layout=currentLayout(tid);
    if(!layout){lock.clear();return;}
    previewObserve(kind,pane,reinterpret_cast<uintptr_t>(drawInfo),caller,tid,*layout);
    if(!kind) {
        if(layout->step!=1||!isPadSize(layout->target)||layout->drcSamples>=maxDrcSamplesPerPass) {
            lock.clear();return;
        }
        ++layout->drcSamples;++current.drcPaneSamples;
    } else if(kind==1)++current.mapDraws;
    else ++current.iconDraws;
    unsigned i=0;
    for(;i<paneUsed;++i) {
        const auto& r=paneRows[i];
        if(r.kind==kind&&r.step==layout->step&&r.pass==layout->pass&&r.pane==pane&&r.caller==caller)break;
    }
    if(i==paneUsed) {
        if(paneUsed==maxPaneRows){++paneOverflow;lock.clear();return;}
        auto& r=paneRows[paneUsed++];r={};
        r.kind=kind;r.step=layout->step;r.pass=layout->pass;r.w=layout->target.w;r.h=layout->target.h;
        r.pane=pane;r.caller=caller;
        copyPaneName(r.name,pane);r.slots=drawSlots(pane);
    }
    auto& r=paneRows[i];++r.count;
    r.info=reinterpret_cast<uintptr_t>(drawInfo);
    r.infoValid=dataPtr(r.info)&&mapped(r.info);
    readWord(pane+0x44,r.attrs);
    lock.clear();
}
static void begin(unsigned requested=0) {
    if(lock.test_and_set())return;
    if(state==idle) {
        if(requested==0&&!ensureFeatureBuffer()){lock.clear();return;}
        used=0; drops=0; current={}; lastTarget={}; callerUsed=callerOverflow=0;
        layoutUsed=layoutOverflow=layoutReadFailures=scopeMisses=0;
        paneUsed=paneOverflow=0;
        previewMode=0;preview={};previewRequest=requested;previewArmed=previewCancelled=0;
        previewTVFrames=previewPairs=previewRoots=previewBackgrounds=previewSkipMode=previewSkipGuard=0;
        previewAttempts=previewMapReturned=previewIconReturned=0;
        replayBinds=replayUnit0=replayCandidates=replayTargets=replayDraws=replayIndexed=replayImmediate=replayLists=replayDirectLists=0;
        traceFrames=traceUsed=traceOverflow=0;
        featureLastMode=featureNone;featureStable=0;featureCurrent=featureNone;
        for(unsigned i=0;i<2;++i){
            featureDone[i]=false;
            if(features) {
                features[i].paneCount=features[i].bindCount=features[i].paneOverflow=features[i].bindOverflow=features[i].seen=0;
                features[i].map=features[i].icon=0;features[i].target={};features[i].pass=0;
            }
        }
        capturePane=0;sourceDesc={};sourceUpdates=0;swapPrepared=swapGuard=textSuppressed=0;
        publishedCount=publishBusy=routePasses=routeBgCalls=routeNoSource=routeExpired=routeBusy=routeModeSkip=routeIdentitySkip=routeReuse=0;
        routeBgPane=routeTextPane=0;lastUsedSerial=0;sourceMisses=bgMisses=0;
        liveRoute=false;
        if(!routeSourceLock.test_and_set()){published={};routeSourceLock.clear();}
        bgBinds=bgUnit0=swapBinds=swapReturned=0;originalW=originalH=0;originalImage=originalCaller=0;
        ++generation;
        collectModules();
        checkSwitch=checkAddress(translateText(switchSite),true);
        checkCreation=checkAddress(translateText(creationSite),true);
        checkMapUpdate=checkAddress(translateText(0x02F5F8A4),false);
        checkLayout=checkAddress(translateText(layoutSite),true);
        checkGlobal=checkAddress(translateData(screenMgrGlobal),false);
        checkControl=checkAddress(reinterpret_cast<uintptr_t>(&controlWord),true);
        switchWord=checkSwitch.word;creationWord=checkCreation.word;
        verified=checkSwitch.read&&checkCreation.read&&switchWord==switchExpected&&creationWord==creationExpected;
        selectDataRoots();
        if(!layoutRegistered) {
            auto ui=inspectUI();
            if(!verified)layoutReason="signature-mismatch";
            else if(!ui.icon.nameOK||!ui.map.nameOK||!ui.modeOK||ui.mapMode>1)layoutReason="UI-not-ready";
            else if(!checkLayout.read||!checkLayout.physical)layoutReason="entry-unreadable";
            // Patcher relocates one instruction. Only a known-safe standard PPC prologue is allowed.
            else if(!safePrologue(checkLayout.word))layoutReason="unsupported-entry-word";
            else {
                layoutOriginalWord=checkLayout.word;
                installLayout();
            }
        }
        const auto ui=inspectUI();
        watchedMap=ui.map.nameOK?ui.map.ptr:0;
        watchedIcon=ui.icon.nameOK?ui.icon.ptr:0;
        mapSlots=ui.map.nameOK?drawSlots(ui.map.ptr):DrawSlots{};
        iconSlots=ui.icon.nameOK?drawSlots(ui.icon.ptr):DrawSlots{};
        paneEntry=checkAddress(translateText(paneDrawSite),true);
        if(!paneRegistered) {
            if(!layoutActive) paneReason="layout-inactive";
            else if(!ui.icon.nameOK||!ui.map.nameOK) paneReason="pane-names-unverified";
            else if(!paneEntry.read||!paneEntry.physical) paneReason="entry-unreadable";
            else if((!mapSlots.valid||mapSlots.draw!=paneEntry.address)&&
                    (!iconSlots.valid||iconSlots.draw!=paneEntry.address)) paneReason="no-matching-vtable-slot";
            else if(!safePrologue(paneEntry.word)) paneReason="unsupported-entry-word";
            else {
                paneOriginalWord=paneEntry.word;
                installPane();
            }
        }
        previewRootCaller=translateText(0x03C54500u)+4; // verified DRC RootPane caller, 0.0.54
        previewTextCaller=translateText(0x03C4ABA0u)+4; // verified Pane::Draw child caller, 0.0.54
        markerCutCaller=translateText(0x03A34D78u)+4; // verified actual native cut-pane caller in 0.0.63
        previewTextSelf=translateText(0x03C4CB34u); // verified DRC text virtual DrawSelf, 0.0.54
        backgroundSelf=translateText(0x03C486A0u); // verified native picture DrawSelf, 0.0.54
        captureTextureCaller=translateText(0x03C5815Cu)+4; // verified P_MapCapture_00 bind, 0.0.57
        if(requested&&layoutActive&&paneActive&&verified&&ui.map.nameOK&&ui.icon.nameOK&&ui.modeOK&&
           mapSlots.valid&&iconSlots.valid&&mapSlots.delta==0&&iconSlots.delta==0&&
           mapSlots.draw==paneEntry.address&&iconSlots.draw==paneEntry.address&&
           previewRootCaller.load()>4&&previewTextCaller.load()>4&&previewTextSelf) {
            if(requested!=textureRouteMode)installMetrics();
            previewArmed=requested;previewMode=requested;
        }
        if(requested==textureRouteMode&&!previewArmed){lock.clear();return;}
        liveRoute=requested==textureRouteMode;
        start=OSGetTime(); next=start+OSMillisecondsToTicks(500);
        state=recording;
    }
    lock.clear();
}
static void target(const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(state!=recording || !b || unsigned(slot)!=0)return;
    if(!liveRoute)featureColor(b);
    else if(markerOwner.load(std::memory_order_relaxed))markerColor(b);
    // Mode 4 uses the actual layout pass target; the expensive global last-bind heuristic is unnecessary.
    if(previewMode.load()==textureRouteMode)return;
    if(insideReplay())++replayTargets;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording)lastTarget=metadata(b->surface);
    lock.clear();
}
static void texture(const GX2Texture* t,uint32_t unit,uintptr_t caller) {
    if(state!=recording||!t)return;
    const bool live=liveRoute.load();
    if(!live)featureTexture(t,unit,caller);
    // Normal live route has no per-texture marker instrumentation.
    if(live&&(unit||caller!=captureTextureCaller||(!captureOwner.load()&&!traceOwner.load())))return;
    const bool replay=!live&&insideReplay();
    if(replay){++replayBinds;if(!unit)++replayUnit0;}
    if(unit)return;
    auto& s=t->surface;
    if(s.width!=192||s.height!=192||unsigned(s.format)!=0x19||
       s.pitch!=192||s.depth!=1||unsigned(s.aa)||!s.image||
       unsigned(s.tileMode)!=4||s.imageSize<147456)return;
    if(live) {
        if(lock.test_and_set())return;
        if(state==recording)captureSource(t,caller);
        lock.clear();return;
    }
    if(replay)++replayCandidates;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording) {
        ++current.candidates;
        current.candidate=metadata(s);
        current.target=lastTarget;
        observeCaller(0,caller,lastTarget);
        associateLayout(lastTarget);
        traceCandidate(s,caller);
        captureSource(t,caller);
        if(lastTarget.h==480&&(lastTarget.w==854||lastTarget.w==864))++current.padTargets;
        else if(lastTarget.w>=1000)++current.tvTargets;
        else ++current.otherTargets;
    }
    lock.clear();
}
static void sample(OSTime now) {
    if(used>=maxRows){state=ready;return;}
    current.ms=unsigned(OSTicksToMilliseconds(now-start));
    current.ui=inspectUI();
    watchedMap=current.ui.map.nameOK?current.ui.map.ptr:0;
    watchedIcon=current.ui.icon.nameOK?current.ui.icon.ptr:0;
    rows[used++]=current;
    current={}; next=now+OSMillisecondsToTicks(500);
    if(used>=maxRows||now-start>=OSMillisecondsToTicks(10000))state=ready;
}
static void scan(const GX2ColorBuffer* b,GX2ScanTarget dst,uintptr_t caller) {
    if(state!=recording||!b||liveRoute)return;
    if(lock.test_and_set()){++drops;return;}
    if(state==recording) {
        if(dst==GX2_SCAN_TARGET_DRC){++current.drc;current.drcSurface=metadata(b->surface);observeCaller(2,caller,current.drcSurface);}
        else if(dst==GX2_SCAN_TARGET_TV){++current.tv;current.tvSurface=metadata(b->surface);observeCaller(1,caller,current.tvSurface);}
        auto now=OSGetTime();
        if(now>=next)sample(now);
    }
    lock.clear();
}
// The v109 trace confirms finalizer 03055864 returns native stage 4
// with actual map/spawn pointers from the producer's 02EDB904 caller.
static void armDepartureMirror(uintptr_t caller,uintptr_t mgr) {
    if(!enabled||!liveRoute||state!=recording||!loadingMirrorReady.load()||
       loadingMirrorState.load()||warpLink(caller)!=0x02edb904u)return;
    const auto root=translateData(travelStateGlobal);
    uint32_t stage=0,map=0,spawn=0;
    if(!root||readPtr(root)!=mgr||!readWord(mgr+0x40808u,stage)||stage!=4u||
       !readWord(mgr+0x40c70u,map)||!map||!readWord(mgr+0x40c74u,spawn)||!spawn)return;
    const uint32_t now=uint32_t(OSGetTime());
    loadingArmTick=now;loadingActiveTick=now;loadingMirrorTick=0;loadingTvMapTick=0;
    loadingSawGap=false;loadingHandoffTick=0;
    ++loadingDepartures;loadingMirrorState=3;
}
// The v106/v109 travel logs identify this exact scene-request caller,
// flags=2, mode=0 after the game commits a real native destination.
static void armLoadingMirror(uintptr_t caller,uint32_t flags,uint32_t mode) {
    if(!enabled||!liveRoute||state!=recording||!loadingMirrorReady.load()||
       warpLink(caller)!=0x02138828u||flags!=2u||mode!=0u)return;
    const uint32_t now=uint32_t(OSGetTime());
    const bool departing=loadingMirrorState.load()==3;
    loadingArmTick=now;loadingActiveTick=departing?now:0;loadingTvMapTick=0;
    loadingSawGap=false;loadingHandoffTick=0;
    if(!departing)loadingMirrorTick=0;
    ++loadingArms;loadingMirrorState=departing?2u:1u;
}
static void stopLoadingMirror() {
    if(loadingMirrorState.exchange(0)>=2)++loadingReturns;
    loadingMirrorTick=0;loadingTvMapTick=0;loadingHandoffTick=0;loadingSawGap=false;
}
// 0 original scan, 1 replace stock DRC transfer, 2 mirror this TV scan.
// During arrival, retain the existing loading scan buffers without
// copying TV gameplay or stale stock DRC output over them. Resume normal
// scanout on the first fresh Slate draw, with a bounded fallback.
static unsigned loadingScanAction(const GX2ColorBuffer* b,GX2ScanTarget dst) {
    auto phase=loadingMirrorState.load(std::memory_order_relaxed);
    if(!phase)return 0;
    if(!enabled||!liveRoute||state!=recording||!loadingMirrorReady.load()){stopLoadingMirror();return 0;}
    const uint32_t now=uint32_t(OSGetTime()),mapTick=touchMapTick.load(),tvTick=loadingTvMapTick.load();
    const bool mapFresh=mapTick&&now-mapTick<=uint32_t(OSMillisecondsToTicks(150));
    const bool tvFresh=tvTick&&now-tvTick<=uint32_t(OSMillisecondsToTicks(150));
    if(phase==1){
        if(now-loadingArmTick.load()>uint32_t(OSMillisecondsToTicks(12000))){stopLoadingMirror();return 0;}
        if(dst!=GX2_SCAN_TARGET_TV||mapFresh)return 0;
        loadingActiveTick=now;loadingSawGap=!tvFresh;loadingMirrorState=phase=2;
    }
    if(phase==3){
        // The committed travel animation is allowed to mirror even if the
        // old Slate still has a fresh frame. Wait for the real scene request.
        if(now-loadingActiveTick.load()>uint32_t(OSMillisecondsToTicks(25000))){stopLoadingMirror();return 0;}
    }else if(phase==2){
        if(now-loadingActiveTick.load()>uint32_t(OSMillisecondsToTicks(120000))){stopLoadingMirror();return 0;}
        if(!mapFresh&&!tvFresh)loadingSawGap=true;
        // Do not confuse the departing location's last frame with arrival:
        // native loading must have interrupted both map rendering paths.
        if(loadingSawGap.load()&&now-loadingArmTick.load()>=uint32_t(OSMillisecondsToTicks(250))){
            if(mapFresh){stopLoadingMirror();return 0;}
            if(tvFresh&&loadingMirrorTick.load()){
                loadingHandoffTick=now;loadingMirrorState=phase=4;++loadingHandoffs;
            }
        }
    }
    if(phase==4){
        if(mapFresh||now-loadingHandoffTick.load()>uint32_t(OSMillisecondsToTicks(2000))){
            stopLoadingMirror();return 0;
        }
        return dst==GX2_SCAN_TARGET_DRC?1u:0u;
    }
    if(dst==GX2_SCAN_TARGET_DRC){
        const auto copied=loadingMirrorTick.load();
        return copied&&now-copied<=uint32_t(OSMillisecondsToTicks(150))?1u:0u;
    }
    if(dst!=GX2_SCAN_TARGET_TV||!b||!b->surface.image)return 0;
    const auto& surf=b->surface;
    if(surf.width<1000||surf.width>1920||surf.height<560||surf.height>1080)return 0;
    return 2;
}
// Inventory may use a different native layout pass from the map. Observe
// two fixed registry entries only after an ordinary Plus from a live Slate
// or a mirrored map, then confirm the receiver at final TV scan submission.
static uintptr_t inventorySlot(const UI& ui,unsigned slot) {
    if(!ui.manager||ui.count<=slot||ui.count>256)return 0;
    const auto array=readPtr(ui.manager+0x18);
    return array?readPtr(array+slot*4):0;
}
static void captureEquipFocus(uint32_t tick,unsigned xy) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||equipTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){equipTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||equipFocusCount>=12||
       (equipFocusCount&&equipFocusRows[equipFocusCount-1].tick==tick))return;
    auto& row=equipFocusRows[equipFocusCount++];row={};row.tick=tick;row.xy=xy;
    const auto ui=inspectUI();row.receiver=inventorySlot(ui,0x2e);
    if(!row.receiver)return;
    row.item=readPtr(row.receiver+0x1b80);
    if(row.item){readWord(row.item+8,row.type);readWord(row.item+0x14,row.flag);traceCString(readPtr(row.item+0x18),row.name);}
}
static void captureEquipPouch(EquipSnapshot& snap) {
    // WiiXLaunch v208 PauseMenuDataMgr list and PouchItem offsets.
    const auto global=translateData(0x10469978u);
    const auto mgr=global?readPtr(global):0;
    uint32_t offset=0;
    if(!mgr||!readWord(mgr+0x58,offset)||offset>0x100u||(offset&3u))return;
    const auto sentinel=mgr+0x4c;
    auto link=readPtr(mgr+0x50);
    snap.pouch=mgr;
    for(unsigned i=0;i<420&&link&&link!=sentinel;++i){
        if(link<offset)break;
        const auto item=link-offset;
        uint32_t type=0,value=0,flag=0;
        if(!dataPtr(item)||!readWord(item+8,type)||type>9||
           !readWord(item+0x10,value)||!readWord(item+0x14,flag))break;
        ++snap.walked;
        if(type<=6&&snap.pouchCount<160){
            auto& row=snap.items[snap.pouchCount];
            if(traceCString(readPtr(item+0x18),row.name)&&row.name[0]){
                row.ptr=item;row.type=type;row.index=i;row.value=value;row.equipped=(flag>>24)&255;
                ++snap.pouchCount;
            }
        }
        const auto next=readPtr(link+4);
        if(next==link)break;
        link=next;
    }
}
static void observeNativeEquip(unsigned kind,uintptr_t caller,uintptr_t frame,
                               unsigned a,unsigned b,unsigned c,unsigned d,unsigned e){
    if(travelTraceState.load(std::memory_order_relaxed)!=1||!equipTraceSession.load(std::memory_order_relaxed))return;
    if(equipTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){equipTraceGate.clear();}} unlock;
    if(travelTraceState.load()!=1||equipNativeCount>=48)return;
    if(kind==2&&warpLink(caller)==0x02EB3A48u)return;
    auto& row=equipNativeEvents[equipNativeCount++];row={};
    row.kind=kind;row.ms=uint32_t(OSTicksToMilliseconds(uint32_t(OSGetTime())-travelTraceStart));
    row.serial=equipPressCount;row.caller=warpLink(caller);row.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    row.argc=kind==1?5u:3u;row.args[0]=a;row.args[1]=b;row.args[2]=c;row.args[3]=d;row.args[4]=e;
    if(kind==1&&dataPtr(c))traceCString(readPtr(c),row.name);
    uintptr_t sp=0;uint32_t lr=0;
    if(warpStackLink(frame,sp)&&readWord(sp+4,lr)&&lr==caller){
        while(row.stackCount<8){
            uintptr_t next=0;if(!warpStackLink(sp,next)||!readWord(next+4,lr)||!warpLink(lr))break;
            row.stack[row.stackCount++]=warpLink(lr);sp=next;
        }
    }
}
static void captureEquipSnapshot(uint32_t now) {
    const auto serial=equipTraceActive.load(std::memory_order_relaxed);
    if(!serial||travelTraceState.load(std::memory_order_relaxed)!=1||
       retainedMenuButton.load()!=VPAD_BUTTON_PLUS||preGameMirror.load()||loadingMirrorState.load())return;
    if(equipTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){equipTraceGate.clear();}} unlock;
    if(serial!=equipTraceActive.load()||serial>equipPressCount||travelTraceState.load()!=1)return;
    auto& press=equipPresses[serial-1];
    const auto age=uint32_t(OSTicksToMilliseconds(uint32_t(now-press.tick)));
    if(press.snapshotCount>=2||age<(press.snapshotCount?400u:100u)||age>850u)return;
    const auto ui=inspectUI();
    if(!ui.manager||ui.count<=0x2f||ui.count>256)return;
    auto& snap=press.snapshots[press.snapshotCount++];
    snap.ms=age;snap.manager=ui.manager;snap.receiver=inventoryReceiver.load();
    snap.count=ui.count<equipRegistryMax?ui.count:equipRegistryMax;
    for(unsigned i=0;i<snap.count;++i){
        auto& slot=snap.slots[i];slot.ptr=inventorySlot(ui,i);
        if(slot.ptr){readWord(slot.ptr+0xc,slot.type0);readWord(slot.ptr+0x10,slot.type1);}
    }
    captureEquipPouch(snap);
    for(unsigned i=0;i<2;++i){
        auto& rec=snap.receivers[i];rec.ptr=inventorySlot(ui,0x2e + i);
        if(!rec.ptr||!dataPtr(snap.slots[0x2e + i].type0)||!dataPtr(snap.slots[0x2e + i].type1))continue;
        // 0x2e owns the item-grid layout, 0x2f the gear details.
        const unsigned extent=i==0?0x1f64u:0x200u;
        for(unsigned j=0;j<extent/4;++j){
            uint32_t word=0;const bool ok=readWord(rec.ptr+j*4,word);
            if(j<equipWords){rec.valid[j]=ok;rec.words[j]=word;}
            if(!ok||!dataPtr(word)||snap.refCount>=160)continue;
            for(unsigned k=0;k<snap.pouchCount;++k)if(word==snap.items[k].ptr){
                auto& r=snap.refs[snap.refCount++];r.offset=j*4;r.index=snap.items[k].index;r.slot=0x2e + i;break;
            }
        }
    }
}
static void requestPopupSelectionProbe(unsigned key,uint32_t now){
    if(travelTraceState.load()!=1||retainedMenuButton.load()!=VPAD_BUTTON_PLUS)return;
    if(popupSelectionGate.test_and_set())return;
    if(popupSelectionCount<popupProbeMax){popupSelectionKey=key;popupSelectionTick=now;}
    popupSelectionGate.clear();
}
static void capturePopupSelectionProbe(uint32_t now){
    const auto t=popupSelectionTick.load();
    if(!t||travelTraceState.load()!=1||retainedMenuButton.load()!=VPAD_BUTTON_PLUS||
       now-t<uint32_t(OSMillisecondsToTicks(220))||now-t>uint32_t(OSMillisecondsToTicks(700))||
       popupSelectionGate.test_and_set())return;
    struct Unlock{~Unlock(){popupSelectionGate.clear();}} unlock;
    if(popupSelectionTick.load()!=t||popupSelectionCount>=popupProbeMax)return;
    const auto ui=inspectUI();
    const auto action=inventorySlot(ui,0x3a),cursor=inventorySlot(ui,0x44);
    if(!action||!named(action+0x1fb8,"RootPane")||readPtr(action+0x1fb8+0xc))return;
    auto& snap=popupSelectionProbe[popupSelectionCount++];snap={};
    snap.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    snap.key=popupSelectionKey.load();snap.phase=equipAutoPhase.load();snap.popup=action;snap.cursor=cursor;
    snap.hitX=float(equipAutoLabelX.load())/10.0f;snap.hitY=float(equipAutoLabelY.load())/10.0f;
    snap.mask=inventoryCornerMask;
    for(unsigned i=0;i<4;++i){
        snap.cornersX[i]=inventoryCornerX[i];snap.cornersY[i]=inventoryCornerY[i];
        const auto last=equipPopupRowTick[i].load();snap.rowAge[i]=last?uint32_t(OSTicksToMilliseconds(uint32_t(now-last))):0xffffffffu;
    }
    const auto ft=equipAutoFocusTick.load();snap.focusAge=ft?uint32_t(OSTicksToMilliseconds(uint32_t(now-ft))):0xffffffffu;
    for(unsigned i=0;i<popupProbeWords;++i)snap.valid[i]=readWord(action+4*i,snap.words[i]);
    if(cursor&&named(cursor+0x3b8,"RootPane")&&!readPtr(cursor+0x3b8+0xc))
        for(unsigned i=0;i<cursorProbeWords;++i)snap.cursorValid[i]=readWord(cursor+4*i,snap.cursorWords[i]);
    popupSelectionTick=0;
}
static void recordEquipEdge(uint32_t now) {
    if(travelTraceState.load()!=1||retainedMenuButton.load()!=VPAD_BUTTON_PLUS)return;
    requestPopupSelectionProbe(VPAD_BUTTON_A,now);
    if(equipTraceGate.test_and_set())return;
    if(travelTraceState.load()==1&&equipPressCount<equipPressMax){
        auto& press=equipPresses[equipPressCount++];
        memset(&press,0,sizeof press);press.tick=now;press.xy=menuTouchXY.load();press.edgeReceiver=inventoryReceiver.load();press.menuKind=menuTouchKind.load();equipTraceSession=true;equipTraceActive=equipPressCount;
    }
    equipTraceGate.clear();
}
static bool inventoryRootFor(const UI& ui,uintptr_t& receiver,uintptr_t& root){
    receiver=inventorySlot(ui,0x2e);root=0;
    uint32_t vt0=0,vt1=0;
    if(!receiver||!readWord(receiver+0xc,vt0)||!readWord(receiver+0x10,vt1))return false;
    // The trace proves this exact live vtable pair; accept it as well as
    // the relocated link-address pair. Both words and root must match.
    if(!((vt0==0x1074D84Cu&&vt1==0x1074DE5Cu)||
         (vt0==translateData(0x1024D84Cu)&&vt1==translateData(0x1024DE5Cu))))return false;
    root=receiver+0x234cu;
    return named(root,"RootPane")&&!readPtr(root+0xc);
}
static bool currentInventoryDraw(uint32_t now){
    const auto tick=inventoryLiveTick.load();
    return tick&&now-tick<=uint32_t(OSMillisecondsToTicks(360));
}
static void observeInventoryRoot(void* pane,void* info){
    const auto root=inventoryLiveRoot.load(std::memory_order_relaxed);
    if(root&&reinterpret_cast<uintptr_t>(info)==root-0x3e8u&&retainedMenuButton.load()==VPAD_BUTTON_PLUS){
        const auto p=reinterpret_cast<uintptr_t>(pane);
        // Leaf grid page rendering is stronger evidence than the animated
        // root's visibility flag, which can be clear during valid draws.
        if((p==root&&visiblePane(root))||(named(p,"Pa_PagePorch_00")&&visiblePane(p)))
            inventoryLiveTick=uint32_t(OSGetTime());
    }
}
// Verify the selected object against the actual owned pouch list. No savedata
// or actor mutations; the original game still performs both menu actions.
static unsigned equippableSelected(uintptr_t receiver,uintptr_t& item){
    item=readPtr(receiver+0x1b80);
    uint32_t type=0,flag=0,offset=0;
    if(!item||!readWord(item+8,type)||!readWord(item+0x14,flag))return 25;
    if(type>6||((flag>>24)&255u)||((flag>>16)&255u)!=1)return 27;
    if(type==2){uint32_t quantity=0;if(!readWord(item+0x10,quantity)||!quantity)return 27;}
    const auto global=translateData(0x10469978u),mgr=global?readPtr(global):0;
    if(!mgr||!readWord(mgr+0x58,offset)||offset>0x100u||(offset&3u))return 26;
    const auto sentinel=mgr+0x4c;auto link=readPtr(mgr+0x50);
    for(unsigned i=0;i<420&&link&&link!=sentinel;++i){
        if(link<offset)break;if(link-offset==item)return 0;
        const auto next=readPtr(link+4);if(next==link)break;link=next;
    }
    return 26;
}
static void sampleEquipAuto(uint32_t now){
    const auto phase=equipAutoPhase.load(std::memory_order_relaxed);
    if(phase!=1&&phase!=3)return;
    if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS||preGameMirror.load()||loadingMirrorState.load()||!slateWanted.load())return;
    const auto grid=equipAutoGridTick.load();
    if(phase==1&&(!grid||now-grid>uint32_t(OSMillisecondsToTicks(250)))){equipDiag(28);return;}
    if(phase==1&&now-equipAutoStart.load()<uint32_t(OSMillisecondsToTicks(70)))return;
    const auto last=equipAutoItemTick.load();
    if(last&&now-last<uint32_t(OSMillisecondsToTicks(34)))return;
    const auto ui=inspectUI();uintptr_t receiver=0,root=0,item=0;
    if(!inventoryRootFor(ui,receiver,root)){equipDiag(24);return;}
    // The confirmed cursor draw belongs to the inventory. Bind the same
    // native receiver used by the successful EQUIP_FOCUS trace, not the
    // optional mirror bookkeeping pointer.
    if(phase==1){inventoryLiveRoot=root;inventoryReceiver=receiver;inventoryRegistry=ui.manager;inventoryLiveTick=now;}
    const unsigned reject=equippableSelected(receiver,item);
    if(reject){equipDiag(reject);if(reject==27)resetEquipAuto();return;}
    const auto popup=inventorySlot(ui,0x3a);
    if(popup&&named(popup+0x1fb8,"RootPane")&&!readPtr(popup+0x1fb8+0xc))
        equipAutoPopupInfo=popup+0x1bd0;
    const auto cursor=inventorySlot(ui,0x44);
    if(cursor&&named(cursor+0x3b8,"RootPane")&&!readPtr(cursor+0x3b8+0xc)&&
       named(cursor+0x460,"Pa_Cursor_00")&&readPtr(cursor+0x460+0xc)==cursor+0x3b8)
        equipAutoCursorInfo=cursor+0x1c4;
    if(phase==1){
        // Require two snapshots of the same item after cursor movement settles.
        if(equipAutoItem.load()==item&&last)equipAutoReady=now;
        else {equipAutoItem=item;equipAutoReady=0;}
    } else {
        if(item!=equipAutoItem.load()){equipDiag(9);resetEquipAuto();return;}
        equipAutoReady=now;
    }
    equipAutoItemTick=now;
}
static void clearInventoryMirror() {
    inventoryIntentTick=0;inventoryReceiver=0;inventoryRegistry=0;inventoryLiveRoot=0;inventoryLiveTick=0;resetEquipAuto();
    inventoryBefore32=0;inventoryBefore33=0;
}
static void armInventoryMirror() {
    if(!enabled||!liveRoute||state!=recording||!menuMirrorReady.load()||loadingMirrorState.load()||inventoryReceiver.load())return;
    const auto now=uint32_t(OSGetTime()),map=touchMapTick.load(),menu=menuCopyTick.load(),frozen=frozenMapTick.load();
    if((!map||now-map>uint32_t(OSMillisecondsToTicks(150)))&&(!menu||now-menu>uint32_t(OSMillisecondsToTicks(150)))&&
       (!frozen||now-frozen>uint32_t(OSMillisecondsToTicks(150))))return;
    const auto ui=inspectUI();
    if(!ui.manager||ui.count<=0x21||ui.count>256)return;
    inventoryRegistry=ui.manager;inventoryBefore32=inventorySlot(ui,0x2e);inventoryBefore33=inventorySlot(ui,0x2f);
    uintptr_t receiver=0,root=0;if(inventoryRootFor(ui,receiver,root))inventoryLiveRoot=root;
    inventoryType32=0;inventoryType33=0;inventoryMiss=0;inventoryIntentTick=now;
}
static bool inventoryScanReady(uint32_t now) {
    if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS)return false;
    const auto ui=inspectUI();uintptr_t receiver=0,root=0;
    if(!inventoryRootFor(ui,receiver,root))return false;
    if(inventoryLiveRoot.load()!=root){inventoryLiveRoot=root;inventoryLiveTick=0;}
    if(!currentInventoryDraw(now))return false;
    inventoryReceiver=receiver;inventoryRegistry=ui.manager;
    return true;
}
// The last DRC scan buffer already contains the retained map. Do not copy
// TV or a placeholder over it in the short gap before a real map returns.
static bool holdFrozenScan(uint32_t now) {
    const auto last=frozenScanTick.load(),intent=inventoryIntentTick.load(),menu=interiorMenuTick.load();
    return last&&now-last<=uint32_t(OSMillisecondsToTicks(500))&&
        !retainedMenuButton.load()&&!inventoryReceiver.load()&&
        !(intent&&now-intent<=uint32_t(OSMillisecondsToTicks(4000)))&&
        !(menu&&now-menu<=uint32_t(OSMillisecondsToTicks(1500)));
}
static void sampleWorldOpenZoom(uint32_t now){
    const auto request=worldZoomRequest.load();
    if(!request||retainedMenuButton.load()!=VPAD_BUTTON_MINUS||
       now-request>uint32_t(OSMillisecondsToTicks(2400)))return;
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=1||!ui.map.nameOK||!ui.icon.nameOK||!visiblePane(ui.map.ptr))return;
    const auto field=stockChild(ui.map.ptr,"N_Field_00");
    const auto sr=field?stockChild(field,"N_MapSR_00"):0;
    const auto terrain=sr?stockChild(sr,"N_MapT_00"):0;
    float m[12]{};
    if(!terrain||!readAffine(terrain+0x48,m)||m[0]<0.005f||m[0]>8.0f||
       std::fabs(m[0]-m[5])>0.002f||std::fabs(m[1])+std::fabs(m[4])>0.01f)return;
    worldZoomScale=m[0];worldZoomFrame=now;
}
static bool cameraRegistryReceiver(const UI& ui,uintptr_t& camera){
    camera=inventorySlot(ui,4);if(camera)cameraLastSlot=camera;
    uint32_t a=0,b=0;
    // Registry slot 4 is AppCamera. Confirm an actual allocated receiver
    // and its native interface pointers; do not use a HUD pointer pane.
    return camera&&dataPtr(camera)&&readWord(camera+0xc,a)&&readWord(camera+0x10,b)&&
        dataPtr(a)&&dataPtr(b)&&mapped(a)&&mapped(b);
}
static void armCameraMirror(uint32_t now){
    if(!enabled||!liveRoute||state!=recording||!slateWanted.load()||retainedMenuButton.load()||
       preGameMirror.load()||loadingMirrorState.load()||promptState.load()||directRequestEpoch.load()||
       cameraMirrorReceiver.load())return;
    // Only a newly created camera receiver may acquire the mirror. This
    // deliberately fails closed if a version retains the receiver while inactive.
    if(inventorySlot(inspectUI(),4))return;
    cameraIntentTick=now;
}
static unsigned cameraScanAction(const GX2ColorBuffer* b,GX2ScanTarget dst,uint32_t now){
    auto receiver=cameraMirrorReceiver.load();
    const auto intent=cameraIntentTick.load();
    if(!receiver&&!intent)return 0;
    if(!enabled||!liveRoute||state!=recording||!slateWanted.load()||retainedMenuButton.load()||
       preGameMirror.load()||loadingMirrorState.load()||promptState.load()||directRequestEpoch.load()){
        stopCameraMirror();return 0;
    }
    if(dst==GX2_SCAN_TARGET_TV){
        if(!receiver&&now-intent>uint32_t(OSMillisecondsToTicks(1500))){cameraIntentTick=0;return 0;}
        uintptr_t camera=0;
        if(!cameraRegistryReceiver(inspectUI(),camera)|| (receiver&&camera!=receiver)){
            if(camera)++cameraSlotRejects;
            if(receiver)stopCameraMirror();
            return 0;
        }
        if(!b||!b->surface.image||b->surface.width<1000||b->surface.width>1920||
           b->surface.height<560||b->surface.height>1080)return 0;
        if(!receiver){cameraMirrorReceiver=camera;cameraIntentTick=0;++cameraMirrorOpens;}
        touchMapTick=0;menuTouchKind=0;frozenScanTick=0;
        return 2;
    }
    if(dst==GX2_SCAN_TARGET_DRC&&receiver){
        const auto copied=menuCopyTick.load();
        if(copied&&now-copied<=uint32_t(OSMillisecondsToTicks(150)))return 1;
    }
    return 0;
}
static unsigned menuScanAction(const GX2ColorBuffer* b,GX2ScanTarget dst) {
    if(!menuMirrorReady.load(std::memory_order_relaxed)||!enabled||!slateWanted.load()||
       (!preGameMirror.load()&&(!liveRoute||state!=recording))||loadingMirrorState.load(std::memory_order_relaxed)){
        stopCameraMirror();
        if(menuFrameTick.load(std::memory_order_relaxed))menuFrameTick=0;
        if(menuCopyTick.load(std::memory_order_relaxed))menuCopyTick=0;
        return 0;
    }
    const auto now=uint32_t(OSGetTime());
    if(preGameMirror.load()&&slateWanted.load()){
        const auto map=touchMapTick.load();
        if(map&&now-map<=uint32_t(OSMillisecondsToTicks(150))){
            preGameMirror=false;preGameHoldTick=0;menuCopyTick=0;
        } else {
            const auto nativeMap=autoMapTick.load(),copied=menuCopyTick.load();
            auto hold=preGameHoldTick.load();
            if(!hold&&nativeMap&&now-nativeMap<=uint32_t(OSMillisecondsToTicks(1000))&&copied&&state==recording) {
                preGameHoldTick=hold=now;
            }
            if(hold&&now-hold<=uint32_t(OSMillisecondsToTicks(2000)))return dst==GX2_SCAN_TARGET_DRC?1u:0u;
            if(dst==GX2_SCAN_TARGET_DRC)return copied&&now-copied<=uint32_t(OSMillisecondsToTicks(150))?1u:0u;
            if(dst==GX2_SCAN_TARGET_TV&&b&&b->surface.image&&b->surface.width>=1000&&b->surface.width<=1920&&
               b->surface.height>=560&&b->surface.height<=1080)return 2;
            return 0;
        }
    }
    if(state!=recording||!liveRoute)return 0;
    // Do not overwrite a freshly isolated native GamePad selector with the
    // ordinary full-screen TV mirror. If replay is absent, stock mirror wins.
    if(selectorOverlayScanReady(now)){
        menuTouchKind=1;menuCopyTick=now;
        if(dst==GX2_SCAN_TARGET_TV)menuFrameTick=0;
        return 0;
    }
    if(const auto camera=cameraScanAction(b,dst,now))return camera;
    if(dst==GX2_SCAN_TARGET_TV){
        if(worldZoomRequest.load())sampleWorldOpenZoom(now);
        captureEquipSnapshot(now);
        capturePopupSelectionProbe(now);
        const bool liveInventory=inventoryScanReady(now);
        if(equipAutoPhase.load()==1||equipAutoPhase.load()==3)sampleEquipAuto(now);
        const auto frame=menuFrameTick.exchange(0),placeholder=placeholderTick.load();
        const bool mapMenu=frame&&now-frame<=uint32_t(OSMillisecondsToTicks(150));
        // A missing DRC text draw is not a menu transition: the native
        // opacity animation can reach zero while TV still publishes the map.
        const auto source=gameplaySourceTick.load(),intent=inventoryIntentTick.load();
        const bool gameplaySource=source&&now-source<=uint32_t(OSMillisecondsToTicks(150));
        const bool inventoryIntent=inventoryReceiver.load()||(intent&&now-intent<=uint32_t(OSMillisecondsToTicks(4000)));
        const bool fallback=placeholder&&now-placeholder<=uint32_t(OSMillisecondsToTicks(150))&&!touchMapTick.load()&&
            (!gameplaySource||inventoryIntent);
        if(mapMenu||inventoryIntent||retainedMenuButton.load())frozenScanTick=0;
        else if(holdFrozenScan(now)){menuCopyTick=0;return 0;}
        if((!mapMenu&&!fallback&&!liveInventory)||!b||!b->surface.image||
           b->surface.width<1000||b->surface.width>1920||b->surface.height<560||b->surface.height>1080){
            // Preserve the last confirmed inventory copy across short draw gaps;
            // do not copy a gameplay frame while the inventory is not visible.
            if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS||!currentInventoryDraw(now)){
                menuTouchKind=0;menuCopyTick=0;
            }
            return 0;
        }
        // Use existing confirmed map/Plus intent evidence; do not inspect
        // an inventory object from the input hook.
        const auto requested=retainedMenuButton.load();
        menuTouchKind=requested==VPAD_BUTTON_PLUS?2u:(mapMenu?1u:
            (requested==VPAD_BUTTON_MINUS?0u:(inventoryReceiver.load()||inventoryIntent?2u:0u)));
        return 2;
    }
    if(dst==GX2_SCAN_TARGET_DRC){
        const auto map=touchMapTick.load(),copied=menuCopyTick.load(),frozen=frozenMapTick.load();
        if(retainedMenuButton.load()==VPAD_BUTTON_PLUS&&currentInventoryDraw(now)&&copied&&now-copied<=uint32_t(OSMillisecondsToTicks(360)))return 1;
        if(map&&now-map<=uint32_t(OSMillisecondsToTicks(150))){frozenScanTick=0;menuCopyTick=0;return 0;}
        if(frozen&&now-frozen<=uint32_t(OSMillisecondsToTicks(150))){
            const auto last=frozenScanTick.load();
            if(last&&int32_t(frozen-last)<=0&&holdFrozenScan(now))return 1;
            frozenScanTick=now;menuCopyTick=0;return 0;
        }
        if(holdFrozenScan(now))return 1;
        return copied&&now-copied<=uint32_t(OSMillisecondsToTicks(150))?1u:0u;
    }
    return 0;
}
static void timeout() {
    if(state!=recording||liveRoute||lock.test_and_set())return;
    if(state==recording&&OSGetTime()-start>=OSMillisecondsToTicks(12000))sample(OSGetTime());
    lock.clear();
}
static uintptr_t requestBranchTarget(uintptr_t pc,uint32_t w) {
    if((w&0xfc000002u)!=0x48000000u)return 0;
    const uint32_t bits=w&0x03fffffcu;
    const int64_t disp=(bits&0x02000000u)?int64_t(bits)-0x04000000ll:int64_t(bits);
    const int64_t dest=int64_t(pc)+disp;
    return dest>0&&dest<=0xffffffffll?uintptr_t(dest):0;
}
static bool routeEntryMatches(unsigned kind,const TravelGuardReport& g) {
    static constexpr uint32_t finalize[]={0x7C0802A6u,0x9421FFF0u,0x93E1000Cu,0x7C7F1B78u,
        0x93C10008u,0x90010014u,0x3D601098u,0x816B0850u};
    static constexpr uint32_t dispatch[]={0x7C0802A6u,0x9421FFF0u,0x93E1000Cu,0x7C7F1B78u,
        0x93C10008u,0x90010014u,0x3FDF0004u,0x841E0808u};
    if(kind>=2||g.entryMask!=0xffu)return false;
    const auto* expected=kind?dispatch:finalize;
    for(unsigned i=0;i<8;++i)if(g.entryWords[i]!=expected[i])return false;
    return true;
}
static bool install();
static bool installDiagnostics();
static bool installScanHook();
static bool installTargetHook();
static bool installMarkerModelHook();
static bool installControlDrawHook();
static bool installResolutionHooks();
static bool installTravelHooks();
static void installEquipHooks();
static bool installSensorPixelHook();
static bool installProQueryHook();
static bool installTravelPollHook();
static bool installTravelSceneHook();
static bool installLoadingFinalizerHook();
static bool installDirectHook();
// v77 direct event-action OpenMap opened an unclosable menu on hardware.
// Never invoke it. Deliver the same ordinary Minus button edge the game
// handles itself, so its own pause/menu entry/exit lifecycle remains intact.
static bool requestStockMap(bool terrainEdit=false,bool pinRoute=false) {
    if(openMapGate.test_and_set())return false;
    struct Unlock { ~Unlock(){openMapGate.clear();} } unlock;
    if(!markerTrial||!liveRoute||state!=recording){debugNote("Slate: enable live markers first",2.0f);return false;}
    if(actionProbeGate.test_and_set()){debugNote("Slate: selection busy; retry",1.0f);return false;}
    const auto target=actionTarget;actionProbeGate.clear();
    const uint32_t now=uint32_t(OSGetTime());
    if(!target.valid||(terrainEdit&&target.markerPane)||(pinRoute&&!target.pinRoute)||target.epoch!=actionSelectionEpoch.load()||
       ((!target.markerPane||!selectionNoticeActive)&&now-target.tick>uint32_t(OSMillisecondsToTicks(8000)))) {
        debugNote("Slate: tap a marker or terrain first, then TV+R",2.0f);return false;
    }
    const auto ui=inspectUI();
    if(!freshZoomMap(ui)||ui.mapManager!=target.mapManager||ui.map.ptr!=target.mapPane||
       !ui.map.nameOK||!ui.icon.nameOK) {
        debugNote("Slate: return to live gameplay first",2.0f);return false;
    }
    if(lastOpenMapTick&&now-lastOpenMapTick<uint32_t(OSMillisecondsToTicks(1000)))return false;
    // Retain the target across the stock Minus transition. A separate
    // release/re-hold of TV+R is required before any analog input is sent.
    stockActionState=0;stockPanTarget=target;stockPanRequestTick=now;autoStockFrame={};autoRoute={};
    stockSmoothPhase=0;stockSmoothStrength=0;
    stockPanModeTick=stockPanHoldTick=stockPanPulseTick=stockPanNeutralTick=0;stockPanCheckError=0;
    stockPanPulseMs=stockPanPulseCount=stockPanMisses=stockPanNoMotion=stockPanLastPulseMs=0;
    stockPanStickX=stockPanStickY=stockPanPrevDx=stockPanPrevDy=stockPanGain=0;
    stockPanReleased=false;stockPanFrameTick=0;stockPanState=1;
    ++actionSelectionEpoch;lastOpenMapTick=now;selectionInStock=selectionNoticeActive.load();
    if(!terrainEdit&&!pinRoute)debugNote("Slate: opening stock map; release then hold TV+R to center",3.0f);
    return true;
}
static void stopStockPan(const char* message=nullptr) {
    stockPanState=0;
    if(!stockActionState.load())stockPanFrameTick=0;
    if(message)debugNote(message,3.0f);
}
static void completeStockAlignment(uint32_t now,float error) {
    // The hardware-proven v83 single-use native action ticket is unchanged.
    stockActionTick=now;stockActionEpoch=actionSelectionEpoch.load();
    stockActionState=1;stockPanState=0;
    char msg[112];snprintf(msg,sizeof msg,"Slate: cursor aligned (%.1f). Release TV+R; TV+A for action",double(error));
    if(liveSelectorPhase.load()!=3)debugNote(msg,3.0f);
}
static float smoothClamp(float v,float lo,float hi) {return v<lo?lo:v>hi?hi:v;}
// Closed-loop soft landing. Velocity is measured once per real rendered
// frame, not per VPAD poll; otherwise fast polls make the pan appear stalled.
// The native cursor/camera still owns every position and its own damping.
// Result: 0 driving/settling, 1 stable arrival, 2 no measurable progress.
// Only trust the native selection receiver and a self-consistent marker
// record. This is a read-only hint; never disable or patch game snapping.
static uintptr_t glideSelectedMarker(const UI& ui) {
    if(!ui.modeOK||ui.mapMode!=1||!ui.screen)return 0;
    const auto receiver=readMapReceiver(ui.screen);
    if(!receiver)return 0;
    const auto wrapper=readPtr(receiver+0x2a8u);
    const auto record=wrapper?readPtr(wrapper+8u):0;
    return record&&readPtr(record)==wrapper?wrapper:0;
}
// Same native affine feedback as ordinary full-map touch navigation.
// Capture at the end of a rendered frame, under the existing pan try-lock.
static void publishAutoStockAim(){
    if(liveSelectorPhase.load()!=3||(!stockPanState.load()&&!stockActionState.load())||
       openMapGate.test_and_set())return;
    struct Unlock {~Unlock(){openMapGate.clear();}} unlock;
    if(liveSelectorPhase.load()!=3)return;
    const auto ui=inspectUI();const auto epoch=actionSelectionEpoch.load();
    if(!ui.modeOK||ui.mapMode!=1||!ui.map.nameOK||!ui.icon.nameOK||
       ui.mapManager!=stockPanTarget.mapManager||ui.map.ptr!=stockPanTarget.mapPane||
       !visiblePane(ui.map.ptr)||!ui.screen)return;
    // Keep the original, hardware-working stock cursor coordinates, but
    // sample them on a completed draw rather than on every input read.
    const auto aim=sampleStockAim(ui,stockPanTarget,true);
    if(!aim.valid)return;
    autoStockFrame={uint32_t(OSGetTime()),epoch,ui.screen,0,aim.cursor,glideSelectedMarker(ui),0,0,aim};
}
static StockAim freshAutoStockAim(const UI& ui,uint32_t now){
    if(autoStockFrame.tick&&autoStockFrame.epoch==actionSelectionEpoch.load()&&
       autoStockFrame.screen==ui.screen&&
       now-autoStockFrame.tick<=uint32_t(OSMillisecondsToTicks(120)))return autoStockFrame.aim;
    // An unobserved render pass must not break the hardware-proven route.
    // Use the original guarded feedback once for the latest native frame.
    const auto frame=stockPanFrameTick.load();
    if(!frame||now-frame>uint32_t(OSMillisecondsToTicks(120)))return {};
    const auto aim=sampleStockAim(ui,stockPanTarget,true);
    if(aim.valid)autoStockFrame={frame,actionSelectionEpoch.load(),ui.screen,0,aim.cursor,glideSelectedMarker(ui),0,0,aim};
    return aim;
}
static unsigned advanceCursorGlide(CursorGlide& g,uint32_t now,uint32_t frame,
                                    float dx,float dy,float tolerance,uintptr_t marker,float& outX,float& outY) {
    const float d=std::sqrt(dx*dx+dy*dy);
    outX=outY=0;
    if(!std::isfinite(d)||!frame)return 2;
    if(!g.started){
        g.started=true;g.frame=frame;g.x=dx;g.y=dy;g.best=d;g.drive=now;g.progress=now;
    }
    const bool intermediate=d>std::fmax(46.0f,tolerance*4.0f);
    const bool markerChange=marker!=g.marker;
    if(intermediate&&markerChange&&(marker||g.marker))g.passTick=now;
    g.marker=marker;
    if(frame!=g.frame){
        const auto ms=uint32_t(OSTicksToMilliseconds(uint32_t(frame-g.frame)));
        if(ms>=8&&ms<=150){
            const float vx=smoothClamp((g.x-dx)/float(ms),-4.0f,4.0f);
            const float vy=smoothClamp((g.y-dy)/float(ms),-4.0f,4.0f);
            const float blend=g.velocity?smoothClamp(float(ms)/80.0f,0.18f,0.65f):1.0f;
            // A snap discontinuously relocates the focus. Do not treat
            // that position jump as real camera momentum and brake for it.
            if(intermediate&&markerChange){g.vx*=0.70f;g.vy*=0.70f;}
            else {g.vx+=(vx-g.vx)*blend;g.vy+=(vy-g.vy)*blend;g.velocity=true;}
            if(g.x*dx+g.y*dy<0.0f&&d<tolerance*3.0f)g.reverse=now;
        }else if(ms>150){g.velocity=false;g.vx=g.vy=0;}
        g.x=dx;g.y=dy;g.frame=frame;
        if(d+0.65f<g.best){g.best=d;g.progress=now;}
    }
    const float speed=g.velocity?std::sqrt(g.vx*g.vx+g.vy*g.vy):0.0f;
    const float closing=d>0.001f&&g.velocity?(dx*g.vx+dy*g.vy)/d:0.0f;
    const float coast=smoothClamp(closing*105.0f,0.0f,155.0f);
    const float remaining=d-tolerance;
    const float current=std::sqrt(g.outX*g.outX+g.outY*g.outY);
    if(d<=tolerance&&current<0.055f&&speed<0.055f){
        if(!g.settle)g.settle=now;
        if(now-g.settle>=uint32_t(OSMillisecondsToTicks(100))){g.outX=g.outY=0;return 1;}
    }else g.settle=0;
    // Ease into a slow approach over a wider region instead of holding
    // 65% stick nearly to the target and then dropping to neutral.
    float u=smoothClamp((remaining-coast*0.65f)/150.0f,0.0f,1.0f);
    u=u*u*(3.0f-2.0f*u);
    float want=g.floor+(1.0f-g.floor)*u;
    // Predictive soft braking. Coast only when native movement is actually
    // measured, otherwise use the adaptive low-speed drive.
    if(remaining<=0.0f)want=0.0f;
    else if(closing>0.025f&&coast>0.0f)
        want*=smoothClamp((remaining-coast*0.35f)/(coast*0.65f+8.0f),0.0f,1.0f);
    if(g.reverse){
        if(now-g.reverse<uint32_t(OSMillisecondsToTicks(85))||
           (speed>0.075f&&now-g.reverse<uint32_t(OSMillisecondsToTicks(240))))want=0;
        else {g.reverse=0;g.best=d;g.progress=now;g.floor=0.32f;}
    }
    // A native dead zone may make a gentle command ineffective. Raise its
    // floor only after observed lack of motion; don't jump to a high pulse.
    const auto stalled=now-g.progress;
    // Carry through a native object pickup instead of briefly slowing to
    // its snapped focus. Only apply away from the destination; the final
    // easing curve and intentional object targeting stay intact.
    if(intermediate&&marker&&closing<0.045f&&current>0.30f&&
       stalled>uint32_t(OSMillisecondsToTicks(85)))g.passTick=now;
    if(intermediate&&g.passTick&&now-g.passTick<uint32_t(OSMillisecondsToTicks(150))){
        const float t=smoothClamp((d-46.0f)/55.0f,0.0f,1.0f);
        const float carry=0.38f+0.52f*t;
        want=std::fmax(want,carry);
    }
    if(remaining>0.0f&&!g.reverse&&speed<0.025f&&stalled>uint32_t(OSMillisecondsToTicks(220))){
        const float ms=float(OSTicksToMilliseconds(stalled));
        g.floor=smoothClamp(0.32f+(ms-220.0f)*0.00075f,0.32f,0.72f);
        want=std::fmax(want,g.floor);
        if(stalled>uint32_t(OSMillisecondsToTicks(1350)))return 2;
    }
    float tx=0,ty=0;
    if(want>0&&d>0.001f){tx=dx/d*want;ty=dy/d*want;}
    const auto elapsed=uint32_t(OSTicksToMilliseconds(uint32_t(now-g.drive)));
    const float dt=smoothClamp(float(elapsed),1.0f,55.0f);g.drive=now;
    const bool braking=want<current;
    const float alpha=1.0f-std::exp(-dt/(braking?36.0f:78.0f));
    g.outX+=(tx-g.outX)*alpha;g.outY+=(ty-g.outY)*alpha;
    if(want==0&&std::fabs(g.outX)+std::fabs(g.outY)<0.018f)g.outX=g.outY=0;
    outX=g.outX;outY=g.outY;return 0;
}
// Continuous normal stick input with live cursor-relative feedback. A
// velocity estimate predicts the game's own remaining coast: it does not
// set any camera/object position. The fixed 5s overall limit is unchanged.
// Returns false only after a neutral settle, handing control to v83's
// already hardware-proven pulse controller for precision recovery.
static bool serviceSmoothApproach(VPADStatus& p,uint32_t now,float dx,float dy,float error,float tolerance) {
    if(stockSmoothPhase==3)return false;
    if(!stockSmoothPhase) {
        if(error<=tolerance){completeStockAlignment(now,error);return true;}
        stockSmoothPhase=1;stockSmoothStart=stockSmoothSample=stockSmoothProgress=now;
        stockSmoothDx=dx;stockSmoothDy=dy;stockSmoothVx=stockSmoothVy=0;
        stockSmoothBest=stockSmoothInitial=error;
        stockSmoothStrength=0.90f;stockSmoothVelocity=false;
        stockSmoothBrake=0;
    }
    // Units per millisecond. Estimate the displacement of target MINUS
    // cursor, not camera bounds. Ignore implausibly old/short intervals.
    const uint32_t elapsed=uint32_t(OSTicksToMilliseconds(uint32_t(now-stockSmoothSample)));
    const float moveX=stockSmoothDx-dx,moveY=stockSmoothDy-dy;
    const float movedSq=moveX*moveX+moveY*moveY;
    const bool crossed=stockSmoothDx*dx+stockSmoothDy*dy<0.0f;
    if(elapsed>=10&&elapsed<=150) {
        const float vx=smoothClamp(moveX/float(elapsed),-4.0f,4.0f);
        const float vy=smoothClamp(moveY/float(elapsed),-4.0f,4.0f);
        if(stockSmoothVelocity) {
            stockSmoothVx=0.60f*stockSmoothVx+0.40f*vx;
            stockSmoothVy=0.60f*stockSmoothVy+0.40f*vy;
        } else {
            stockSmoothVx=vx;stockSmoothVy=vy;stockSmoothVelocity=true;
        }
        stockSmoothDx=dx;stockSmoothDy=dy;stockSmoothSample=now;
    } else if(elapsed>150) {
        stockSmoothVx=stockSmoothVy=0;stockSmoothVelocity=false;
        stockSmoothDx=dx;stockSmoothDy=dy;stockSmoothSample=now;
    }
    if(stockSmoothPhase==2) {
        const uint32_t quiet=now-stockSmoothBrake;
        // Wait one final settle, rather than stop after every sweep.
        if(quiet<uint32_t(OSMillisecondsToTicks(250))||
           (movedSq>0.75f*0.75f&&quiet<uint32_t(OSMillisecondsToTicks(500))))return true;
        if(error<=tolerance){completeStockAlignment(now,error);return true;}
        stockSmoothPhase=3;stockSmoothStrength=0;
        debugNote("Slate: fine alignment",1.0f);
        return false;
    }
    if(error+0.75f<stockSmoothBest) {
        stockSmoothBest=error;stockSmoothProgress=now;
    }
    const float speed=std::sqrt(stockSmoothVx*stockSmoothVx+stockSmoothVy*stockSmoothVy);
    const float closing=error>0?(dx*stockSmoothVx+dy*stockSmoothVy)/error:0;
    const bool approaching=closing>0.005f&&closing>speed*0.60f;
    // Allow a conservative 140 ms of coast in the approach direction;
    // require directed live movement before predictive braking.
    const float brakeDistance=approaching?smoothClamp(closing*140.0f,0.0f,160.0f):0.0f;
    const uint32_t driving=now-stockSmoothStart;
    const bool stalled=now-stockSmoothProgress>uint32_t(OSMillisecondsToTicks(400));
    const bool diverged=error>stockSmoothInitial+smoothClamp(stockSmoothInitial*0.35f,12.0f,100.0f);
    const bool closeUnobserved=stockSmoothInitial<=25.0f&&driving>=uint32_t(OSMillisecondsToTicks(100))&&
                                 stockSmoothBest>=stockSmoothInitial-0.75f;
    if(error<=tolerance||crossed||(approaching&&error<=tolerance+brakeDistance)||
       stalled||diverged||closeUnobserved||driving>uint32_t(OSMillisecondsToTicks(2500))) {
        stockSmoothPhase=2;stockSmoothBrake=now;stockSmoothStrength=0;
        return true; // real neutral, let the stock camera decelerate
    }
    // Drive continuously across ordinary VPAD reads. Keep the v82 proven
    // 0.90 magnitude until motion is observed, then gently taper toward
    // 0.65 as the predicted remaining distance falls. Do not send tiny
    // near-dead-zone values; the pulse fallback handles the last few units.
    float desired=0.90f;
    if(approaching&&driving>=uint32_t(OSMillisecondsToTicks(100))) {
        const float remaining=error-tolerance-brakeDistance;
        desired=0.65f+0.25f*smoothClamp(remaining/100.0f,0.0f,1.0f);
    }
    const float step=smoothClamp(float(elapsed)*0.0025f,0.025f,0.10f);
    stockSmoothStrength+=smoothClamp(desired-stockSmoothStrength,-step,step);
    if(stockPanState.load()==3&&error>0.0f) {
        p.leftStick.x=dx/error*stockSmoothStrength;p.leftStick.y=dy/error*stockSmoothStrength;
    }
    return true;
}
// The selected map marker is a native wrapper. Only recognize the
// confirmed town/shop classes, not shrines, pins, stamps or objectives.
static bool autoTownBuilding(uintptr_t wrapper,const ActionTarget& target){
    if(!wrapper||readPtr(wrapper)!=wrapper+0x28u)return false;
    const auto record=readPtr(wrapper+8u);
    if(!record||readPtr(record)!=wrapper)return false;
    const auto pane=wrapper+0x80u;
    if((target.shrine.markerValid&&target.shrine.record==record)||target.markerPane==pane)return false;
    char name[25]{};copyPaneName(name,pane);
    if(strncmp(name,"Pa_MapIcon",10))return false;
    const auto kind=name+10;
    return !strncmp(kind,"Shop",4)||!strncmp(kind,"Labo",4)||
           !strncmp(kind,"House",5)||!strncmp(kind,"Building",8)||
           !strncmp(kind,"Village",7)||!strncmp(kind,"Town",4)||
           !strncmp(kind,"Yadoya",6)||!strncmp(kind,"Stable",6);
}
static void serviceStockPan(VPADStatus& p,bool requestMinus) {
    if(requestMinus||!stockPanState.load(std::memory_order_relaxed)||openMapGate.test_and_set())return;
    struct Unlock { ~Unlock(){openMapGate.clear();} } unlock;
    unsigned stage=stockPanState.load();
    if(!stage)return;
    const uint32_t now=uint32_t(OSGetTime()),held=p.hold|p.trigger;
    const uint32_t chord=VPAD_BUTTON_TV|VPAD_BUTTON_R;
    const bool automatic=liveSelectorPhase.load()==3;
    const bool holding=automatic||((held&chord)==chord);
    if(!holding||automatic)stockPanReleased=true;
    if(!liveRoute||state!=recording||!markerTrial||
       now-stockPanRequestTick>uint32_t(OSMillisecondsToTicks(automatic?autoRouteLimitMs:15000))) {
        stopStockPan();return;
    }
    // Any manual control, menu switch, touch, or exit cancels rather than
    // fighting the user. Never inject a stick into an unverified UI.
    if((held&~((automatic?0u:chord)|stockRepeatMask))||std::fabs(p.leftStick.x)>0.15f||std::fabs(p.leftStick.y)>0.15f||
       std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f||
       p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched) {
        stopStockPan();return;
    }
    const auto ui=inspectUI();
    const uint32_t frame=stockPanFrameTick.load(),mapTick=touchMapTick.load();
    const bool liveSlate=mapTick&&now-mapTick<uint32_t(OSMillisecondsToTicks(150));
    const bool fullMap=ui.modeOK&&ui.mapMode==1&&ui.map.nameOK&&ui.icon.nameOK&&
        ui.mapManager==stockPanTarget.mapManager&&frame&&
        now-frame<uint32_t(OSMillisecondsToTicks(120))&&!liveSlate;
    if(!fullMap) {
        stockPanModeTick=0;
        if(stage>=2){
            if(!automatic){stopStockPan();return;}
            if(!autoRoute.missing)autoRoute.missing=now;
            if(now-autoRoute.missing>uint32_t(OSMillisecondsToTicks(500)))stopStockPan();
        }
        return;
    }
    autoRoute.missing=0;
    if(!stockPanModeTick)stockPanModeTick=now;
    if(now-stockPanModeTick<uint32_t(OSMillisecondsToTicks(300)))return;
    if(stage==1) {
        if(!stockPanReleased||(!automatic&&holding))return;
        stockPanState=2;stage=2;
        if(!automatic)debugNote("Slate: hold TV+R to center on selected point",2.0f);
    }
    if(!holding) {
        if(stage==3)stockPanState=2;
        stockPanHoldTick=stockPanPulseTick=stockPanNeutralTick=0;
        stockPanPulseMs=stockPanMisses=stockPanNoMotion=0;stockSmoothPhase=0;stockSmoothStrength=0;return;
    }
    const auto aim=automatic?freshAutoStockAim(ui,now):sampleStockAim(ui,stockPanTarget);
    if(!aim.valid) {
        // An opening frame may still be settling. Wait without injecting
        // movement; the overall bounded map-entry watchdog still applies.
        if(automatic)return;
        stopStockPan("Slate: cursor/target not verified; manual map remains available");return;
    }
    const float dx=aim.targetXY[0]-aim.cursorXY[0],dy=aim.targetXY[1]-aim.cursorXY[1];
    const float error=std::sqrt(dx*dx+dy*dy);
    if(!std::isfinite(error)){stopStockPan();return;}
    constexpr float tolerance=6.0f; // native layout units, visual hardware test required
    if(stage==2&&automatic){
        // Do not start the stick while the Minus transition is still
        // restoring the full-map camera/zoom or Link's initial focus.
        // Require consecutive fresh native samples of BOTH the projected
        // world target and the actual cursor, not just mapMode==1.
        auto& g=autoRoute;
        const auto sample=autoStockFrame.tick;
        if(!sample||sample==g.entryFrame)return;
        const bool stable=g.entryFrame&&
            std::fabs(aim.targetXY[0]-g.entryX)<=2.5f&&std::fabs(aim.targetXY[1]-g.entryY)<=2.5f&&
            std::fabs(aim.cursorXY[0]-g.entryCursorX)<=2.5f&&std::fabs(aim.cursorXY[1]-g.entryCursorY)<=2.5f&&
            std::fabs(aim.terrainScale-g.entryScale)<=0.001f&&autoStockFrame.marker==g.entryMarker;
        if(!stable){g.entryStable=now;g.entrySamples=1;}
        else ++g.entrySamples;
        g.entryFrame=sample;g.entryX=aim.targetXY[0];g.entryY=aim.targetXY[1];
        g.entryCursorX=aim.cursorXY[0];g.entryCursorY=aim.cursorXY[1];
        g.entryScale=aim.terrainScale;g.entryMarker=autoStockFrame.marker;
        if(g.entrySamples<4||now-g.entryStable<uint32_t(OSMillisecondsToTicks(180))||
           now-stockPanRequestTick<uint32_t(OSMillisecondsToTicks(850)))return;
    }
    if(stage==2) {
        stockPanState=3;stockPanHoldTick=now;stockPanPulseMs=stockPanNeutralTick=0;
        stockPanMisses=stockPanPulseCount=stockPanNoMotion=stockPanLastPulseMs=0;stockPanGain=0;
        stockSmoothPhase=0;stockSmoothStrength=0;stockGlide={};
        char msg[112];snprintf(msg,sizeof msg,"Slate: %s cursor distance %.1f",aim.source==1?"marker":"terrain",double(error));
        debugNote(msg,2.0f);
    }
    if(now-stockPanHoldTick>uint32_t(OSMillisecondsToTicks(automatic?autoRouteLimitMs:5000))) {
        stopStockPan("Slate: bounded pan finished; verify cursor");return;
    }
    if(automatic){
        auto& g=autoRoute;
        const auto marker=autoStockFrame.marker;
        const auto selected=marker?readPtr(marker+8u):0;
        const bool pin=stockPanTarget.pinRoute;
        const bool matched=pin&&selected&&stockPanTarget.shrine.markerValid&&
            selected==stockPanTarget.shrine.record;
        // The exact target stays fixed in world coordinates while the
        // game's ordinary right-stick zoom temporarily reduces travel
        // distance and the high-zoom local marker cluster.
        const bool exactPin=pin&&stockPanTarget.shrine.markerValid;
        const bool pinArrived=(matched&&error<=36.0f)||error<=tolerance||
            (!stockPanTarget.shrine.markerValid&&!marker&&error<=10.0f);
        const float scale=aim.terrainScale;
        const auto resetDrive=[&](){
            g.started=false;g.frame=g.drive=g.progress=g.quiet=g.escape=g.escapeLast=0;
            g.flipX=g.flipY=g.courseTick=g.detourTick=0;
            g.buildingPassTick=g.buildingPassLast=0;g.buildingPassMarker=0;
            g.playerPassTick=g.playerPassLast=0;g.playerPassAttempts=g.playerPassFreeFrames=0;
            g.escapes=g.detours=0;g.outX=g.outY=g.closing=0;
        };
        if(exactPin&&!pinArrived&&g.zoomPhase==0&&scale>=0.005f&&
           (error>380.0f||(g.started&&now-g.progress>uint32_t(OSMillisecondsToTicks(550))))){
            g.zoomPhase=1;g.zoomTick=g.zoomProgress=now;
            g.zoomOriginal=g.zoomLast=scale;g.zoomOutDirection=-1;
            g.zoomReversed=false;resetDrive();
        }
        if(g.zoomPhase==1||g.zoomPhase==3){
            const bool outward=g.zoomPhase==1;
            const float eps=std::fmax(0.0004f,g.zoomLast*0.004f);
            if(std::fabs(scale-g.zoomLast)>eps){
                if(outward&&scale>g.zoomLast+eps&&!g.zoomReversed){
                    g.zoomOutDirection=-g.zoomOutDirection;g.zoomReversed=true;
                }
                g.zoomLast=scale;g.zoomProgress=now;
            }
            const bool reduced=scale<g.zoomOriginal*0.85f;
            const bool reached=outward?(reduced&&(error<=220.0f||scale<=g.zoomOriginal*0.34f)):
                                      (g.restoreFromAbove?scale<=g.zoomOriginal*1.015f:scale>=g.zoomOriginal*0.985f);
            const bool expired=now-g.zoomTick>uint32_t(OSMillisecondsToTicks(outward?1800:2200))||
                now-g.zoomProgress>uint32_t(OSMillisecondsToTicks(500));
            if(reached||expired){
                g.zoomPhase=outward?(reduced?2:4):4;
                // If the native zoom moved the wrong way and could not
                // recover, restore before trying another route.
                if(outward&&!reduced&&std::fabs(scale-g.zoomOriginal)>g.zoomOriginal*0.02f){
                    g.zoomPhase=3;g.restoreFromAbove=scale>g.zoomOriginal;
                }
                g.zoomTick=g.zoomProgress=now;g.zoomLast=scale;resetDrive();
                return;
            }
            p.rightStick.y=float((outward||g.restoreFromAbove)?g.zoomOutDirection:-g.zoomOutDirection);
            return;
        }
        if((g.zoomPhase==2||g.zoomPhase==4)&&
           now-g.zoomTick<uint32_t(OSMillisecondsToTicks(170)))return;
        if(g.zoomPhase==2&&(pinArrived||error<=14.0f||
           (g.started&&now-g.progress>uint32_t(OSMillisecondsToTicks(4000))))){
            g.zoomPhase=3;g.restoreFromAbove=scale>g.zoomOriginal;g.zoomTick=g.zoomProgress=now;g.zoomLast=scale;
            resetDrive();return;
        }
        // Exact native pin selection is terminal after original zoom
        // restoration; a pin route never sends A.
        if(pin&&pinArrived){
            stockPanState=0;stockActionState=0;clearSelectionNotice();
            liveSelectorResult=13;liveSelectorPhase=5;return;
        }
        if(!g.started){
            g.started=true;g.drive=g.progress=now;g.best=error;
            g.dx=dx;g.dy=dy;g.ux=error>0.001f?dx/error:0;
            g.uy=error>0.001f?dy/error:0;
            g.courseX=g.ux;g.courseY=g.uy;g.courseTick=now;
            g.detourBest=error;
        }
        const bool newFrame=autoStockFrame.tick!=g.frame;
        const bool switched=marker!=g.marker;
        if(newFrame){
            const float ms=float(OSTicksToMilliseconds(uint32_t(autoStockFrame.tick-g.frame)));
            // A snapped focus jump is not actual velocity. Only predict
            // braking from continuous, marker-free rendered motion.
            if(g.frame&&ms>=8.0f&&ms<=150.0f&&!marker&&!g.marker&&error>0.001f){
                const float measured=((g.dx-dx)*dx+(g.dy-dy)*dy)/(error*ms);
                g.closing=0.65f*g.closing+0.35f*smoothClamp(measured,-4.0f,4.0f);
            }else g.closing=0;
            g.frame=autoStockFrame.tick;g.marker=marker;
            if(error+1.25f<g.best){g.best=error;g.progress=now;}
        }
        const uint32_t stalled=now-g.progress;
        // Closest live zoom only: preserve a continuous native stick
        // departure until Link really loses focus, not merely one animated
        // frame of apparent separation. Never modify native selection state.
        const bool closestTerrain=stockPanTarget.closestZoom&&!pin&&!stockPanTarget.markerPane;
        const bool playerSelected=closestTerrain&&marker&&
            readPtr(marker)==marker+0x28u&&named(marker+0x80u,"Pa_MapIconPlayer_00");
        const bool playerNear=closestTerrain&&aim.playerAnchorValid&&aim.playerCursorDistance<=16.0f;
        const bool playerLatched=playerSelected||playerNear;
        if(newFrame&&g.playerPassTick){
            if(!playerSelected&&aim.playerAnchorValid&&aim.playerCursorDistance>=24.0f)
                ++g.playerPassFreeFrames;
            else g.playerPassFreeFrames=0;
        }
        if(g.playerPassTick&&(!closestTerrain||error<=tolerance+6.0f||
           g.playerPassFreeFrames>=3||
           now-g.playerPassTick>=uint32_t(OSMillisecondsToTicks(650))||
           g.playerPassX*dx+g.playerPassY*dy<=0.0f)){
            g.playerPassTick=0;g.closing=0;g.flipX=g.flipY=0;
        }
        if(closestTerrain&&error>tolerance+6.0f&&newFrame&&!g.playerPassTick&&
           playerLatched&&g.playerPassAttempts<2&&
           (!g.playerPassLast||now-g.playerPassLast>=uint32_t(OSMillisecondsToTicks(750)))){
            g.playerPassTick=g.playerPassLast=now;++g.playerPassAttempts;
            g.playerPassFreeFrames=0;g.playerPassX=dx/error;g.playerPassY=dy/error;
            g.escape=0;g.flipX=g.flipY=0;
        }
        const bool playerPass=g.playerPassTick!=0;
        if(playerPass||playerLatched)g.closing=0;
        // Keep the established forward direction across an incidental town
        // building pickup. Never change native snapping or the final approach.
        const float passThreshold=std::fmax(48.0f,tolerance*4.0f);
        if(error<=passThreshold)g.buildingPassTick=0;
        if(newFrame&&error>passThreshold&&marker&&autoTownBuilding(marker,stockPanTarget)&&
           (!g.buildingPassLast||now-g.buildingPassLast>=uint32_t(OSMillisecondsToTicks(350)))&&
           (switched||stalled>uint32_t(OSMillisecondsToTicks(150)))){
            const float len=std::sqrt(g.ux*g.ux+g.uy*g.uy);
            if(len>0.1f&&(g.ux*dx+g.uy*dy)>0.15f*len*error){
                g.buildingPassTick=g.buildingPassLast=now;g.buildingPassMarker=marker;
                g.buildingPassX=g.ux/len;g.buildingPassY=g.uy/len;
                g.flipX=g.flipY=0;
            }
        }
        const bool buildingPass=g.buildingPassTick&&error>passThreshold&&
           now-g.buildingPassTick<uint32_t(OSMillisecondsToTicks(220))&&
           (g.buildingPassX*dx+g.buildingPassY*dy)>0.15f*error;
        if(!buildingPass)g.buildingPassTick=0;
        // At a proven empty terrain destination, let native damping settle
        // before granting the existing strictly validated single-A ticket.
        if(!pin&&!marker&&!playerSelected&&error<=tolerance){
            g.outX=g.outY=0;
            if(!g.quiet)g.quiet=now;
            if(now-g.quiet>=uint32_t(OSMillisecondsToTicks(120))&&newFrame)
                completeStockAlignment(now,error);
            return;
        }
        g.quiet=0;
        // Escape a nearby wrong focus in one continuous direction, not a
        // fresh correction on each snap. Space attempts out, bound retries.
        if(!playerPass&&!buildingPass&&!g.escape&&marker&&error<85.0f&&error>tolerance&&
           stalled>uint32_t(OSMillisecondsToTicks(180))&&g.escapes<2&&
           (!g.escapeLast||now-g.escapeLast>uint32_t(OSMillisecondsToTicks(350)))){
            g.escape=now;g.escapeLast=now;++g.escapes;
            g.ux=dx/error;g.uy=dy/error;g.flipX=g.flipY=0;
        }
        const bool escaping=g.escape&&now-g.escape<uint32_t(OSMillisecondsToTicks(130));
        if(g.escape&&!escaping)g.escape=0;
        // Stop only after sustained lack of new progress, not after a
        // fixed short travel duration or a transient native marker pickup.
        if(stalled>uint32_t(OSMillisecondsToTicks(pin&&error>90.0f?6500:3300))||
           (!pin&&marker&&error<=tolerance&&stalled>uint32_t(OSMillisecondsToTicks(600)))){
            stopStockPan();return;
        }
        // Distant pin navigation takes a sustained course instead of
        // recomputing both stick axes on every intermediate icon capture.
        // A stalled course gets a bounded offset to break a snap triangle.
        const bool cruise=pin&&error>110.0f;
        if(cruise&&newFrame&&!buildingPass){
            if(error+45.0f<g.detourBest){g.detourBest=error;g.detours=0;}
            if(g.detourTick&&now-g.detourTick>=uint32_t(OSMillisecondsToTicks(650))){
                g.detourTick=0;g.courseTick=0;
            }
            if(!g.detourTick&&stalled>uint32_t(OSMillisecondsToTicks(550))&&
               g.detours<4&&(!g.courseTick||now-g.courseTick>=uint32_t(OSMillisecondsToTicks(450)))){
                // Alternate shallow left/right offsets around the intended
                // route; both retain positive forward movement.
                const float x=dx/error,y=dy/error,sign=(g.detours&1)?-1.0f:1.0f;
                g.courseX=0.8660254f*x-0.5f*sign*y;
                g.courseY=0.8660254f*y+0.5f*sign*x;
                g.detourTick=g.courseTick=now;++g.detours;
            }else if(!g.detourTick&&(!g.courseTick||
                     now-g.courseTick>=uint32_t(OSMillisecondsToTicks(420)))){
                g.courseX=dx/error;g.courseY=dy/error;g.courseTick=now;
            }
            g.ux+=(g.courseX-g.ux)*0.42f;g.uy+=(g.courseY-g.uy)*0.42f;
            g.dx=dx;g.dy=dy;
        }
        if(!cruise){g.detourTick=0;g.courseTick=0;}
        if(newFrame&&!escaping&&!cruise&&!buildingPass&&!playerPass){
            float tx=error>0.001f?dx/error:0,ty=error>0.001f?dy/error:0;
            // Don't fight over the minor axis while the major axis moves
            // through a town's tightly packed native snap targets.
            const float dead=marker?12.0f:5.0f;
            if(std::fabs(dx)<dead&&std::fabs(dy)>dead)tx=0;
            if(std::fabs(dy)<dead&&std::fabs(dx)>dead)ty=0;
            const auto axis=[&](float desired,float& current,uint32_t& flip){
                if(desired*current<0&&std::fabs(current)>0.08f){
                    if(!flip)flip=now;
                    if(now-flip<uint32_t(OSMillisecondsToTicks(marker?180:105)))desired=0;
                }else flip=0;
                const float blend=(switched&&(marker||error<85.0f))?0.14f:0.32f;
                current+=(desired-current)*blend;
            };
            axis(tx,g.ux,g.flipX);axis(ty,g.uy,g.flipY);
            g.dx=dx;g.dy=dy;
        }
        float u=smoothClamp((error-tolerance)/150.0f,0.0f,1.0f);
        u=u*u*(3.0f-2.0f*u);
        float strength=0.38f+0.62f*u;
        if(!marker&&g.closing>0.025f){
            const float coast=smoothClamp(g.closing*85.0f,0.0f,120.0f);
            strength*=smoothClamp((error-tolerance-coast*0.35f)/(coast*0.65f+8.0f),0.0f,1.0f);
        }
        if(marker&&error>85.0f)strength=std::fmax(strength,0.82f);
        if(cruise)strength=1.0f;
        if(escaping)strength=0.72f;
        else if(stalled>uint32_t(OSMillisecondsToTicks(250))&&error>tolerance)
            strength=std::fmax(strength,smoothClamp(0.50f+float(OSTicksToMilliseconds(stalled))*0.00018f,0.50f,0.76f));
        if(buildingPass){
            g.ux=g.buildingPassX;g.uy=g.buildingPassY;
            strength=std::fmax(strength,0.86f);
        }
        if(playerPass){
            g.ux=g.playerPassX;g.uy=g.playerPassY;
            // Apply a sustained ordinary stick, not repeated pulses.
            // Reduce carry near the destination; retain normal soft landing.
            strength=std::fmax(strength,smoothClamp(0.66f+error*0.004f,0.66f,0.88f));
            g.dx=dx;g.dy=dy;
        }
        if(error<=tolerance)strength=0;
        const float dt=smoothClamp(float(OSTicksToMilliseconds(uint32_t(now-g.drive))),1.0f,55.0f);
        g.drive=now;
        const float alpha=1.0f-std::exp(-dt/(strength==0?36.0f:playerPass?42.0f:85.0f));
        const float length=std::sqrt(g.ux*g.ux+g.uy*g.uy);
        const float norm=std::fmax(1.0f,length);
        g.outX+=(g.ux/norm*strength-g.outX)*alpha;
        g.outY+=(g.uy/norm*strength-g.outY)*alpha;
        p.leftStick.x=g.outX;p.leftStick.y=g.outY;
        return;
    }
    if(serviceSmoothApproach(p,now,dx,dy,error,tolerance))return;
    if(stockPanPulseMs) {
        if(!stockPanNeutralTick) {
            const auto elapsed=now-stockPanPulseTick;
            // The v81 one-read pulse was ignored on hardware. Keep the
            // proven v80-strength stick forward across multiple VPAD reads,
            // unless the measured cursor reaches the target early.
            if(elapsed<uint32_t(OSMillisecondsToTicks(stockPanPulseMs))&&error>tolerance) {
                if(stockPanState.load()==3){p.leftStick.x=stockPanStickX;p.leftStick.y=stockPanStickY;}
                return;
            }
            stockPanNeutralTick=now;stockPanSettleDx=dx;stockPanSettleDy=dy;
            return; // pass real neutral, starting the game's own damping
        }
        const auto quiet=now-stockPanNeutralTick;
        const float sx=dx-stockPanSettleDx,sy=dy-stockPanSettleDy;
        const bool settling=sx*sx+sy*sy>0.75f*0.75f;
        stockPanSettleDx=dx;stockPanSettleDy=dy;
        // Measure only after the game's damped cursor/marker displacement
        // has stabilized, with a hard cap on waiting for the next pulse.
        if(quiet<uint32_t(OSMillisecondsToTicks(250))||
           (settling&&quiet<uint32_t(OSMillisecondsToTicks(500))))return;
        const float mx=stockPanPrevDx-dx,my=stockPanPrevDy-dy;
        const float moved=std::sqrt(mx*mx+my*my);
        const float progress=(mx*stockPanPrevDx+my*stockPanPrevDy)/stockPanCheckError;
        const float heldMs=float(OSTicksToMilliseconds(uint32_t(stockPanNeutralTick-stockPanPulseTick)));
        stockPanLastPulseMs=stockPanPulseMs;stockPanPulseMs=stockPanNeutralTick=0;
        if(moved<0.8f)++stockPanNoMotion;
        else {
            stockPanNoMotion=0;
            // Learn response only from observed motion in the commanded
            // direction. A sign reversal or snap must not increase gain
            // based on an unrelated bounds-center change.
            if(progress>0.8f&&heldMs>=1.0f) {
                float observed=progress/heldMs;
                if(observed<0.005f)observed=0.005f;
                if(observed>4.0f)observed=4.0f;
                stockPanGain=stockPanGain>0?0.5f*(stockPanGain+observed):observed;
            }
        }
        if(error+0.75f<stockPanCheckError)stockPanMisses=0;
        else if(++stockPanMisses>=3&&error>tolerance) {
            stopStockPan("Slate: cursor feedback stalled; manual control restored");return;
        }
    }
    if(error<=tolerance){completeStockAlignment(now,error);return;}
    if(stockPanPulseCount>=12){stopStockPan("Slate: bounded pan finished; verify cursor");return;}
    // Re-estimate duration from the actual relative cursor/marker response.
    // Start with >=100 ms at 0.90 (three or more ordinary reads observed
    // at 30 Hz); never revert to a dead-zone/single-read near-target pulse.
    unsigned duration=error>160.0f?180u:error>70.0f?140u:100u;
    if(stockPanGain>0) {
        const float predicted=0.70f*error/stockPanGain;
        duration=predicted<65.0f?65u:predicted>240.0f?240u:unsigned(predicted);
    }
    // If the shorter strong pulse made no measurable change, progressively
    // permit a longer one; only the observed no-motion case can reach 300ms.
    if(stockPanNoMotion) {
        const unsigned retry=stockPanNoMotion>=2?300u:180u;
        if(duration<retry)duration=retry;
    } else if(stockPanMisses&&stockPanLastPulseMs) {
        const unsigned reduced=stockPanLastPulseMs/2<65?65u:stockPanLastPulseMs/2;
        if(duration>reduced)duration=reduced;
    }
    stockPanPulseMs=duration;
    constexpr float strength=0.90f;
    stockPanStickX=dx/error*strength;stockPanStickY=dy/error*strength;
    stockPanPrevDx=dx;stockPanPrevDy=dy;stockPanCheckError=error;
    stockPanPulseTick=now;stockPanNeutralTick=0;++stockPanPulseCount;
    if(stockPanState.load()==3){p.leftStick.x=stockPanStickX;p.leftStick.y=stockPanStickY;}
}
// All samples must be free of unrelated input. Do not touch the player's
// ordinary physical A input when they are not using the explicit chord.
static bool stockActionNeutral(const VPADStatus* b,unsigned count,uint32_t allowed,bool plainA=false) {
    if(!b||!count)return false;
    for(unsigned i=0;i<count;++i) {
        const auto& p=b[i];
        const uint32_t held=p.hold|p.trigger;
        if(!plainA&&(held&VPAD_BUTTON_A)&&!(held&VPAD_BUTTON_TV))return false;
        if((held&~(allowed|stockRepeatMask))||
           !std::isfinite(p.leftStick.x)||!std::isfinite(p.leftStick.y)||
           !std::isfinite(p.rightStick.x)||!std::isfinite(p.rightStick.y)||
           std::fabs(p.leftStick.x)>0.15f||std::fabs(p.leftStick.y)>0.15f||
           std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f||
           p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched)return false;
    }
    return true;
}
static bool stockActionAlive(uint32_t now) {
    return liveRoute&&state==recording&&markerTrial&&stockActionEpoch==actionSelectionEpoch.load()&&
           now-stockActionTick<=uint32_t(OSMillisecondsToTicks(15000));
}
static bool stockActionFullMap(const UI& ui,uint32_t now) {
    const uint32_t frame=stockPanFrameTick.load(),mapTick=touchMapTick.load();
    return ui.modeOK&&ui.mapMode==1&&ui.map.nameOK&&ui.icon.nameOK&&
        ui.mapManager==stockPanTarget.mapManager&&ui.map.ptr==stockPanTarget.mapPane&&
        frame&&now-frame<uint32_t(OSMillisecondsToTicks(120))&&
        !(mapTick&&now-mapTick<uint32_t(OSMillisecondsToTicks(150)));
}
static void serviceStockActionTicket(const VPADStatus* b,unsigned count) {
    if(!stockActionState.load()||!count||openMapGate.test_and_set())return;
    struct Unlock { ~Unlock(){openMapGate.clear();} } unlock;
    const unsigned stage=stockActionState.load();
    if(!stage)return;
    const uint32_t now=uint32_t(OSGetTime());
    if(!stockActionAlive(now)||!stockActionFullMap(inspectUI(),now)) {
        stockActionState=0;return;
    }
    const uint32_t allowed=VPAD_BUTTON_TV|(stage==1?VPAD_BUTTON_R:VPAD_BUTTON_A);
    if(!stockActionNeutral(b,count,allowed)) {stockActionState=0;return;}
    if(stage==1) {
        // Include the whole batch: no stale opening/steering button samples.
        for(unsigned i=0;i<count;++i)if((b[i].hold|b[i].trigger)&allowed)return;
        stockActionState=2;
    } else if((b[0].hold|b[0].trigger)&VPAD_BUTTON_A) {
        if(!((b[0].hold|b[0].trigger)&VPAD_BUTTON_TV))stockActionState=0;
    }
}
static bool requestStockAction(const VPADStatus* b,unsigned count) {
    if(openMapGate.test_and_set()){debugNote("Slate: action busy; release and retry",2.0f);return false;}
    struct Unlock { ~Unlock(){openMapGate.clear();} } unlock;
    const uint32_t now=uint32_t(OSGetTime()),chord=VPAD_BUTTON_TV|VPAD_BUTTON_A;
    if(stockActionState.load()!=2||!stockActionAlive(now)||!count||
       ((b[0].hold|b[0].trigger)&chord)!=chord||!stockActionNeutral(b,count,chord)) {
        stockActionState=0;debugNote("Slate: align first; release TV+R, then TV+A",3.0f);return false;
    }
    const auto ui=inspectUI();
    if(!stockActionFullMap(ui,now)) {
        stockActionState=0;debugNote("Slate: stock map no longer active",2.0f);return false;
    }
    const auto aim=sampleStockAim(ui,stockPanTarget);
    const float dx=aim.targetXY[0]-aim.cursorXY[0],dy=aim.targetXY[1]-aim.cursorXY[1];
    // Recheck position at the moment of the deliberate action, not merely
    // at the end of an earlier pan; reject any subsequent cursor movement.
    if(!aim.valid||!std::isfinite(dx)||!std::isfinite(dy)||dx*dx+dy*dy>36.0f) {
        stockActionState=0;debugNote("Slate: cursor moved; select again or use normal A",3.0f);return false;
    }
    if(stockActionState.exchange(0)!=2)return false; // one shot, before emitting any input
    debugNote("Slate: native map action; use the game's own menu to confirm or cancel",3.0f);
    return true;
}
// A verified touch selection queues a ticket; only the native map-update
// thread may consume it. Do not emulate Minus or write request/eligibility state.
static void recordDirectOutcome(unsigned reason,unsigned epoch,unsigned id,bool notifyUser) {
    if(!travelTraceGate.test_and_set()) {
        const unsigned state=travelTraceState.load();
        if(state==0||state==1||state==4) {
            directTrace={};directTrace.reason=reason;directTrace.epoch=epoch;directTrace.id=id;
        }
        travelTraceGate.clear();
    }
    if(notifyUser)directMessage=reason;
}
static bool queueDirectTravel(const VPADStatus* buffers,unsigned count) {
    const auto closed=promptClosedTick.load();
    if(closed&&uint32_t(OSGetTime())-closed<uint32_t(OSMillisecondsToTicks(180)))return false;
    if(!prepareEpoch.load()||!directHookActive.load()||promptState.load()||directRequestEpoch.load()||stockActionDrain.load()||!selectionNoticeActive||selectionInStock||!count||actionProbeGate.test_and_set())return false;
    const auto target=actionTarget;actionProbeGate.clear();
    if(!target.valid||!target.shrine.markerValid||!target.shrine.travelCandidate||target.epoch!=actionSelectionEpoch.load()||target.epoch!=prepareEpoch.load())return false;
    // Prepare only after the selecting finger and any buttons are released.
    if(!stockActionNeutral(buffers,count,0,true))return false;
    const auto ui=inspectUI();
    if(!freshZoomMap(ui)||ui.mapManager!=target.mapManager||ui.map.ptr!=target.mapPane) {
        // The live map can be between native draws while zooming or
        // returning from a menu. Keep the same selection briefly rather
        // than cancelling an otherwise valid travel request immediately.
        if(uint32_t(OSGetTime())-target.tick<uint32_t(OSMillisecondsToTicks(1200)))return false;
        recordDirectOutcome(13,target.epoch,target.shrine.id,true);return false;
    }
    directCallbackCount=directCallbackCaller=0;
    recordDirectOutcome(15,target.epoch,target.shrine.id,false);
    directRequestTick=uint32_t(OSGetTime());
    prepareEpoch=0;directRequestEpoch=target.epoch;
    return true;
}
static bool directSignature(uintptr_t link,const uint32_t* expected,unsigned n,bool patched=false) {
    const auto at=translateText(link);if(!at)return false;
    for(unsigned i=patched?1u:0u;i<n;++i){uint32_t w=0;if(!readWord(at+4*i,w)||w!=expected[i])return false;}
    return true;
}
// The v108 hardware capture shows slot 42 = AppMap and slot 62 =
// the actual live confirmation screen in the validated UI manager.
static uintptr_t lookupPromptDialog(uintptr_t reg,uintptr_t screen) {
    uint32_t n=0;
    if(!reg||!screen||!readWord(reg+0x14,n)||n<=0x3e||n>256)return 0;
    const auto array=readPtr(reg+0x18);
    if(!array||readPtr(array+42*4)!=screen)return 0;
    return readPtr(array+0x3e*4);
}
// v135 hardware trace: standalone Pa_Cursor_00 under slot 68's
// root, with its own drawInfo. Slot 37 was suppressed 210 times
// without removing the brackets; leave that unrelated screen alone.
static uintptr_t lookupPromptCursorScreen(uintptr_t reg,uintptr_t screen,uintptr_t dialog) {
    uint32_t n=0;
    if(!dialog||lookupPromptDialog(reg,screen)!=dialog||
       !readWord(reg+0x14,n)||n<=68||n>256)return 0;
    const auto array=readPtr(reg+0x18);
    return array?readPtr(array+68*4):0;
}
// Read the same verified receiver used by the native travel path.
// The UI draw observation below is passive and only runs while armed.
static void snapshotMapEditContext(MapEditProbeState& out,const UI& ui){
    out.receiver=readMapReceiver(ui.screen);
    if(!out.receiver)return;
    readWord(out.receiver+0x230u,out.gate);
    out.wrapper=readPtr(out.receiver+0x2a8u);
    if(out.wrapper){
        out.record=readPtr(out.wrapper+8u);
        if(out.record&&readPtr(out.record)==out.wrapper){
            readWord(out.record+0xcu,out.type);
            readWord(out.record+0x14u,out.action);
        }
    }
}
static void sampleEditState(EditStateSample& out,const UI& ui){
    out.receiver=readMapReceiver(ui.screen);out.screen=ui.screen;
    if(!out.receiver||!out.screen)return;
    if(out.receiver!=mapEditProbe[0].receiver)return;
    for(unsigned i=0;i<editStateWords;++i){
        uintptr_t at=0;
        if(i<editReceiverWords)at=out.receiver+4*i;
        else if(i<editReceiverWords+editScreenWords)at=out.screen+0x1b00+4*(i-editReceiverWords);
        else at=out.screen+4*(i-editReceiverWords-editScreenWords);
        out.valid[i]=readWord(at,out.words[i]);
    }
}
static uint32_t editCandidateEntry(uintptr_t pc){
    // This is a nearby possible conventional entry, not a verified ABI.
    const auto link=warpLink(pc);
    if(!link)return 0;
    for(unsigned j=0;j<512&&link>=0x02000000u+4*j;++j){
        const auto at=pc-4*j;uint32_t w=0;
        if(!readWord(at,w))break;
        if(safePrologue(w)){
            uint32_t prev=0;
            if(w!=0x7C0802A6u&&readWord(at-4,prev)&&prev==0x7C0802A6u)return warpLink(at-4);
            return warpLink(at);
        }
    }
    return 0;
}
// Map tile resolution is chosen before GX2 binding. Locate the two documented
// native filename literals and their PPC references, using mapped U-King pages
// only. Runs in small slices after a deliberate live-map zoom, not at boot.
struct TerrainPathRef { unsigned kind,pc,entry,hi,lo,words[8]; };
static constexpr unsigned terrainPathMax=4,terrainRefMax=16;
static uintptr_t terrainPathStrings[2][terrainPathMax]{};
static unsigned terrainPathCounts[2]{},terrainRefCounts[2]{},terrainRefTotals[2]{};
static TerrainPathRef terrainPathRefs[2][terrainRefMax]{};
static std::atomic<unsigned> terrainPathPhase{0}; // idle, strings, code, done
static std::atomic_flag terrainPathGate=ATOMIC_FLAG_INIT;
static unsigned terrainPathSection=0,terrainPathOffset=0;
static uint32_t terrainPathLast=0;
static constexpr const char* terrainPathNeedles[]={"UI/MapTex/MainField/MapTex","%s%s_%c-%c%s.bmaptex"};
static void terrainPathRecord(unsigned kind,uintptr_t p){
    auto& n=terrainPathCounts[kind];
    for(unsigned i=0;i<n;++i)if(terrainPathStrings[kind][i]==p)return;
    if(n<terrainPathMax)terrainPathStrings[kind][n++]=p;
}
static void terrainPathTextRef(unsigned kind,uintptr_t pc,uint32_t hi,uint32_t lo){
    ++terrainRefTotals[kind];
    auto& n=terrainRefCounts[kind];if(n>=terrainRefMax)return;
    auto& r=terrainPathRefs[kind][n++];r={};r.kind=kind;r.pc=warpLink(pc);
    r.entry=editCandidateEntry(pc);r.hi=hi;r.lo=lo;
    for(unsigned j=0;j<8;++j)readWord(pc-12+4*j,r.words[j]);
}
static void serviceTerrainPathScan(){
    if(terrainPathPhase.load(std::memory_order_relaxed)==3||!liveRoute.load()||!verified||mainModule<0||
       !hdRequested.load()||!nativeZoomRefreshTick.load()||configMenuOpen.load()||loadingMirrorState.load()||
       terrainPathGate.test_and_set())return;
    struct Unlock { ~Unlock(){terrainPathGate.clear();} } unlock;
    auto phase=terrainPathPhase.load(std::memory_order_relaxed);
    if(phase==3)return;
    const auto now=uint32_t(OSGetTime());
    if(terrainPathLast&&now-terrainPathLast<uint32_t(OSMillisecondsToTicks(16)))return;
    terrainPathLast=now;
    if(!phase){terrainPathSection=terrainPathOffset=0;phase=1;terrainPathPhase.store(1);}
    const auto& m=modules[mainModule];
    // Limit work to 16 mapped pages per input update (64 KiB maximum).
    for(unsigned budget=0;budget<16;++budget){
        if(phase==1){
            if(terrainPathSection>=2){
                terrainPathOffset=0;phase=2;terrainPathPhase.store(2);
                if(!terrainPathCounts[0]&&!terrainPathCounts[1]){terrainPathPhase.store(3,std::memory_order_release);return;}
                continue;
            }
            const uintptr_t base=terrainPathSection?m.data:m.read;
            const unsigned size=terrainPathSection?m.dataSize:m.readSize;
            if(!base||terrainPathOffset>=size){++terrainPathSection;terrainPathOffset=0;continue;}
            const uintptr_t p=base+terrainPathOffset;
            unsigned bytes=0x1000u-unsigned(p&0xfffu);if(bytes>size-terrainPathOffset)bytes=size-terrainPathOffset;
            terrainPathOffset+=bytes;
            if(!bytes||!mapped(p)||!mapped(p+bytes-1))continue;
            const auto* data=reinterpret_cast<const char*>(p);
            for(unsigned j=0;j<bytes;++j){
                const unsigned kind=data[j]=='U'?0u:data[j]=='%'?1u:2u;
                if(kind>=2||terrainPathCounts[kind]>=terrainPathMax)continue;
                const auto n=std::strlen(terrainPathNeedles[kind])+1;
                if(n<=bytes-j&&!std::memcmp(data+j,terrainPathNeedles[kind],n))terrainPathRecord(kind,p+j);
            }
        } else {
            if(terrainPathOffset>=m.textSize||!m.text){terrainPathPhase.store(3,std::memory_order_release);return;}
            const uintptr_t p=m.text+terrainPathOffset;
            unsigned bytes=0x1000u-unsigned(p&0xfffu);if(bytes>m.textSize-terrainPathOffset)bytes=m.textSize-terrainPathOffset;
            terrainPathOffset+=bytes;
            if(bytes<4||(p&3u)||!mapped(p)||!mapped(p+bytes-4))continue;
            const auto* code=reinterpret_cast<const volatile uint32_t*>(p);
            for(unsigned i=0;i<bytes/4;++i){
                const uint32_t w=code[i];const unsigned op=w>>26;
                if(op!=14&&op!=24)continue; // addi or ori following lis
                const unsigned reg=op==14?((w>>16)&31u):((w>>21)&31u);
                if(op==14&&!reg)continue;
                for(unsigned k=0;k<2;++k)for(unsigned a=0;a<terrainPathCounts[k];++a){
                    const uintptr_t addr=terrainPathStrings[k][a];
                    if((w&0xffffu)!=(addr&0xffffu))continue;
                    const unsigned high=unsigned(op==14?((addr+0x8000u)>>16):(addr>>16))&0xffffu;
                    for(unsigned j=1;j<=24;++j){
                        if(p+4*i<m.text+4*j)break;
                        uint32_t v=0;const auto at=p+4*i-4*j;
                        if(j<=i)v=code[i-j];else if(!readWord(at,v))break;
                        if((v>>26)==15&&((v>>16)&31u)==0&&((v>>21)&31u)==reg&&(v&0xffffu)==high){
                            terrainPathTextRef(k,p+4*i,v,w);break;
                        }
                    }
                }
            }
        }
    }
}
// Capture map resource requests without changing paths or touching SD in FS hooks.
// The extra hooks are installed only following a deliberate live-map zoom.
struct TerrainFileRow { char path[192]; int zoom; unsigned api,caller,calls; };
static TerrainFileRow terrainFiles[192]{};
static unsigned terrainFileCount=0,terrainFileOverflow=0;
static std::atomic_flag terrainFileGate=ATOMIC_FLAG_INIT;
static std::atomic<unsigned> terrainReportStatus{0}; // pending, saved, failed, busy
static std::atomic<int> terrainReportError{0};
static std::atomic<unsigned> terrainReportMethod{0};
static void observeTerrainFile(const char* path,unsigned api,uintptr_t caller){
    const int zoom=terrainFileIntent.load(std::memory_order_relaxed);
    if(zoom<0||zoom>3||!path||configMenuOpen.load()||!liveRoute.load()||terrainReportStatus.load()!=0)return;
    if(!std::strstr(path,"MapTex")||!std::strstr(path,"bmaptex"))return;
    if(terrainFileGate.test_and_set())return;
    struct Unlock { ~Unlock(){terrainFileGate.clear();} } unlock;
    const auto link=warpLink(caller);
    for(unsigned i=0;i<terrainFileCount;++i){auto& r=terrainFiles[i];
        if(r.zoom==zoom&&r.api==api&&r.caller==link&&!std::strncmp(r.path,path,sizeof r.path-1)){++r.calls;return;}}
    if(terrainFileCount>=sizeof terrainFiles/sizeof terrainFiles[0]){++terrainFileOverflow;return;}
    auto& r=terrainFiles[terrainFileCount++];r={};r.zoom=zoom;r.api=api;r.caller=link;r.calls=1;
    std::snprintf(r.path,sizeof r.path,"%s",path);
}
static unsigned terrainReadyMask(){
    unsigned mask=0;for(unsigned z=0;z<4;++z)if(terrainDetailReady[z].load(std::memory_order_acquire))mask|=1u<<z;return mask;
}
// Export solely through standard stdio on the existing mounted WUT devices.
// Never initialize, mount, or use a separate native FS client.
struct TerrainReportWriter {
    FILE* fp=nullptr;int error=0;unsigned method=0;
    bool open(){
        errno=0;method=1;
        fp=std::fopen("fs:/vol/external01/wiiu/SheikahSlateU-terrain.txt","w");
        if(fp)return true;
        const int nativeAlias=errno;errno=0;method=2;
        fp=std::fopen("sd:/wiiu/SheikahSlateU-terrain.txt","w");
        if(fp)return true;
        error=errno?errno:(nativeAlias?nativeAlias:EIO);return false;
    }
    template<typename... A> void print(const char* fmt,A... args){
        if(error)return;
        if(!fp){error=EIO;return;}
        if(std::fprintf(fp,fmt,args...)<0)error=errno?errno:EIO;
    }
    bool finish(){
        if(fp){if(std::ferror(fp)&&!error)error=errno?errno:EIO;
            if(std::fclose(fp)&&!error)error=errno?errno:EIO;fp=nullptr;
        }
        return !error;
    }
};
static void terrainReportCode(TerrainReportWriter& out,unsigned from,unsigned to){
    if(from>=to)return;
    for(unsigned link=from;link<to;link+=4){const auto ea=translateText(link);uint32_t w=0;
        if(ea&&readWord(ea,w))out.print("%08X %08X\n",link,w);
    }
}
static void saveTerrainReport(){
    // UI callback only, after publication of all four native samples and scan.
    // No file operations in GX2, input, or resource request callbacks.
    if(terrainReportStatus.load()==1||terrainPathPhase.load(std::memory_order_acquire)!=3||terrainReadyMask()!=15u)return;
    if(terrainFileGate.test_and_set())return;
    terrainReportStatus=3;
    TerrainReportWriter out;
    if(!out.open()){out.finish();terrainReportMethod=out.method;terrainReportError=out.error;terrainReportStatus=2;terrainFileGate.clear();return;}
    terrainReportMethod=out.method;terrainReportError=0;
    out.print("Sheikah Slate U v0.1.84 terrain report; title=%08X; native target=854x480\n",titleID);
    out.print("TILE QUALITY hook=%u promoted=%u tier calls 0=%u 1=%u 2=%u 3=%u\n",terrainQualityHook.load(),terrainQualityPromoted.load(),terrainQualityCalls[0].load(),terrainQualityCalls[1].load(),terrainQualityCalls[2].load(),terrainQualityCalls[3].load());
    out.print("PROMOTIONS by zoom 0=%u 1=%u 2=%u\n",terrainQualityUpgrades[0].load(),terrainQualityUpgrades[1].load(),terrainQualityUpgrades[2].load());
    if(mainModule>=0){const auto& m=modules[mainModule];
        out.print("U-King text=%08X+%08X data=%08X+%08X read=%08X+%08X\n",m.text,m.textSize,m.data,m.dataSize,m.read,m.readSize);}
    for(unsigned z=0;z<4;++z){const auto& f=terrainDetailLevels[z];
        out.print("\nZOOM %u terrain=%u target=%u\n",z,f.terrainCalls,f.targetCalls);
        for(unsigned k=0;k<2;++k){const auto* rows=k?f.target:f.terrain;const unsigned n=k?f.targetCount:f.terrainCount;
            for(unsigned j=0;j<n;++j){const auto& r=rows[j];
                out.print("%c %ux%u mips=%u view=%u+%u format=%X calls=%u caller=%08X image=%08X tex=%08X bytes=%u pane=%08X stack:",k?'B':'T',r.w,r.h,r.mips,r.first,r.views,r.format,r.calls,r.caller,r.image,r.desc,r.bytes,r.pane);
                for(unsigned i=0;i<r.stackCount;++i)out.print(" %08X",r.stack[i]);out.print("\n");
            }
        }
    }
    out.print("\nMAP FILE REQUESTS hooks=%X rows=%u overflow=%u\n",terrainFileHooks.load(),terrainFileCount,terrainFileOverflow);
    for(unsigned i=0;i<terrainFileCount;++i){const auto& r=terrainFiles[i];
        out.print("Z%d API%u @%08X x%u %s\n",r.zoom,r.api,r.caller,r.calls,r.path);}
    terrainFileGate.clear();
    for(unsigned k=0;k<2;++k){
        out.print("\nLITERAL %s strings=%u refs=%u shown=%u\n",terrainPathNeedles[k],terrainPathCounts[k],terrainRefTotals[k],terrainRefCounts[k]);
        for(unsigned j=0;j<terrainPathCounts[k];++j){const auto p=terrainPathStrings[k][j];
            out.print("literal @%08X nearby words:\n",unsigned(p));
            const auto a=p&~uintptr_t(3);const auto& m=modules[mainModule];
            for(int off=-0x40;off<0xc0;off+=4){const auto at=a+off;uint32_t w=0;
                if((inside(m.read,m.readSize,at,4)||inside(m.data,m.dataSize,at,4))&&readWord(at,w))out.print("%08X %08X\n",unsigned(at),w);}
        }
        for(unsigned i=0;i<terrainRefCounts[k];++i){const auto& r=terrainPathRefs[k][i];
            out.print("\nXREF %c pc=%08X entry=%08X hi=%08X lo=%08X\n",k?'F':'P',r.pc,r.entry,r.hi,r.lo);
            const unsigned from=r.entry&&r.entry<=r.pc&&r.pc-r.entry<=0x1000u?r.entry:(r.pc>=0x02000180u?r.pc-0x180u:0x02000000u);
            terrainReportCode(out,from,r.pc+0x300u);
        }
    }
    const bool saved=out.finish();terrainReportError=out.error;
    terrainReportStatus=saved?1u:2u;
}
static void editRecordCode(uintptr_t pc,unsigned kind){
    ++editCodeTotal;
    if(editCodeCount>=editCodeMax)return;
    auto& out=editCodeCandidates[editCodeCount++];
    out.pc=warpLink(pc);out.entry=editCandidateEntry(pc);out.kind=kind;
    for(unsigned i=0;i<4;++i)readWord(pc-8+4*i,out.words[i]);
}
static void surveyEditActivation(){
    // +0xc8 changed from the stock map state to the embedded selector state.
    // Follow only the captured pointers, not arbitrary process-wide memory.
    const unsigned stateIndex=editReceiverWords+editScreenWords+0xc8/4;
    for(unsigned j=0;j<2;++j){
        const auto& snap=editStateSamples[j?2:0];
        if(!snap.valid[stateIndex])continue;
        const auto p=snap.words[stateIndex];editNativeState[j]=p;
        if(!dataPtr(p))continue;
        for(unsigned k=0;k<12;++k)if(readWord(p+4*k,editStateObjectWords[j][k]))
            editStateObjectMask[j]|=1u<<k;
    }
    if(!verified||mainModule<0||!editNativeState[0]||!editNativeState[1]||
       editNativeState[0]==editNativeState[1])return;
    // Scan only the AppMap and map receiver code neighborhoods, page-guarded.
    // Match actual store displacement or construction of the observed
    // selector-state address. Never execute or patch any candidate.
    static constexpr uintptr_t ranges[][2]={{0x02f50000u,0x02f80000u},{0x02ed0000u,0x02ef0000u}};
    for(const auto& range:ranges)for(uintptr_t page=range[0];page<range[1];page+=0x1000){
        const auto p=translateText(page),last=translateText(page+0xffc);
        if(!p||last!=p+0xffc||!mapped(p)||!mapped(last))continue;
        auto* words=reinterpret_cast<const volatile uint32_t*>(p);
        for(unsigned i=0;i<1024;++i){
            const uint32_t w=words[i];++editCodeScanned;
            const unsigned op=w>>26;
            if((op==36||op==38||op==44)&&(w&0xffffu)==0x1ba0u){
                editRecordCode(p+4*i,1);continue;
            }
            // The observed state object is in the native data region.
            // Find a matching low-half addi/ori with a corresponding lis.
            if((op!=14&&op!=24)||i<1||(w&0xffffu)!=(editNativeState[1]&0xffffu))continue;
            const unsigned reg=op==14?((w>>16)&31u):((w>>21)&31u);
            const unsigned high=op==14?((editNativeState[1]+0x8000u)>>16):(editNativeState[1]>>16);
            for(unsigned k=1;k<=12&&k<=i;++k){
                const uint32_t a=words[i-k];
                if((a>>26)==15&&((a>>16)&31u)==0&&((a>>21)&31u)==reg&&(a&0xffffu)==high){
                    editRecordCode(p+4*i,2);break;
                }
            }
        }
    }
}
static void serviceMapEditProbe(const VPADStatus& p){
    const auto phase=mapEditProbePhase.load(std::memory_order_relaxed);
    if(!phase||phase==4||mapEditProbeGate.test_and_set())return;
    struct Unlock{~Unlock(){mapEditProbeGate.clear();}} unlock;
    const auto ui=inspectUI();
    const auto now=uint32_t(OSGetTime());
    if(phase==2&&now-mapEditProbeTick>uint32_t(OSMillisecondsToTicks(20000))){
        mapEditProbePhase=0;return;
    }
    if(phase==3&&now-mapEditProbeTick>uint32_t(OSMillisecondsToTicks(3000))){mapEditProbePhase=4;return;}
    if(!ui.modeOK||!ui.screen||!ui.manager||!ui.map.nameOK||!ui.icon.nameOK)return;
    if(phase!=3&&(!fullMapTouchOwned()||ui.mapMode!=1))return;
    if(phase==1){
        // No extra function hooks in this build; use existing input and pane observations only.
        mapEditProbeRegistry=ui.manager;mapEditProbeScreen=ui.screen;
        mapEditProbeTick=now;mapEditProbePhase=2;return;
    }
    if(ui.manager!=mapEditProbeRegistry||ui.screen!=mapEditProbeScreen)return;
    if(phase==2&&!(p.hold&VPAD_BUTTON_TV)&&(p.trigger&VPAD_BUTTON_A)&&
       now-mapEditProbeTick>=uint32_t(OSMillisecondsToTicks(250))){
        snapshotMapEditContext(mapEditProbe[0],ui);
        sampleEditState(editStateSamples[0],ui);editStateStage=0;
        mapEditProbeTick=now;mapEditProbePhase=3;
    }else if(phase==3&&!editStateStage&&now-mapEditProbeTick>=uint32_t(OSMillisecondsToTicks(600))){
        sampleEditState(editStateSamples[1],ui);editStateStage=1;
    }else if(phase==3&&editStateStage&&now-mapEditProbeTick>=uint32_t(OSMillisecondsToTicks(1300))){
        sampleEditState(editStateSamples[2],ui);editStateStage=2;
        surveyEditActivation();
        auto& after=mapEditProbe[1];
        snapshotMapEditContext(after,ui);
        // Record nearest registry object only as an address correlation.
        const auto array=readPtr(ui.manager+0x18);
        if(array&&ui.count<=256)for(unsigned j=0;j<after.count;++j){
            auto& d=after.rows[j];unsigned best=0x1000u;
            for(unsigned k=0;k<ui.count;++k){
                const auto screen=readPtr(array+4*k);
                if(!screen)continue;
                const int64_t delta=int64_t(d.info)-int64_t(screen);
                const auto dist=uint64_t(delta<0?-delta:delta);
                if(dist<best){best=dist;d.slot=k+1;d.delta=int(delta);}
            }
        }
        mapEditProbePhase=4;
    }
}
static void observeMapEditPane(void* panePtr,void* infoPtr,uintptr_t caller){
    const unsigned phase=mapEditProbePhase.load(std::memory_order_relaxed);
    if((phase!=2&&phase!=3)||mapEditProbeGate.test_and_set())return;
    struct Unlock{~Unlock(){mapEditProbeGate.clear();}} unlock;
    if(mapEditProbePhase.load()!=phase)return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
    if(!dataPtr(pane)||!visiblePane(pane))return;
    char name[25]{};copyPaneName(name,pane);
    const bool root=!strcmp(name,"RootPane")&&!readPtr(pane+0xc);
    const bool edit=(!strncmp(name,"N_",2)||!strncmp(name,"Pa_",3))&&
        (strstr(name,"Stamp")||strstr(name,"Pin")||strstr(name,"Mark"));
    if(!root&&!edit)return;
    if(phase==3&&!editSelectorChain.count&&!strcmp(name,"N_StampBtn_00")){
        bool prior=false;
        for(unsigned i=0;i<mapEditProbe[0].count;++i)if(mapEditProbe[0].rows[i].pane==pane){prior=true;break;}
        if(!prior){
            editSelectorChain.info=info;
            auto p=pane;
            for(unsigned j=0;j<10&&p;++j){
                editSelectorChain.pane[j]=p;copyPaneName(editSelectorChain.name[j],p);++editSelectorChain.count;
                const auto parent=readPtr(p+0x0c);if(parent==p)break;p=parent;
            }
        }
    }
    auto& row=mapEditProbe[phase-2];
    if(row.count>=48)return;
    for(unsigned i=0;i<row.count;++i)if(row.rows[i].pane==pane&&row.rows[i].info==info)return;
    auto& d=row.rows[row.count++];
    d.pane=pane;d.info=info;d.caller=warpLink(caller);memcpy(d.name,name,sizeof name);
}
// Only the hardware-observed native state transition is invoked. No
// selector flags, save records, cursor coordinates or game inputs written.

static bool knownEditState(uintptr_t p,unsigned& id){
    uint32_t word=0;
    if(!dataPtr(p)||!readWord(p,id)||!readWord(p+8,word))return false;
    return word==0x10731a2cu||word==translateData(0x10731a2cu);
}
// Native cursor alignment and one ordinary A; never a synthetic placement.
static void serviceLiveSelectorInput(const VPADStatus* b,unsigned count,bool& requestMinus,bool& requestA){
    const unsigned phase=liveSelectorPhase.load();
    if(phase!=2&&phase!=3&&phase!=4)return;
    const auto now=uint32_t(OSGetTime());
    const auto fail=[](unsigned reason){liveSelectorResult=reason;liveSelectorPhase=5;};
    if(phase==2){
        if(liveSelectorEpoch.load()!=actionSelectionEpoch.load()||
           now-liveSelectorTick.load()>uint32_t(OSMillisecondsToTicks(2000))){fail(8);return;}
        if(!enabled||!liveRoute||state!=recording||!markerTrial||configMenuOpen.load()||
           preGameMirror.load()||loadingMirrorState.load()||retainedMenuButton.load()||
           promptState.load()||directRequestEpoch.load()||prepareEpoch.load()){fail(1);return;}
        if(!stockActionNeutral(b,count,0,true))return;
        const bool pin=liveSelectorPinRoute.load();
        if(!requestStockMap(!pin,pin)){fail(2);return;}
        liveSelectorEpoch=actionSelectionEpoch.load();liveSelectorTick=now;
        liveSelectorResult=3;liveSelectorPhase=3;requestMinus=true;return;
    }
    if(phase==3){
        if(liveSelectorEpoch.load()!=actionSelectionEpoch.load()||
           now-liveSelectorTick.load()>uint32_t(OSMillisecondsToTicks(autoRouteLimitMs))||
           !stockActionNeutral(b,count,0,true)||configMenuOpen.load()||
           preGameMirror.load()||loadingMirrorState.load()||promptState.load()){
            stopStockPan();stockActionState=0;fail(8);return;
        }
        if(stockPanState.load())return;
        if(!stockActionState.load()){fail(9);return;}
        if(stockActionState.load()!=2||
           now-stockActionTick<uint32_t(OSMillisecondsToTicks(250)))return;
        if(openMapGate.test_and_set())return;
        struct Unlock {~Unlock(){openMapGate.clear();}} unlock;
        const auto ui=inspectUI();
        const bool pin=liveSelectorPinRoute.load();
        if(!stockActionAlive(now)||!stockActionFullMap(ui,now)||!ui.screen||
           (pin?!stockPanTarget.pinRoute:stockPanTarget.markerPane!=0)){stockActionState=0;fail(10);return;}
        const auto aim=freshAutoStockAim(ui,now);
        const float dx=aim.targetXY[0]-aim.cursorXY[0],dy=aim.targetXY[1]-aim.cursorXY[1];
        if(!aim.valid||aim.source!=2||!std::isfinite(dx)||!std::isfinite(dy)||
           dx*dx+dy*dy>36.0f){stockActionState=0;fail(4);return;}
        if(pin){
            // Planning only: leave the native full map centered on the
            // existing pin. No A, placement, edit or travel action.
            stockActionState=0;clearSelectionNotice();fail(13);return;
        }
        const auto current=readPtr(ui.screen+0xc8u);unsigned id=0;
        liveSelectorBefore=unsigned(current);
        const bool known=knownEditState(current,id);liveSelectorStateID=id;
        const auto receiver=readMapReceiver(ui.screen);uint32_t wrapper=0,gate=0;
        if(!known||id!=0x36u||!receiver||
           !readWord(receiver+0x2a8u,wrapper)||wrapper||
           !readWord(receiver+0x230u,gate)||(gate>>24)){
            stockActionState=0;fail(5);return;
        }
        if(stockActionState.exchange(0)!=2){fail(6);return;}
        liveSelectorScreen=ui.screen;liveSelectorTick=now;
        selectorOverlaySeen=false;selectorOverlayReadyTick=0;selectorOverlayTV=selectorOverlayPad=selectorOverlayGuard=0;
        if(!selectorOverlayGate.test_and_set()){selectorOverlayTicket={};selectorOverlayGate.clear();}
        selectorOverlayArmed=true;
        liveSelectorResult=7;liveSelectorPhase=4;requestA=true;return;
    }
    const auto ui=inspectUI();
    if(!ui.screen||ui.screen!=liveSelectorScreen.load()){fail(10);return;}
    const auto active=readPtr(ui.screen+0xc8u);liveSelectorAfter=unsigned(active);
    unsigned id=0;
    if(knownEditState(active,id)){liveSelectorStateID=id;if(id==0x37u)liveSelectorResult=11;}
    if(now-liveSelectorTick.load()>uint32_t(OSMillisecondsToTicks(2000)))
        fail(liveSelectorResult.load()==11||liveSelectorVisible.load()?11:12);
}

static void serviceDirectTravel(uintptr_t screen,uintptr_t caller) {
    const unsigned epoch=directRequestEpoch.load(std::memory_order_relaxed);
    if(!epoch||!enabled||!directHookActive.load()||!screen)return;
    ++directCallbackCount;directCallbackCaller=warpLink(caller);
    if(warpLink(caller)!=travelPollCaller)return;
    // Reject stale requests from an asynchronous input read.
    if(epoch!=actionSelectionEpoch.load()||uint32_t(OSGetTime())-directRequestTick.load()>uint32_t(OSMillisecondsToTicks(700)))return;
    if(directRequestEpoch.exchange(0)!=epoch)return;
    DirectTrace d{};d.epoch=epoch;d.screen=unsigned(screen);d.thread=unsigned(reinterpret_cast<uintptr_t>(OSGetCurrentThread()));
    auto attempt=[&]() -> unsigned {
        if(actionProbeGate.test_and_set())return 1;
        const auto target=actionTarget;actionProbeGate.clear();const auto& id=target.shrine;d.id=id.id;d.shrine=id.valid;strncpy(d.label,id.nativeLabel,sizeof d.label-1);
        const auto ui=inspectUI();
        if(!target.valid||!id.markerValid||!id.travelCandidate||target.epoch!=epoch||epoch!=actionSelectionEpoch.load()||
           !freshZoomMap(ui)||ui.screen!=screen||ui.mapManager!=target.mapManager||ui.map.ptr!=target.mapPane)return 2;
        const auto self=readMapReceiver(screen);d.receiver=unsigned(self);
        // The actual v96/v97 producer receiver has this table and self-link.
        const auto vt=self?readPtr(self+0x10):0;
        if(!self||(vt!=0x10722bdcu&&vt!=translateData(0x10722bdcu))||readPtr(self+0x34)!=self)return 3;
        static constexpr uint32_t confirm[]={0x9421FF68u,0xBF610084u,0x7C0802A6u,0x7C7E1B78u,0x9001009Cu,0x3F801098u,0x84DC0850u,0x81260014u};
        static constexpr uint32_t getter[]={0x818302A8u,0x2C0C0000u,0x4082000Cu,0x38600000u,0x4E800020u,0x806C0008u,0x4E800020u};
        static constexpr uint32_t producer[]={0x9421FFD8u,0xBF610014u,0x7C0802A6u,0x9001002Cu,0x7C7D1B78u,0x3D201098u,0x81290850u,0x81490014u};
        const uint32_t callGetter[]={0x4BFF6579u},gateStore[]={0x98FE0230u},openDialog[]={0x3860003Eu,0x38800000u,0x4819B729u};
        const uint32_t selectionStore[]={0x907F02A8u};
        const uint32_t nativeChecks[]={0x7FE3FB78u,0x4BFAD20Du,0x2C030000u,0x418202B8u,0x80FF002Cu,0x54E8BFFFu,0x418202ACu};
        if(!directSignature(directConfirmSite,confirm,8)||!directSignature(0x02edb66cu,getter,7)||
           !directSignature(0x02ee50f4u,callGetter,1)||!directSignature(0x02ee539cu,gateStore,1)||
           !directSignature(0x02ee53c0u,gateStore,1)||!directSignature(0x02ee52e4u,openDialog,3)||
           !directSignature(0x02ee3120u,selectionStore,1)||!directSignature(0x02ee3224u,selectionStore,1)||
           !directSignature(producerSite,producer,8,producerActive&&producerGuard.reason==8)||
           !directSignature(0x02ee5100u,nativeChecks,7))return 4;
        // Revalidate exact native pool record, identity and current flags.
        // Guard exact identity and common native action class. Shrine 033
        // is stock-travelable without 0x00200000; let the verified original
        // predicate decide for shrines, without writing any availability bit.
        uint32_t n=0,flags=0,markerId=0,type=0,actionClass=0;
        const auto pool=readPtr(ui.mapManager+0x1f4u),record=id.record;
        if(!pool||!readWord(ui.mapManager+0x1ecu,n)||!n||n>4096||id.index>=n||
           readPtr(pool+4*id.index)!=record||!readWord(record+0x54u,markerId)||markerId!=id.id||
           !readWord(record+0xcu,type)||!readWord(record+0x2cu,flags)||
           readPtr(record+0x3cu)!=id.vtable||readPtr(record+4)!=id.owner)return 5;
        char name[64]{};traceEntryString(record+0x4cu,name);
        if(id.valid) {
            if(type!=2u||type!=id.recordType||!readWord(record+0x14u,actionClass)||
               actionClass!=id.actionClass||!commonNativeTravelClass(actionClass))return 6;
            char expected[24]{},alternate[32]{};
            snprintf(expected,sizeof expected,"Dungeon%03u",id.id);
            snprintf(alternate,sizeof alternate,"Location_Dungeon%03u",id.id);
            if((strcmp(name,expected)&&strcmp(name,alternate))||strcmp(name,id.rawKey))return 5;
        } else {
            if(type!=id.recordType||!readWord(record+0x14u,actionClass)||actionClass!=id.actionClass||
               strcmp(name,id.rawKey))return 5;
            if(!(flags&0x200u)||!commonNativeTravelClass(actionClass))return 6;
        }
        const auto wrapper=readPtr(record);d.wrapper=unsigned(wrapper);d.record=unsigned(record);
        if(!wrapper||readPtr(wrapper+8u)!=record)return 5;
        uint32_t old=0,other=0,previous=0,gate=0,mode=0,stage=0,mp=0,sp=0;
        const auto root=translateData(travelStateGlobal),mgr=root?readPtr(root):0;
        if(!mgr||!readWord(mgr+0x40800u,mode)||!readWord(mgr+0x40808u,stage)||
           !readWord(mgr+0x40c70u,mp)||!readWord(mgr+0x40c74u,sp)||mode||stage||mp||sp)return 7;
        d.stateBefore=stage;
        if(!readWord(self+0x230u,gate)||!readWord(self+0x2a8u,old)||
           !readWord(self+0x2a4u,other)||!readWord(self+0x2acu,previous))return 8;
        d.gateBefore=gate;d.oldSelection=old;
        if(gate>>24){
            const auto dialog=lookupPromptDialog(ui.manager,screen);
            if(gate==0x01000000u&&dialog&&old&&busyRecoveredEpoch.load()!=epoch&&
               !busyCancelPhase.load()){
                busyRecoveredEpoch=epoch;busyCancelEpoch=epoch;busyCancelScreen=screen;
                busyCancelReceiver=self;busyCancelDialog=dialog;busyCancelTick=uint32_t(OSGetTime());
                busyCancelPhase=1;return 16;
            }
            return 8;
        }
        // The confirmed native selection updater replaces +2a8 even when
        // current/previous wrappers are nonzero (02EE3120/3224). With the
        // exact manager idle and native dialog gate clear, replace the
        // current wrapper only. Leave the game's other/previous caches,
        // eligibility, gate and destination request fields untouched.
        auto* slot=reinterpret_cast<volatile uint32_t*>(self+0x2a8u);
        if(old!=wrapper)*slot=unsigned(wrapper);
        if(readPtr(self+0x2a8u)!=wrapper)return 8;
        using NativeAction=void(*)(uintptr_t);
        reinterpret_cast<NativeAction>(translateText(directConfirmSite))(self);
        if(!readWord(self+0x230u,d.gateAfter))return 9;
        // Prepare the native dialog only. The game's regular producer
        // owns confirmation, cancellation and eventual request dispatch.
        // Never manually call the producer in response to touch alone.
        if(!readWord(self+0x230u,d.gateFinal)||!readWord(mgr+0x40808u,d.stateAfter))return 9;
        // Only undo our own temporary selection if the native gate is
        // clear and the native manager has not accepted a request. Never
        // clear the game's pending confirmation or a replaced selection.
        if(old!=wrapper&&!(d.gateFinal>>24)&&d.stateAfter==0&&readPtr(self+0x2a8u)==wrapper)*slot=old;
        if(d.stateAfter==4)return 11;
        return (d.gateFinal>>24)?10:(d.stateAfter==0?17u:9u);
    };
    d.reason=attempt();
    if(d.reason==10&&d.gateFinal==0x01000000u&&d.stateAfter==0&&d.receiver&&d.record&&d.wrapper&&!promptGate.test_and_set()) {
        promptTicket={epoch,d.id,d.screen,d.receiver,d.wrapper,d.record,d.shrine,{}};
        strncpy(promptTicket.label,d.label,sizeof promptTicket.label-1);
        promptId=d.id;promptEpoch=epoch;promptCancelTick=0;promptFadeTick=0;
        const auto ui=inspectUI();
        promptMapScreen=d.screen;promptRegistry=ui.screen==d.screen?ui.manager:0;
        promptDialog=lookupPromptDialog(promptRegistry.load(),d.screen);
        promptCursorScreen=lookupPromptCursorScreen(promptRegistry.load(),d.screen,promptDialog.load());
        promptDrawSkipped=0;promptCaptureSkipped=0;promptCursorSkipped=0;promptDrawAttempts=0;promptDrawCount=0;promptPaneAttempts=0;promptPaneCount=0;promptFocusAttempts=0;promptFocusCount=0;
        promptState=1;promptGate.clear();
    }
    if(!travelTraceGate.test_and_set()){const auto ts=travelTraceState.load();if(ts==0||ts==1||ts==4)directTrace=d;travelTraceGate.clear();}
    directMessage=d.reason;
}
// A single ordinary native B press may close an orphaned travel
// confirmation. Only reprepare after the game itself clears its gate.
static void serviceBusyCancel(VPADStatus* b,unsigned count) {
    const auto phase=busyCancelPhase.load();
    if(!phase||!count)return;
    const auto now=uint32_t(OSGetTime()),epoch=busyCancelEpoch.load();
    if(phase==2){if(!((b[0].hold|b[0].trigger)&VPAD_BUTTON_B))b[0].release|=VPAD_BUTTON_B;busyCancelPhase=3;return;}
    if(epoch!=actionSelectionEpoch.load()||now-busyCancelTick.load()>uint32_t(OSMillisecondsToTicks(1600))||
       !stockActionNeutral(b,count,0,true)){
        busyCancelPhase=0;if(epoch==actionSelectionEpoch.load())clearIconTouch();return;
    }
    const auto ui=inspectUI();
    const auto self=busyCancelReceiver.load(),screen=busyCancelScreen.load(),dialog=busyCancelDialog.load();
    uint32_t gate=0,mode=0,stage=0,mp=0,sp=0;
    const auto root=translateData(travelStateGlobal),mgr=root?readPtr(root):0;
    if(!freshZoomMap(ui)||ui.screen!=screen||readMapReceiver(screen)!=self||
       !mgr||!readWord(mgr+0x40800u,mode)||!readWord(mgr+0x40808u,stage)||
       !readWord(mgr+0x40c70u,mp)||!readWord(mgr+0x40c74u,sp)||mode||stage||mp||sp||
       !readWord(self+0x230u,gate)){busyCancelPhase=0;return;}
    if(!(gate>>24)){
        busyCancelPhase=0;prepareEpoch=epoch;return;
    }
    if(phase!=1)return; // wait once for native cancellation to finish
    if(gate!=0x01000000u||lookupPromptDialog(ui.manager,screen)!=dialog){busyCancelPhase=0;return;}
    promptRegistry=ui.manager;promptMapScreen=screen;promptDialog=dialog;
    promptCursorScreen=lookupPromptCursorScreen(ui.manager,screen,dialog);
    promptFadeTick=now;
    b[0].hold|=VPAD_BUTTON_B;b[0].trigger|=VPAD_BUTTON_B;b[0].release&=~VPAD_BUTTON_B;
    busyCancelPhase=2;
}
static void serviceTouchCancel(VPADStatus* b,unsigned count) {
    if(!count)return;
    if(touchCancelRelease.exchange(false)){
        if(!((b[0].hold|b[0].trigger)&VPAD_BUTTON_B))b[0].release|=VPAD_BUTTON_B;
        return;
    }
    const auto epoch=touchCancelEpoch.load();
    if(!epoch)return;
    const auto now=uint32_t(OSGetTime()),map=touchMapTick.load();
    if(!promptState.load()||promptEpoch.load()!=epoch||actionSelectionEpoch.load()!=epoch||
       now-touchCancelTick.load()>uint32_t(OSMillisecondsToTicks(1000))||!map||
       now-map>uint32_t(OSMillisecondsToTicks(150))||busyCancelPhase.load()){
        touchCancelEpoch=0;return;
    }
    if(touchDrain.load()||!stockActionNeutral(b,count,0,true))return;
    if(touchCancelEpoch.exchange(0)!=epoch)return;
    promptCancelTick=now;
    b[0].hold|=VPAD_BUTTON_B;b[0].trigger|=VPAD_BUTTON_B;b[0].release&=~VPAD_BUTTON_B;
    touchCancelRelease=true;
}
static void servicePendingTravel(uintptr_t caller) {
    if((!promptState.load(std::memory_order_relaxed)&&!promptFadeTick.load(std::memory_order_relaxed))||
       warpLink(caller)!=0x030D9F4Cu||promptGate.test_and_set())return;
    struct Unlock {~Unlock(){promptGate.clear();}} unlock;
    const auto& t=promptTicket;
    const auto ui=inspectUI();
    const uint32_t now=uint32_t(OSGetTime());
    const bool sameMap=enabled&&liveRoute&&markerTrial&&ui.modeOK&&ui.mapMode==0&&ui.screen==t.screen;
    const auto dialog=sameMap?lookupPromptDialog(ui.manager,t.screen):0;
    const auto fade=promptFadeTick.load();
    if(fade&&(!sameMap||!dialog||dialog!=promptDialog.load()||
              now-fade>=uint32_t(OSMillisecondsToTicks(2000))))promptFadeTick=0;
    if(!promptState.load())return;
    uint32_t gate=0,id=0,stage=0,mp=0,sp=0;
    const auto root=translateData(travelStateGlobal),mgr=root?readPtr(root):0;
    const bool idle=mgr&&readWord(mgr+0x40808u,stage)&&readWord(mgr+0x40c70u,mp)&&
                    readWord(mgr+0x40c74u,sp)&&!stage&&!mp&&!sp;
    const bool context=sameMap&&t.epoch==actionSelectionEpoch.load();
    const bool selection=context&&readWord(t.receiver+0x230u,gate)&&gate==0x01000000u&&
       readPtr(t.receiver+0x2a8u)==t.wrapper&&readPtr(t.wrapper+8)==t.record&&
       readWord(t.record+0x54u,id)&&id==t.id;
    if(!selection||!idle) {
        // Physical B closes the real prompt immediately. Its visual closing
        // animation may outlive the travel gate; hide only that same proven
        // draw object until it unloads, the map mode changes, or the bounded
        // visual watchdog expires. No input is held, drained or delayed.
        const auto cancel=promptCancelTick.exchange(0);
        const bool cancelled=context&&idle&&cancel&&now-cancel<uint32_t(OSMillisecondsToTicks(2000));
        if(cancelled&&dialog&&dialog==promptDialog.load()&&(promptDrawSkipped.load()||promptCaptureSkipped.load()))
            promptFadeTick=now;
        const auto next=reselectTouch.exchange(0),nextTick=reselectTick.load(),nextEpoch=reselectEpoch.load();
        const auto live=touchMapTick.load();
        promptState=0;clearIconTouch();
        if(cancelled){
            promptClosedTick=now;
            if(next&&nextEpoch==t.epoch&&now-nextTick<=uint32_t(OSMillisecondsToTicks(1000))&&
               live&&now-live<=uint32_t(OSMillisecondsToTicks(150)))
                requestIconTouch(next&0xffffu,(next>>16)&0x3fffu,true);
        }
        return;
    }
    promptRegistry=ui.manager;
    if(dialog){promptDialog=dialog;promptCursorScreen=lookupPromptCursorScreen(ui.manager,t.screen,dialog);}
}
// Skip only draw step 1 of the exact native dialog object, never its
// update/input callback, another screen, or the live map. If the callback
// uses a different receiver ABI, leave the stock dialog visible and capture
// a bounded set of draw receiver identities for the next hardware trace.
static bool hidePendingPrompt(void* userPtr,const int* step,uintptr_t caller) {
    if(!enabled||!liveRoute||!markerTrial||!promptState.load(std::memory_order_relaxed)||promptEpoch.load()!=actionSelectionEpoch.load())return false;
    const auto dlg=promptDialog.load(),user=reinterpret_cast<uintptr_t>(userPtr);
    const auto ptr=reinterpret_cast<uintptr_t>(step);
    if(!dlg||!user||!dataPtr(ptr))return false;
    const bool match=user==dlg;
    if(!match&&promptDrawAttempts.load(std::memory_order_relaxed)>=24)return false;
    uint32_t drawStep=0,pass=0;
    if(!readWord(ptr,drawStep)||drawStep!=1||!readWord(ptr+20,pass)||(pass!=8&&pass!=9))return false;
    uintptr_t rb=0,color=0;const auto target=layoutTarget(ptr,drawStep,rb,color);
    if(!target.image||target.w<1000||isPadSize(target))return false;
    if(match&&lookupPromptDialog(promptRegistry.load(),promptMapScreen.load())==dlg){++promptDrawSkipped;return true;}
    if(!match&&promptDrawAttempts.fetch_add(1)<24&&!promptGate.test_and_set()){
        bool seen=false;for(unsigned i=0;i<promptDrawCount;++i)if(promptDrawRows[i].user==user&&promptDrawRows[i].pass==pass)seen=true;
        if(!seen&&promptDrawCount<16)promptDrawRows[promptDrawCount++]={warpLink(caller),pass,target.w,target.h,user,dlg,readPtr(user)};
        promptGate.clear();
    }
    return false;
}
// v109 hardware: screen slot 62 = 4524ED18, its RootPane = 4524E888,
// draw info = 4524EC3C, N_Capture_00 = 4524E594, parent = RootPane.
// These exact relative links and callers distinguish this dialog from every
// other HUD root (including the independent stock map and capture screens).
static bool hidePendingPromptPane(void* panePtr,void* infoPtr,uintptr_t caller) {
    if(!enabled||!liveRoute||!markerTrial)return false;
    const bool pending=promptState.load(std::memory_order_relaxed)&&promptEpoch.load()==actionSelectionEpoch.load();
    const auto fade=promptFadeTick.load(std::memory_order_relaxed);
    if(!pending&&!fade)return false;
    const auto dlg=promptDialog.load(std::memory_order_relaxed);
    if(!dlg||dlg<0x784u)return false;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    const auto info=reinterpret_cast<uintptr_t>(infoPtr);
    const auto root=dlg-0x490u,capture=dlg-0x784u;
    // Cheap pointer match first: no marker/tree scan in ordinary pane draws.
    if(info!=dlg-0xdcu||(pane!=root&&pane!=capture))return false;
    if(routeTvOwner.load(std::memory_order_relaxed)!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return false;
    const auto link=warpLink(caller);
    if((pane==root&&link!=0x03c54504u)||(pane==capture&&link!=0x03a4a994u&&link!=0x03c4aba4u))return false;
    if(!pending){
        // Only evaluate closing state on the matching draw, not every pane.
        const auto ui=inspectUI();
        if(uint32_t(OSGetTime())-fade>=uint32_t(OSMillisecondsToTicks(2000))||
           !ui.modeOK||ui.mapMode!=0||ui.screen!=promptMapScreen.load()||
           lookupPromptDialog(ui.manager,ui.screen)!=dlg){promptFadeTick=0;return false;}
    }
    if(lookupPromptDialog(promptRegistry.load(),promptMapScreen.load())!=dlg||
       !named(root,"RootPane")||readPtr(root+0x0c)!=0||
       !named(capture,"N_Capture_00")||readPtr(capture+0x0c)!=root)return false;
    // Already inside the verified native PaneDraw function at the exact
    // recorded caller; no assumed derived-class vtable ABI is needed.
    // Skip only visual callbacks. No change to native dialog state, A/B
    // processing, destination gates or travel manager. Root covers artwork;
    // separately invoked capture callback is also suppressed if present.
    if(pane==root)++promptDrawSkipped;else ++promptCaptureSkipped;
    return true;
}
// v135: registry[68]=43DCD188, root=43DCD540, drawInfo=43DCD34C,
// Pa_Cursor_00=43DCD5E8. Unlike the AppMap cursor, this has a
// standalone parent/root. Suppress only that child draw, guarded by
// the exact current Slate prompt and the captured relative layout.
static bool hidePromptFocus(void* panePtr,void* infoPtr,uintptr_t caller) {
    if(!enabled||!liveRoute||!markerTrial)return false;
    const bool pending=promptState.load(std::memory_order_relaxed)&&promptEpoch.load()==actionSelectionEpoch.load();
    const auto fade=promptFadeTick.load(std::memory_order_relaxed);
    if(!pending&&!fade)return false;
    const auto screen=promptCursorScreen.load(std::memory_order_relaxed),dlg=promptDialog.load(std::memory_order_relaxed);
    if(!screen||!dlg||reinterpret_cast<uintptr_t>(panePtr)!=screen+0x460u||
       reinterpret_cast<uintptr_t>(infoPtr)!=screen+0x1c4u||
       warpLink(caller)!=0x03c4aba4u)return false;
    if(!pending&&uint32_t(OSGetTime())-fade>=uint32_t(OSMillisecondsToTicks(2000)))return false;
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=0||ui.screen!=promptMapScreen.load()||
       lookupPromptCursorScreen(ui.manager,ui.screen,dlg)!=screen)return false;
    const auto root=screen+0x3b8u,child=screen+0x460u;
    if(!named(root,"RootPane")||readPtr(root+0x0c)||
       !named(child,"Pa_Cursor_00")||readPtr(child+0x0c)!=root)return false;
    ++promptCursorSkipped;return true;
}
static void capturePromptPane(void* panePtr,void* info,uintptr_t caller) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||!promptState.load(std::memory_order_relaxed)||!promptDialog.load()||
       promptPaneAttempts.load(std::memory_order_relaxed)>=2048||
       routeTvOwner.load(std::memory_order_relaxed)!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane))return;
    const auto parent=readPtr(pane+0x0c);
    if(promptPaneAttempts.fetch_add(1)>=2048)return;
    if(parent&&readPtr(parent+0x0c))return; // root or immediate child only
    if(promptGate.test_and_set())return;
    bool seen=false;for(unsigned i=0;i<promptPaneCount;++i)if(promptPaneRows[i].pane==pane)seen=true;
    if(!seen&&promptPaneCount<32){
        auto& r=promptPaneRows[promptPaneCount++];
        r={pane,parent,readPtr(pane+0xb4),reinterpret_cast<uintptr_t>(info),warpLink(caller),{}};
        copyPaneName(r.name,pane);
    }
    promptGate.clear();
}
// Only when a travel trace is explicitly armed: inventory the remaining
// focus/corner draw names, not the already suppressed modal. Bounded one
// shot per selection; zero pane-name scans in ordinary gameplay.
static void captureRemainingFocus(void* panePtr,void* infoPtr,uintptr_t caller) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||!promptState.load(std::memory_order_relaxed)||
       promptFocusAttempts.load(std::memory_order_relaxed)>=4096)return;
    if(promptFocusAttempts.fetch_add(1)>=4096)return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane))return;
    char name[25]{};copyPaneName(name,pane);
    if(!strstr(name,"Cursor")&&!strstr(name,"Select")&&!strstr(name,"Focus")&&
       !strstr(name,"Corner")&&!strstr(name,"Kakko")&&!strstr(name,"Kado")&&
       !strstr(name,"Highlight")&&!strstr(name,"Frame"))return;
    const auto parent=readPtr(pane+0x0c);
    auto root=pane;
    for(unsigned i=0;i<12;++i){const auto next=readPtr(root+0x0c);if(!next||next==root)break;root=next;}
    if(promptGate.test_and_set())return;
    bool seen=false;for(unsigned i=0;i<promptFocusCount;++i)if(promptFocusRows[i].pane==pane)seen=true;
    if(!seen&&promptFocusCount<32){
        auto& r=promptFocusRows[promptFocusCount++];r={pane,parent,root,reinterpret_cast<uintptr_t>(infoPtr),warpLink(caller),{}};
        strncpy(r.name,name,sizeof r.name-1);
    }
    promptGate.clear();
}
// When armed, capture the native fullscreen map directly after its completed
// television layout pass. No shrine hit or PaneDraw timing is required.
static void captureFullscreenMapGeometry() {
    if(retainedMenuButton.load()==VPAD_BUTTON_PLUS)return;
    if(travelTraceState.load(std::memory_order_relaxed)!=1||
       preGameMirror.load()||loadingMirrorState.load())return;
    const auto requested=menuTraceKind.load(std::memory_order_relaxed)==1;
    if(menuMapSamples.load()&&!requested)return;
    const auto now=uint32_t(OSGetTime()),frame=menuFrameTick.load();
    if(!frame||now-frame>uint32_t(OSMillisecondsToTicks(100)))return;
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=1||!ui.map.nameOK||!ui.icon.nameOK||!visiblePane(ui.map.ptr))return;
    if(menuTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){menuTraceGate.clear();}} unlock;
    if(menuMapSamples.load()>=8){if(requested)menuTraceKind=0;return;}
    const auto cut=readPtr(ui.icon.ptr+0x0c);
    if(!named(cut,"N_Cut_01"))return;
    const auto cursorRoot=stockChild(cut,"N_Cursor_00");
    const auto cursor=cursorRoot?stockChild(cursorRoot,"Pa_Cursor_00"):0;
    const auto field=stockChild(ui.map.ptr,"N_Field_00");
    const auto sr=field?stockChild(field,"N_MapSR_00"):0;
    const auto terrain=sr?stockChild(sr,"N_MapT_00"):0;
    if(!cursor||!terrain)return;
    const uintptr_t panes[]={ui.map.ptr,ui.icon.ptr,cut,cursorRoot,cursor,field,sr,terrain};
    auto& n=menuTraceCount[0];const auto before=n;
    const auto serial=menuMapSamples.load()+1;
    for(const auto pane:panes) {
        if(!dataPtr(pane)||n>=128)continue;
        MenuTraceRow r{};r.kind=1;r.serial=serial;r.xy=requested?menuTouchXY.load():0xffffffffu;
        r.pane=pane;r.parent=readPtr(pane+0x0c);
        copyPaneName(r.name,pane);
        if(dataPtr(r.parent))copyPaneName(r.parentName,r.parent);
        if(!readAffine(pane+0x48,r.model)||!sampleActionVector(pane+0x3c,r.size,2))continue;
        menuTraceRows[0][n++]=r;
    }
    if(n>before){++menuMapSamples;if(requested)menuTraceKind=0;}
}
// Only an actual full-map pass initiated after a new touch may collect
// marker candidates. Native icon groups are reused, so capture their
// displayed coordinates during PaneDraw rather than retaining a pointer.
static void beginMapSnapFrame(const UI& ui) {
    menuSnapCollect=false;
    if(!menuAimActive.load(std::memory_order_relaxed)||!fullMapTouchOwned()||
       !ui.modeOK||ui.mapMode!=1||!ui.icon.nameOK||menuAimGate.test_and_set())return;
    if(menuAimActive.load()&&!menuAim.map){
        const auto cut=readPtr(ui.icon.ptr+0x0c);
        if(named(cut,"N_Cut_01")){
            menuAim.snapCut=cut;menuAim.snapFrame=markerFrame.sequence;
            menuAim.snapDistance=36.0f*36.0f;menuSnapCollect=true;
        }
    }
    menuAimGate.clear();
}
static void captureMapSnapPane(void* panePtr) {
    if(!menuSnapCollect.load(std::memory_order_relaxed)||!menuAimActive.load(std::memory_order_relaxed))return;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane))return;
    char name[25]{};copyPaneName(name,pane);
    if(!iconGroupName(name)||strstr(name,"Player")||!visiblePane(pane)||menuAimGate.test_and_set())return;
    struct Unlock {~Unlock(){menuAimGate.clear();}} unlock;
    auto& a=menuAim;
    if(!menuAimActive.load()||a.map||a.snapFrame!=markerFrame.sequence||!a.snapCut)return;
    float m[12]{},xy[2]{};
    if(!stockCutXY(pane,a.snapCut,xy)||!readAffine(pane+0x48,m)||
       std::fabs(xy[0]-m[3])>8.0f||std::fabs(xy[1]-m[7])>8.0f||
       std::fabs(m[3])>625.0f||std::fabs(m[7])>345.0f)return;
    const float dx=m[3]-(float(a.xy&0xffffu)/854.0f-0.5f)*1280.0f;
    const float dy=m[7]-(0.5f-float(a.xy>>16)/480.0f)*720.0f,d=dx*dx+dy*dy;
    if(d<a.snapDistance){a.snapDistance=d;a.snapX=m[3];a.snapY=m[7];a.snapped=true;}
}
// Render-side projection of the tap to a fixed terrain-local point.
// A completed native map draw supplies numeric feedback only; the input
// hook never dereferences this map or any inventory pane.
static void updateMenuAim() {
    menuSnapCollect=false;
    if(!menuAimActive.load(std::memory_order_relaxed)||menuAimGate.test_and_set())return;
    struct Unlock {~Unlock(){menuAimGate.clear();}} unlock;
    if(!menuAimActive.load())return;
    const auto now=uint32_t(OSGetTime());
    if(!fullMapTouchOwned()||!slateWanted.load()||
       preGameMirror.load()||loadingMirrorState.load()||promptState.load()||
       directRequestEpoch.load()||stockPanState.load()||
       now-menuAim.start>uint32_t(OSMillisecondsToTicks(4000))){
        menuAimActive=false;return;
    }
    const auto ui=inspectUI();
    if(!ui.modeOK||ui.mapMode!=1||!ui.map.nameOK||!ui.icon.nameOK||!visiblePane(ui.map.ptr)){
        menuAimActive=false;return;
    }
    const auto cut=readPtr(ui.icon.ptr+0x0c);
    if(!named(cut,"N_Cut_01")){menuAimActive=false;return;}
    const auto root=stockChild(cut,"N_Cursor_00");
    const auto cursor=root?stockChild(root,"Pa_Cursor_00"):0;
    const auto field=stockChild(ui.map.ptr,"N_Field_00");
    const auto sr=field?stockChild(field,"N_MapSR_00"):0;
    const auto terrain=sr?stockChild(sr,"N_MapT_00"):0;
    float m[12]{},c[12]{};
    if(!cursor||!terrain||!visiblePane(cursor)||!readAffine(terrain+0x48,m)||!readAffine(cursor+0x48,c)||
       m[0]<0.005f||m[0]>4.0f||std::fabs(m[0]-m[5])>0.001f||
       std::fabs(m[1])+std::fabs(m[4])+std::fabs(m[2])+std::fabs(m[6])>0.01f||
       std::fabs(c[3])>640.0f||std::fabs(c[7])>360.0f){
        menuAimActive=false;return;
    }
    auto& a=menuAim;
    if(!a.map){
        if(a.snapFrame!=markerFrame.sequence)return; // wait for one complete post-tap pass
        const float x=a.snapped?a.snapX:(float(a.xy&0xffffu)/854.0f-0.5f)*1280.0f;
        const float y=a.snapped?a.snapY:(0.5f-float(a.xy>>16)/480.0f)*720.0f;
        a.map=ui.map.ptr;a.terrain=terrain;a.scale=m[0];
        a.localX=(x-m[3])/m[0];a.localY=(y-m[7])/m[5];
        a.best=10000.0f;a.progress=now;
    } else if(a.map!=ui.map.ptr||a.terrain!=terrain||std::fabs(m[0]-a.scale)>0.001f){
        menuAimActive=false;return;
    }
    const float dx=a.localX*m[0]+m[3]-c[3],dy=a.localY*m[5]+m[7]-c[7];
    const float error=std::sqrt(dx*dx+dy*dy);
    if(!std::isfinite(error)||error>1000.0f){menuAimActive=false;menuAimDrive=0;return;}
    if(a.frame){
        const auto ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-a.frame)));
        if(ms>=8&&ms<=150){
            const float vx=smoothClamp((a.dx-dx)/float(ms),-4.0f,4.0f);
            const float vy=smoothClamp((a.dy-dy)/float(ms),-4.0f,4.0f);
            a.vx=a.velocityValid?0.60f*a.vx+0.40f*vx:vx;
            a.vy=a.velocityValid?0.60f*a.vy+0.40f*vy:vy;
            a.velocityValid=true;
        }else if(ms>150)a.velocityValid=false;
    }
    a.dx=dx;a.dy=dy;a.glideMarker=glideSelectedMarker(ui);
    if(error+0.75f<a.best){a.best=error;a.progress=now;}
    if(!a.released)a.progress=now;
    const float tolerance=a.snapped?6.0f:10.0f;
    if(!a.released&&error<=tolerance){
        menuAimActive=false;menuAimDrive=0;return;
    }
    a.frame=now;
}
// Keep the last validated numeric command across a brief render-lock
// collision. A fresh mirrored Minus session and neutral physical input
// are still required; stale commands can never steer gameplay.
static void applyMenuAimDrive(VPADStatus* b,unsigned count,uint32_t packed) {
    const float x=float(int16_t(packed>>16))/32767.0f;
    const float y=float(int16_t(packed&0xffffu))/32767.0f;
    for(unsigned i=0;i<count;++i){b[i].leftStick.x=x;b[i].leftStick.y=y;}
}
static void serviceWorldOpenZoom(VPADStatus* b,unsigned count){
    const auto request=worldZoomRequest.load();
    if(!request||!count)return;
    const auto now=uint32_t(OSGetTime()),frame=worldZoomFrame.load(),copy=menuCopyTick.load();
    if(!slateWanted.load()||!liveRoute||state!=recording||retainedMenuButton.load()!=VPAD_BUTTON_MINUS||
       preGameMirror.load()||loadingMirrorState.load()||promptState.load()||directRequestEpoch.load()||
       stockPanState.load()||menuAimActive.load()||now-request>uint32_t(OSMillisecondsToTicks(2400))){
        cancelWorldOpenZoom();return;
    }
    bool openingHeld=false;
    for(unsigned i=0;i<count;++i){
        const auto& p=b[i];
        const auto keys=(p.hold|p.trigger)&~stockRepeatMask;
        openingHeld|=bool(keys&VPAD_BUTTON_MINUS);
        if((keys&~VPAD_BUTTON_MINUS)||std::fabs(p.leftStick.x)>0.15f||std::fabs(p.leftStick.y)>0.15f||
           std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f||
           p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched){cancelWorldOpenZoom();return;}
    }
    if(openingHeld||!frame||now-frame>uint32_t(OSMillisecondsToTicks(120))||
       !copy||now-copy>uint32_t(OSMillisecondsToTicks(150))||menuTouchKind.load()!=1)return;
    const float scale=worldZoomScale.load();
    if(!worldZoomSeen){worldZoomSeen=now;return;}
    if(now-worldZoomSeen<uint32_t(OSMillisecondsToTicks(100)))return;
    if(!worldZoomStarted){worldZoomStarted=worldZoomProgress=now;worldZoomLastScale=scale;}
    else {
        const float delta=scale-worldZoomLastScale;
        const float tolerance=std::max(0.0004f,std::fabs(worldZoomLastScale)*0.004f);
        if(delta>tolerance){worldZoomProgress=now;worldZoomLastScale=scale;}
        else if(delta<-tolerance&&!worldZoomReversed){
            // Determine direction from actual native scale rather than
            // assuming a control polarity on every controller setup.
            worldZoomDirection=-worldZoomDirection;worldZoomReversed=true;
            worldZoomProgress=now;worldZoomLastScale=scale;
        }else if(delta<-tolerance&&worldZoomReversed){
            // A moving opening animation may briefly change scale;
            // stop rather than keep issuing a direction that zooms out.
            cancelWorldOpenZoom();return;
        }
    }
    if(now-worldZoomProgress>uint32_t(OSMillisecondsToTicks(420))||
       now-worldZoomStarted>uint32_t(OSMillisecondsToTicks(1600))){
        cancelWorldOpenZoom();return;
    }
    for(unsigned i=0;i<count;++i)b[i].rightStick.y=float(worldZoomDirection);
}
static void serviceMenuAim(VPADStatus* b,unsigned count) {
    if(!menuAimActive.load(std::memory_order_relaxed)||!count)return;
    const auto now=uint32_t(OSGetTime()),copied=menuCopyTick.load();
    if(!fullMapTouchOwned()||!slateWanted.load()||!liveRoute||
       preGameMirror.load()||loadingMirrorState.load()||promptState.load()||directRequestEpoch.load()||
       stockPanState.load()){
        menuAimActive=false;menuAimDrive=0;return;
    }
    bool touch=false;
    for(unsigned i=0;i<count;++i){
        const auto& p=b[i];
        if(((p.hold|p.trigger)&~stockRepeatMask)||std::fabs(p.leftStick.x)>0.15f||
           std::fabs(p.leftStick.y)>0.15f||std::fabs(p.rightStick.x)>0.15f||
           std::fabs(p.rightStick.y)>0.15f){menuAimActive=false;menuAimDrive=0;return;}
        touch|=p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched;
    }
    // The scan hook transiently publishes zero while updating its menu
    // classification. Retained Minus plus fresh native feedback is sufficient.
    const auto kind=menuTouchKind.load();
    const bool fresh=kind!=2&&copied&&now-copied<=uint32_t(OSMillisecondsToTicks(120));
    if(menuAimGate.test_and_set()){
        const auto tick=menuAimDriveTick.load(),packed=menuAimDrive.load();
        if(!touch&&fresh&&menuAimActive.load()&&tick&&now-tick<=uint32_t(OSMillisecondsToTicks(55)))
            applyMenuAimDrive(b,count,packed);
        return;
    }
    struct Unlock {~Unlock(){menuAimGate.clear();}} unlock;
    if(!menuAimActive.load())return;
    auto& a=menuAim;
    if(now-a.start>uint32_t(OSMillisecondsToTicks(4500))){
        menuAimActive=false;menuAimDrive=0;return;
    }
    if(touch){if(a.released)menuAimActive=false;menuAimDrive=0;return;}
    if(!a.released){a.released=true;a.progress=now;}
    if(!fresh||!a.frame||now-a.frame>uint32_t(OSMillisecondsToTicks(100))){menuAimDrive=0;return;}
    const float tol=a.snapped?6.0f:8.0f;
    float x=0,y=0;
    const unsigned result=advanceCursorGlide(a.glide,now,a.frame,a.dx,a.dy,tol,a.glideMarker,x,y);
    if(result){menuAimActive=false;menuAimDrive=0;return;}
    const uint32_t packed=(uint32_t(uint16_t(int16_t(x*32767.0f)))<<16)|
                           uint32_t(uint16_t(int16_t(y*32767.0f)));
    menuAimDrive=packed;menuAimDriveTick=now;
    applyMenuAimDrive(b,count,packed);
}
// Collect unique native layout/pane identities after a physical A edge.
static bool equipTextAt(uintptr_t ptr) {
    if(ptr<0x10000000u||ptr>=0xf0000000u)return false;
    constexpr char label[]="Equip";
    bool wide=true,narrow=true;
    for(unsigned i=0;i<sizeof label;++i){
        uint32_t w=0;auto at=ptr+2*i;
        if((at&1u)||!readWord(at&~uintptr_t(3),w)||((w>>(16-8*(at&2u)))&0xffffu)!=unsigned(label[i]))wide=false;
        at=ptr+i;
        if(!readWord(at&~uintptr_t(3),w)||((w>>(24-8*(at&3u)))&255u)!=unsigned(label[i]))narrow=false;
        if(!wide&&!narrow)return false;
    }
    return wide||narrow;
}
// Keep native pane traversal and uniform uploads intact for verified Equip.
// Only suppress direct GPU primitives inside the owned automatic dialog.
struct EquipVisualScope {
    bool active=false;
    EquipVisualScope(void* panePtr,void* infoPtr,uintptr_t caller){
        const auto phase=equipAutoPhase.load(std::memory_order_relaxed);
        const auto fade=equipVisualFadeTick.load(std::memory_order_relaxed);
        if((phase<2||phase>5)&&!fade)return;
        if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS||!slateWanted.load()||!liveRoute||
           preGameMirror.load()||loadingMirrorState.load()||equipVisualOwner.load(std::memory_order_relaxed))return;
        const auto pane=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
        if(!info||!dataPtr(pane))return;
        const auto link=warpLink(caller);
        const bool rootCall=pane==info+0x3e8;
        if(link!=0x03c4aba4u&&!(rootCall&&link==0x03c54504u))return;
        auto popup=equipAutoPopupInfo.load(std::memory_order_relaxed);
        if(!popup&&(phase==2||phase==3)&&info>=0x1bd0u&&pane==info+0x3e8&&
           named(pane,"RootPane")&&!readPtr(pane+0xc)){
            const auto ui=inspectUI();
            if(inventorySlot(ui,0x3a)==info-0x1bd0u){popup=info;equipAutoPopupInfo=info;}
        }
        if(fade&&info==equipVisualFadeInfo.load(std::memory_order_relaxed)){
            const auto now=uint32_t(OSGetTime());
            if(now-fade<=uint32_t(OSMillisecondsToTicks(equipVisualFadeMs)))popup=info;
        }
        bool hide=false;
        if(info==popup){
            const auto root=info+0x3e8;
            if(named(root,"RootPane")&&!readPtr(root+0xc)){
                auto p=pane;
                for(unsigned i=0;i<16&&p;++i){
                    if(p==root){hide=true;break;}
                    p=readPtr(p+0xc);
                }
            }
        }
        // Separate native focus corners are not children of the dialog.
        // Leave the ordinary grid cursor alone after the confirm press.
        if(!hide&&phase>=2&&phase<=4&&popup&&info==equipAutoCursorInfo.load(std::memory_order_relaxed)&&
           pane==info+0x29c&&named(pane,"Pa_Cursor_00")&&
           named(info+0x1f4,"RootPane")&&!readPtr(info+0x1f4+0xc)&&readPtr(pane+0xc)==info+0x1f4)
            hide=true;
        if(hide){
            uintptr_t expected=0;
            const auto thread=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
            active=thread&&equipVisualOwner.compare_exchange_strong(expected,thread);
        }
    }
    ~EquipVisualScope(){if(active)equipVisualOwner=0;}
};
static bool hideEquipVisualDraw(){
    const auto owner=equipVisualOwner.load(std::memory_order_relaxed);
    return owner&&owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread());
}
static void observeEquipPopup(void* panePtr,void* infoPtr,uintptr_t caller){
    const auto phase=equipAutoPhase.load(std::memory_order_relaxed);
    if(phase!=2&&phase!=3)return;
    const auto info=equipAutoPopupInfo.load(std::memory_order_relaxed);
    if(!info||reinterpret_cast<uintptr_t>(infoPtr)!=info||warpLink(caller)!=0x03c4aba4u)return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane))return;
    const auto now=uint32_t(OSGetTime());
    const auto parent=readPtr(pane+0xc);
    unsigned row=4;
    const char* names[]={"Pa_Btn_00","Pa_Btn_01","Pa_Btn_02","Pa_Btn_03"};
    if(named(pane,"B_Hit_00")||named(pane,"N_Disable_00")||named(pane,"N_Disable_01")){
        for(unsigned i=0;i<4;++i)if(named(parent,names[i])){row=i;break;}
        if(row<4){
            if(named(pane,"N_Disable_00")&&visiblePane(pane))equipRowEnabled[row]=now;
            else if(named(pane,"N_Disable_01")&&visiblePane(pane))equipRowDisabled[row]=now;
            else if(named(pane,"B_Hit_00")){
                float m[12]{},dims[2]{};
                if(sampleActionVector(pane+0x3c,dims,2)&&std::fabs(dims[0]-230.0f)<2.0f&&
                   std::fabs(dims[1]-54.0f)<2.0f&&readAffine(pane+0x48,m)&&
                   std::fabs(m[3])<650.0f&&std::fabs(m[7])<340.0f){
                    equipRowX[row]=int32_t(std::lround(m[3]*10));equipRowY[row]=int32_t(std::lround(m[7]*10));equipRowHit[row]=now;
                }
            }
        }
    }
    // Native action popup receiver 0x3a. Read the actual row cursor and
    // first hit-box that were present in the user's manual Equip trace.
    if(named(pane,"N_Cursor_00")&&visiblePane(pane)){
        const char* rows[]={"Pa_Btn_00","Pa_Btn_01","Pa_Btn_02","Pa_Btn_03"};
        float dims[2]{};
        if(!sampleActionVector(pane+0x3c,dims,2)||std::fabs(dims[0]-230.0f)>2.0f||std::fabs(dims[1]-54.0f)>2.0f)return;
        float m[12]{};
        if(!readAffine(pane+0x48,m)||std::fabs(m[3])>650.0f||std::fabs(m[7])>340.0f)return;
        for(unsigned k=0;k<4;++k)if(named(parent,rows[k])){equipPopupRowTick[k]=now;break;}
        return;
    }
    if(named(pane,"B_Hit_00")&&named(parent,"Pa_Btn_00")){
        float dims[2]{};
        if(sampleActionVector(pane+0x3c,dims,2)&&std::fabs(dims[0]-230.0f)<2.0f&&std::fabs(dims[1]-54.0f)<2.0f){
            float m[12]{};
            if(readAffine(pane+0x48,m)&&std::fabs(m[3])<650.0f&&std::fabs(m[7])<340.0f){
                equipAutoLabelX=int32_t(std::lround(m[3]*10));equipAutoLabelY=int32_t(std::lround(m[7]*10));equipPopupHitTick=now;
            }
        }
        return;
    }
    if(named(pane,"N_Disable_01")&&named(parent,"Pa_Btn_00")&&visiblePane(pane)){equipPopupDisabledTick=now;return;}
    if(!named(pane,"T_Btn_00")||!named(parent,"N_Disable_00")||!visiblePane(pane))return;
    const auto button=readPtr(parent+0xc);
    if(!named(button,"Pa_Btn_00"))return;
    const auto group=readPtr(button+0xc);
    if(!named(group,"N_TypeBtn_00")&&!named(group,"N_TypeBtn_01")&&!named(group,"N_TypeBtn_02")&&!named(group,"N_TypeBtn_03"))return;
    float dims[2]{};
    if(!sampleActionVector(button+0x3c,dims,2)||std::fabs(dims[0]-286.0f)>2.0f||std::fabs(dims[1]-110.0f)>2.0f)return;
    // A rendered, enabled first label in the verified equipment action
    // layout authenticates the popup. Do not depend on text-storage offsets
    // or animated parent visibility; allow the game's localized label.
    equipPopupSeenTick=now;
    if(!visiblePane(parent))return;
    equipAutoLabelTick=now;
    inventoryLiveTick=now;
}
static void captureEquipPane(void* panePtr,void* infoPtr,uintptr_t caller) {
    const auto serial=equipTraceActive.load(std::memory_order_relaxed);
    if(!serial||travelTraceState.load(std::memory_order_relaxed)!=1||
       retainedMenuButton.load()!=VPAD_BUTTON_PLUS||preGameMirror.load()||loadingMirrorState.load())return;
    if(equipTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){equipTraceGate.clear();}} unlock;
    if(serial!=equipTraceActive.load()||serial>equipPressCount||travelTraceState.load()!=1)return;
    auto& press=equipPresses[serial-1];
    const auto age=uint32_t(OSTicksToMilliseconds(uint32_t(OSGetTime())-press.tick));
    if(age>850u){equipTraceActive=0;return;}
    if(age<180u||press.paneCount>=equipPaneMax||press.attempts>=4096)return;
    ++press.attempts;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
    if(!dataPtr(pane))return;
    EquipPane r{};r.pane=pane;r.info=info;r.parent=readPtr(pane+0xc);r.caller=warpLink(caller);
    copyPaneName(r.name,pane);if(!r.name[0])return;
    if(dataPtr(r.parent))copyPaneName(r.parentName,r.parent);
    unsigned sameInfo=0;
    for(unsigned i=0;i<press.paneCount;++i){
        const auto& prior=press.panes[i];
        if(prior.info==info){
            ++sameInfo;
            if(!strcmp(prior.name,r.name)&&!strcmp(prior.parentName,r.parentName))return;
        }
    }
    if(sameInfo>=48)return;
    if(!readAffine(pane+0x48,r.model)||!sampleActionVector(pane+0x3c,r.size,2)||
       std::fabs(r.model[3])>700.0f||std::fabs(r.model[7])>400.0f)return;
    r.root=pane;
    for(unsigned i=0;i<10;++i){
        const auto next=readPtr(r.root+0xc);if(!next||next==r.root)break;r.root=next;
    }
    copyPaneName(r.rootName,r.root);
    press.panes[press.paneCount++]=r;
}
// Optional bounded inventory sample on an explicitly armed tap. The live
// draw receiver is the only source; no native-data reads in VPAD input.
static void captureMenuTouchPane(void* panePtr,void* infoPtr,uintptr_t caller) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||
       menuTraceKind.load(std::memory_order_relaxed)!=2)return;
    const auto now=uint32_t(OSGetTime()),tick=menuTraceTick.load();
    if(now-tick<uint32_t(OSMillisecondsToTicks(menuTraceDelay.load())))return;
    if(now-tick>uint32_t(OSMillisecondsToTicks(750))||menuTraceAttempts.fetch_add(1)>=8192){
        menuTraceKind=0;return;
    }
    if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS&&menuTouchKind.load()!=2)return;
    if(preGameMirror.load()||loadingMirrorState.load())return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane))return;
    char name[25]{};copyPaneName(name,pane);
    const bool focus=strstr(name,"Cursor")||strstr(name,"Select")||strstr(name,"Focus")||strstr(name,"Kakko")||
        strstr(name,"Decide")||strstr(name,"Highlight")||strstr(name,"Frame");
    const bool content=!strcmp(name,"Pa_Icon_00")||strstr(name,"Slot")||strstr(name,"Item");
    if(!focus&&!content)return;
    if(menuTraceGate.test_and_set())return;
    struct Unlock {~Unlock(){menuTraceGate.clear();}} unlock;
    auto& n=menuTraceCount[1];auto* rows=menuTraceRows[1];
    const auto serial=menuTraceSerial.load();
    unsigned count=0,contentCount=0;
    for(unsigned i=0;i<n;++i)if(rows[i].serial==serial){
        if(rows[i].pane==pane)return;
        ++count;if(!strcmp(rows[i].name,"Pa_Icon_00"))++contentCount;
    }
    if(n>=128||count>=64||(!focus&&count>=36)||(!focus&&contentCount>=30))return;
    MenuTraceRow r{};r.kind=2;r.serial=serial;r.xy=menuTouchXY.load();r.pane=pane;r.parent=readPtr(pane+0x0c);
    r.info=reinterpret_cast<uintptr_t>(infoPtr);r.caller=warpLink(caller);
    strncpy(r.name,name,sizeof r.name-1);
    if(dataPtr(r.parent))copyPaneName(r.parentName,r.parent);
    if(!readAffine(pane+0x48,r.model)||!sampleActionVector(pane+0x3c,r.size,2))return;
    rows[n++]=r;
}
// A tap collects visible item-cell centers from the verified native
// grid, then stops all pane-name scans. The standalone focus cursor's
// four real model uploads give the current selection on subsequent draws.
static void captureInventoryGrid(void* panePtr,void* infoPtr,uintptr_t caller) {
    if(!inventoryNavCollect.load(std::memory_order_relaxed)||
       !inventoryNavActive.load(std::memory_order_relaxed)||
       retainedMenuButton.load()!=VPAD_BUTTON_PLUS)return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(warpLink(caller)!=0x03c4aba4u||!dataPtr(pane)||!named(pane,"Pa_Icon_00")||
       !named(readPtr(pane+0x0c),"N_Invalid_02"))return;
    float m[12]{},size[2]{},proj[16]{};
    if(!readAffine(pane+0x48,m)||!sampleActionVector(pane+0x3c,size,2)||
       !readControlFloats(infoPtr,proj,16)||std::fabs(proj[0]-1.545456f)>0.02f||
       std::fabs(proj[5]-2.747478f)>0.02f||
       std::fabs(size[0]-76.8f)>2.0f||std::fabs(size[1]-82.0f)>2.0f||
       std::fabs(m[0]-1.0f)>0.03f||std::fabs(m[5]-1.0f)>0.03f||
       std::fabs(m[3])>600.0f||std::fabs(m[7])>320.0f)return;
    if(inventoryNavGate.test_and_set())return;
    struct Unlock {~Unlock(){inventoryNavGate.clear();}} unlock;
    if(!inventoryNavActive.load()||!inventoryNavCollect.load())return;
    auto& a=inventoryNav;
    if(uint32_t(OSGetTime())-a.start>uint32_t(OSMillisecondsToTicks(800))){
        inventoryNavCollect=false;inventoryNavActive=false;return;
    }
    for(unsigned j=0;j<a.count;++j)if(std::fabs(a.cells[j].x-m[3])<1.0f&&std::fabs(a.cells[j].y-m[7])<1.0f)return;
    if(a.count<64)a.cells[a.count++]={m[3],m[7]};
}
static bool inventoryNearest(const InventoryNav& a,float x,float y,float tolerance,float& ox,float& oy) {
    float best=tolerance*tolerance;bool hit=false;
    for(unsigned i=0;i<a.count;++i){
        const auto& c=a.cells[i];const float dx=c.x-x,dy=c.y-y,d=dx*dx+dy*dy;
        if(std::fabs(dx)>tolerance||std::fabs(dy)>tolerance||d>=best)continue;
        best=d;ox=c.x;oy=c.y;hit=true;
    }
    return hit;
}
// Native stamp selector: scoped to the observed AppMap selector state and
// its real Pa_StampBox_00 subtree. Tap a visible icon, steer only the native
// focus. A/B remain physical; never place a stamp on an inferred focus.
struct PinTouchCell {uintptr_t pane;float x,y,w,h;uint32_t tick;};
struct PinTouchNav {
    PinTouchCell cells[48];unsigned count=0;
    uint32_t start=0,command=0,focusTick=0;
    float tx=0,ty=0,fx=0,fy=0,prior=0;
    uintptr_t target=0;unsigned steps=0,release=0;
    bool down=false,active=false;
};
static PinTouchNav pinTouch{};
static std::atomic_flag pinTouchGate=ATOMIC_FLAG_INIT;
static std::atomic<uintptr_t> pinTouchRoot{0};
static std::atomic<unsigned> pinTouchCells{0},pinTouchFocus{0},pinTouchResult{0};
static bool pinFresh(uint32_t now,uint32_t tick,unsigned ms=180){
    return tick&&now-tick<=uint32_t(OSMillisecondsToTicks(ms));
}
static void capturePinTouchPane(void* panePtr,void* infoPtr){
    const auto root=pinTouchRoot.load(std::memory_order_relaxed);
    if(!root||routeTvOwner.load(std::memory_order_relaxed)!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(pane)||!visiblePane(pane))return;
    char name[25]{};copyPaneName(name,pane);
    const bool cursor=!strcmp(name,"Pa_Cursor_00")||!strcmp(name,"N_Cursor_00");
    const bool cell=!strncmp(name,"P_StampIcon_",12)||!strncmp(name,"P_Icon_",7)||
        !strncmp(name,"P_MapPin_",9)||!strncmp(name,"P_Pin_",6)||!strncmp(name,"N_MapPin_",9)||
        !strncmp(name,"N_StampBtn_",11)||!strcmp(name,"B_Hit_00");
    if(!cursor&&!cell)return;
    auto p=pane;bool within=false;
    for(unsigned d=0;p&&d<12;++d){
        if(!visiblePane(p))return;
        if(p==root){within=true;break;}
        const auto parent=readPtr(p+0xc);if(parent==p)return;p=parent;
    }
    if(!within)return;
    float m[12]{},size[2]{},proj[16]{};
    if(!readAffine(pane+0x48,m)||!sampleActionVector(pane+0x3c,size,2)||
       !readControlFloats(infoPtr,proj,16)||std::fabs(proj[0]-1.545456f)>0.04f||
       std::fabs(proj[5]-2.747478f)>0.04f||
       std::fabs(m[3])>640.0f||std::fabs(m[7])>360.0f||
       std::fabs(m[1])+std::fabs(m[4])>0.05f)return;
    const float w=std::fabs(size[0]*m[0]),h=std::fabs(size[1]*m[5]);
    if(w<12||h<12||w>140||h>140||pinTouchGate.test_and_set())return;
    struct Unlock {~Unlock(){pinTouchGate.clear();}} unlock;
    if(pinTouchRoot.load()!=root)return;
    const auto now=uint32_t(OSGetTime());
    if(cursor){
        // Prefer the independently observed, four-corner native cursor.
        if(pinTouchFocus.load()!=1||!pinFresh(now,pinTouch.focusTick)){
            pinTouch.fx=m[3];pinTouch.fy=m[7];pinTouch.focusTick=now;pinTouchFocus=2;
        }
        return;
    }
    auto& a=pinTouch;
    unsigned slot=a.count;
    for(unsigned i=0;i<a.count;++i)if(a.cells[i].pane==pane){slot=i;break;}
    if(slot==a.count){
        if(a.count<48)++a.count;
        else{for(unsigned i=0;i<a.count;++i)if(!pinFresh(now,a.cells[i].tick)){slot=i;break;}}
    }
    if(slot>=48)return;
    a.cells[slot]={pane,m[3],m[7],w,h,now};
    pinTouchCells=a.count;
}
static void publishPinTouchFocus(){
    if(!pinTouchRoot.load()||inventoryCornerMask!=15||pinTouchGate.test_and_set())return;
    struct Unlock {~Unlock(){pinTouchGate.clear();}} unlock;
    const auto& x=inventoryCornerX;const auto& y=inventoryCornerY;
    const float w=(x[1]+x[3]-x[0]-x[2])*0.5f,h=(y[0]+y[1]-y[2]-y[3])*0.5f;
    if(w<10||w>180||h<10||h>180||
       std::fabs(x[0]-x[2])+std::fabs(x[1]-x[3])+std::fabs(y[0]-y[1])+std::fabs(y[2]-y[3])>20)return;
    pinTouch.fx=(x[0]+x[1]+x[2]+x[3])*0.25f;
    pinTouch.fy=(y[0]+y[1]+y[2]+y[3])*0.25f;
    pinTouch.focusTick=uint32_t(OSGetTime());pinTouchFocus=1;
}
static bool servicePinTouch(VPADStatus* b,unsigned count){
    if(!count)return false;
    const auto now=uint32_t(OSGetTime());
    uintptr_t root=0;bool selector=false;
    if(liveRoute&&markerTrial&&fullMapTouchOwned()&&
       !preGameMirror.load()&&!loadingMirrorState.load()&&!promptState.load()){
        const auto ui=inspectUI();unsigned id=0;
        selector=ui.modeOK&&ui.mapMode==1&&ui.screen&&ui.icon.nameOK&&
           knownEditState(readPtr(ui.screen+0xc8u),id)&&id==0x37u;
        if(selector){
            const auto cut=readPtr(ui.icon.ptr+0xc);
            if(named(cut,"N_Cut_01"))root=stockChild(cut,"Pa_StampBox_00");
            if(root&&!visiblePane(root))root=0;
        }
    }
    if(!selector&&!pinTouchRoot.load())return false;
    if(pinTouchGate.test_and_set()){
        if(selector)clearTouchSamples(b,count);
        return selector;
    }
    struct Unlock{~Unlock(){pinTouchGate.clear();}} unlock;
    auto& a=pinTouch;
    if(pinTouchRoot.load()!=root){
        a={};pinTouchRoot=root;
        if(root){pinTouchCells=0;pinTouchFocus=0;pinTouchResult=1;}
    }
    if(!selector)return false;
    menuAimActive=false;menuAimDrive=0;
    bool touch=false,manual=false;VPADTouchData raw{};
    for(unsigned i=0;i<count;++i){
        const auto& p=b[i];
        manual|=((p.hold|p.trigger)&~stockRepeatMask)||std::fabs(p.leftStick.x)>0.15f||
            std::fabs(p.leftStick.y)>0.15f||std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f;
        const VPADTouchData samples[]={p.tpNormal,p.tpFiltered1,p.tpFiltered2};
        for(const auto& t:samples){touch|=t.touched;if(!raw.touched&&t.touched&&t.validity==VPAD_VALID)raw=t;}
    }
    const bool newTouch=touch&&!a.down;a.down=touch;touchDown=touch;touchDrain=touch;
    clearTouchSamples(b,count);
    if(manual&&a.active){a.active=false;pinTouchResult=7;}
    if(a.release){
        const auto button=a.release;
        if(a.active&&!manual&&!touch&&now-a.command<uint32_t(OSMillisecondsToTicks(40))){
            for(unsigned i=0;i<count;++i){b[i].hold|=button;b[i].release&=~button;}
            return true;
        }
        a.release=0;
        for(unsigned i=0;i<count;++i)if(!((b[i].hold|b[i].trigger)&button))b[i].release|=button;
        return true;
    }
    if(!root||manual)return true;
    if(newTouch){
        a.active=false;a.steps=0;pinTouchResult=2;
        VPADTouchData position{};
        if(!raw.touched)return true;
        VPADGetTPCalibratedPointEx(VPAD_CHAN_0,VPAD_TP_854X480,&position,&raw);
        if(!position.touched||position.validity!=VPAD_VALID||position.x>=854||position.y>=480)return true;
        const float x=(float(position.x)/854.0f-0.5f)*1280.0f,y=(0.5f-float(position.y)/480.0f)*720.0f;
        float best=1.0e10f;const PinTouchCell* hit=nullptr;
        for(unsigned i=0;i<a.count;++i){
            const auto& c=a.cells[i];if(!pinFresh(now,c.tick))continue;
            const float dx=x-c.x,dy=y-c.y,d=dx*dx+dy*dy;
            if(std::fabs(dx)<=c.w*0.5f+8&&std::fabs(dy)<=c.h*0.5f+8&&d<best){best=d;hit=&c;}
        }
        if(!hit){pinTouchResult=3;return true;}
        a.target=hit->pane;a.tx=hit->x;a.ty=hit->y;a.start=now;a.active=true;pinTouchResult=4;
    }
    if(touch||!a.active)return true;
    if(!pinFresh(now,a.start,3000)){a.active=false;pinTouchResult=8;return true;}
    bool targetFresh=false;const PinTouchCell* focus=nullptr;float near=1.0e10f;
    if(!pinFresh(now,a.focusTick)){pinTouchResult=5;return true;}
    for(unsigned i=0;i<a.count;++i){
        const auto& c=a.cells[i];if(!pinFresh(now,c.tick))continue;
        if(c.pane==a.target&&std::fabs(c.x-a.tx)<5&&std::fabs(c.y-a.ty)<5)targetFresh=true;
        const float dx=a.fx-c.x,dy=a.fy-c.y,d=dx*dx+dy*dy;
        if(std::fabs(dx)<=c.w*0.5f+10&&std::fabs(dy)<=c.h*0.5f+10&&d<near){near=d;focus=&c;}
    }
    if(!targetFresh||!focus){pinTouchResult=5;return true;}
    const float dx=a.tx-focus->x,dy=a.ty-focus->y,d=std::sqrt(dx*dx+dy*dy);
    if(d<10){a.active=false;pinTouchResult=6;return true;}
    if(a.steps){
        const auto elapsed=now-a.command;
        if(elapsed<uint32_t(OSMillisecondsToTicks(100)))return true;
        if(d>=a.prior-5){
            if(elapsed<uint32_t(OSMillisecondsToTicks(350)))return true;
            a.active=false;pinTouchResult=8;return true;
        }
    }
    if(a.steps>=10){a.active=false;pinTouchResult=8;return true;}
    const unsigned button=std::fabs(dx)>std::fabs(dy)?(dx>0?VPAD_BUTTON_RIGHT:VPAD_BUTTON_LEFT):
        (dy>0?VPAD_BUTTON_UP:VPAD_BUTTON_DOWN);
    a.prior=d;a.command=now;++a.steps;a.release=button;
    b[0].trigger|=button;
    for(unsigned i=0;i<count;++i){b[i].hold|=button;b[i].release&=~button;}
    return true;
}
static void publishInventoryFocus() {
    if(pinTouchRoot.load()){publishPinTouchFocus();return;}
    if(inventoryCornerMask!=15)return;
    if(equipAutoPhase.load()==3){
        const auto now=uint32_t(OSGetTime()),label=equipAutoLabelTick.load();
        const auto& x=inventoryCornerX;const auto& y=inventoryCornerY;
        const float w=(x[1]+x[3]-x[0]-x[2])*0.5f,h=(y[0]+y[1]-y[2]-y[3])*0.5f;
        const float cx=(x[0]+x[1]+x[2]+x[3])*0.25f,cy=(y[0]+y[1]+y[2]+y[3])*0.25f;
        const auto hit=equipPopupHitTick.load();
        if(label&&hit&&now-label<uint32_t(OSMillisecondsToTicks(250))&&now-hit<uint32_t(OSMillisecondsToTicks(250))&&
           w>70.0f&&w<380.0f&&h>10.0f&&h<145.0f&&
           std::fabs(x[0]-x[2])+std::fabs(x[1]-x[3])+std::fabs(y[0]-y[1])+std::fabs(y[2]-y[3])<24.0f){
            equipFocusX=int32_t(std::lround(cx*10));equipFocusY=int32_t(std::lround(cy*10));equipAutoFocusTick=now;
        }
    }
    const bool settling=equipAutoPhase.load()==1;
    if((!inventoryNavActive.load()&&!settling)||inventoryNavGate.test_and_set())return;
    struct Unlock {~Unlock(){inventoryNavGate.clear();}} unlock;
    if(!inventoryNavActive.load()&&!settling)return;
    const auto& x=inventoryCornerX;const auto& y=inventoryCornerY;
    // Clockwise native corners: top-left, top-right, bottom-left, bottom-right.
    const float w=(x[1]+x[3]-x[0]-x[2])*0.5f,h=(y[0]+y[1]-y[2]-y[3])*0.5f;
    if(w<45.0f||w>100.0f||h<45.0f||h>100.0f||
       std::fabs(x[0]-x[2])+std::fabs(x[1]-x[3])+std::fabs(y[0]-y[1])+std::fabs(y[2]-y[3])>16.0f)return;
    auto& a=inventoryNav;
    const float cx=(x[0]+x[1]+x[2]+x[3])*0.25f,cy=(y[0]+y[1]+y[2]+y[3])*0.25f;
    float sx=0,sy=0;
    if(!inventoryNearest(a,cx,cy,23.0f,sx,sy))return;
    if(settling){
        if(a.ready&&std::fabs(a.targetX-sx)<2.0f&&std::fabs(a.targetY-sy)<2.0f)equipAutoGridTick=uint32_t(OSGetTime());
        else {equipAutoGridTick=0;equipAutoReady=0;}
        return;
    }
    if(!a.ready){
        const float tx=(float(a.xy&0xffffu)/854.0f-0.5f)*1280.0f;
        const float ty=(0.5f-float(a.xy>>16)/480.0f)*720.0f;
        // The entire real cell is a touch target, including its margins.
        float best=1.0e10f;bool hit=false;
        for(unsigned i=0;i<a.count;++i){
            const auto& cell=a.cells[i];const float dx=cell.x-tx,dy=cell.y-ty,d=dx*dx+dy*dy;
            if(std::fabs(dx)<=49.0f&&std::fabs(dy)<=49.0f&&d<best){
                best=d;a.targetX=cell.x;a.targetY=cell.y;hit=true;
            }
        }
        if(!hit)return;
        a.ready=true;inventoryNavCollect=false;
    }
    a.currentX=sx;a.currentY=sy;a.frame=uint32_t(OSGetTime());
    if(a.released&&std::fabs(a.targetX-sx)<2.0f&&std::fabs(a.targetY-sy)<2.0f)
        captureEquipFocus(a.start,a.xy);
}
struct InventoryNavScope {
    bool active=false;
    InventoryNavScope(void* panePtr,void* infoPtr,uintptr_t caller) {
        const bool pin=pinTouchRoot.load(std::memory_order_relaxed)!=0;
        if((!pin&&((!inventoryNavActive.load(std::memory_order_relaxed)&&equipAutoPhase.load(std::memory_order_relaxed)!=3&&equipAutoPhase.load(std::memory_order_relaxed)!=1)||retainedMenuButton.load()!=VPAD_BUTTON_PLUS))||
           inventoryNavOwner.load(std::memory_order_relaxed))return;
        const auto p=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
        if(p<0x460u||p-0x460u+0x1c4u!=info||warpLink(caller)!=0x03c4aba4u||!named(p,"Pa_Cursor_00"))return;
        const auto root=p-0x460u+0x3b8u;
        float proj[16]{};
        if(!named(root,"RootPane")||readPtr(root+0x0c)||readPtr(p+0x0c)!=root||
           !readControlFloats(infoPtr,proj,16)||std::fabs(proj[0]-1.545456f)>0.02f||
           std::fabs(proj[5]-2.747478f)>0.02f)return;
        inventoryCornerMask=0;inventoryNavOwner=reinterpret_cast<uintptr_t>(OSGetCurrentThread());active=true;
    }
    ~InventoryNavScope(){if(active){publishInventoryFocus();inventoryNavOwner=0;}}
};
static void observeInventoryNavUniform(unsigned offset,unsigned count,const void* data) {
    const auto owner=inventoryNavOwner.load(std::memory_order_relaxed);
    const bool popup=equipAutoPhase.load()==3||pinTouchRoot.load()!=0;
    if(!owner||(offset!=12&&(!popup||offset!=16))||count!=12||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    float m[12]{};
    if(!readControlFloats(data,m,12)||std::fabs(m[11]+989.092f)>2.0f||
       std::fabs(m[2])+std::fabs(m[6])+std::fabs(m[8])+std::fabs(m[9])>0.02f||
       std::fabs(m[10]-1.0f)>0.02f)return;
    const unsigned indices[]={0u,1u,4u,5u};
    for(unsigned i:indices)if(std::fabs(m[i])<(popup?0.025f:0.07f)||std::fabs(m[i])>(popup?1.25f:0.40f))return;
    unsigned k=4;
    if(m[0]<0&&m[1]>0&&m[4]<0&&m[5]<0)k=0;
    if(m[0]<0&&m[1]<0&&m[4]>0&&m[5]<0)k=1;
    if(m[0]>0&&m[1]>0&&m[4]<0&&m[5]>0)k=2;
    if(m[0]>0&&m[1]<0&&m[4]>0&&m[5]>0)k=3;
    if(k<4){inventoryCornerX[k]=m[3];inventoryCornerY[k]=m[7];inventoryCornerMask|=1u<<k;}
}
static void serviceInventoryNav(VPADStatus* b,unsigned count) {
    if(!count||(!inventoryNavActive.load()&&!inventoryNavRelease.load())||inventoryNavGate.test_and_set())return;
    struct Unlock {~Unlock(){inventoryNavGate.clear();}} unlock;
    auto& a=inventoryNav;
    const auto now=uint32_t(OSGetTime()),copy=menuCopyTick.load();
    const bool owned=retainedMenuButton.load()==VPAD_BUTTON_PLUS&&slateWanted.load()&&liveRoute&&
        !preGameMirror.load()&&!loadingMirrorState.load()&&!promptState.load()&&!directRequestEpoch.load();
    const bool menu=owned&&menuTouchKind.load()==2&&copy&&now-copy<=uint32_t(OSMillisecondsToTicks(250));
    bool touch=false,manual=false;
    for(unsigned i=0;i<count;++i){
        const auto& p=b[i];
        manual|=((p.hold|p.trigger)&~stockRepeatMask)||std::fabs(p.leftStick.x)>0.15f||
            std::fabs(p.leftStick.y)>0.15f||std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f;
        touch|=p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched;
    }
    if(manual||!owned||now-a.start>uint32_t(OSMillisecondsToTicks(5000))||(touch&&a.released)){
        if(inventoryNavActive.load())equipDiag(manual||touch?11:(!owned?10:12));
        inventoryNavActive=false;inventoryNavCollect=false;
    }
    // One short held D-pad pulse, followed by an ordinary release and
    // native focus feedback. Never synthesize A or use/equip an item.
    const auto pending=inventoryNavRelease.load();
    if(pending){
        if(inventoryNavActive.load()&&!manual&&!touch&&menu&&now-a.command<uint32_t(OSMillisecondsToTicks(40))){
            for(unsigned i=0;i<count;++i){b[i].hold|=pending;b[i].release&=~pending;}
            return;
        }
        inventoryNavRelease=0;
        if(menu)for(unsigned i=0;i<count;++i)if(!((b[i].hold|b[i].trigger)&pending))b[i].release|=pending;
        return;
    }
    if(!inventoryNavActive.load()||touch||!menu)return;
    a.released=true;
    if(!a.ready){
        if(now-a.start>uint32_t(OSMillisecondsToTicks(800))){inventoryNavActive=false;inventoryNavCollect=false;equipDiag(12);}
        return;
    }
    if(!a.frame||now-a.frame>uint32_t(OSMillisecondsToTicks(120)))return;
    const float dx=a.targetX-a.currentX,dy=a.targetY-a.currentY,d=std::sqrt(dx*dx+dy*dy);
    if(d<10.0f){
        inventoryNavActive=false;resetEquipAuto();equipAutoStart=now;equipAutoGridTick=a.frame;equipAutoPhase=1;equipDiag(2);
        return;
    }
    if(a.steps){
        const auto elapsed=now-a.command;
        if(elapsed<uint32_t(OSMillisecondsToTicks(55)))return;
        if(d>=a.priorDistance-10.0f){
            if(elapsed<uint32_t(OSMillisecondsToTicks(300)))return;
            inventoryNavActive=false;equipDiag(12);return;
        }
    }
    if(a.steps>=12){inventoryNavActive=false;equipDiag(12);return;}
    const unsigned button=std::fabs(dx)>15.0f?(dx>0?VPAD_BUTTON_RIGHT:VPAD_BUTTON_LEFT):
        (dy>0?VPAD_BUTTON_UP:VPAD_BUTTON_DOWN);
    a.priorDistance=d;a.command=now;++a.steps;inventoryNavRelease=button;
    b[0].trigger|=button;
    for(unsigned i=0;i<count;++i){b[i].hold|=button;b[i].release&=~button;}
}
static bool verifiedEquipTopRow(uint32_t now,uint32_t opened){
    const auto fresh=[now,opened](uint32_t t){return t&&int32_t(t-opened)>=0&&now-t<=uint32_t(OSMillisecondsToTicks(180));};
    if(!fresh(equipAutoFocusTick.load()))return false;
    unsigned top=4;int32_t y=-100000;bool tied=false;
    for(unsigned row=0;row<4;++row){
        if(!fresh(equipRowHit[row].load())||!fresh(equipPopupRowTick[row].load()))continue;
        const auto ry=equipRowY[row].load();
        if(ry>y+20){top=row;y=ry;tied=false;}
        else if(std::abs(ry-y)<=20)tied=true;
    }
    // v188 hardware: row 00 = -80, row 01 = -22, row 02 = +36.
    // User confirmed initial visible selection is Equip; larger native Y
    // means higher on screen. Refuse other rows and any ambiguous tie.
    return top<4&&!tied&&fresh(equipRowEnabled[top].load())&&!fresh(equipRowDisabled[top].load())&&
        std::abs(equipFocusX.load()-equipRowX[top].load())<350&&
        std::abs(equipFocusY.load()-equipRowY[top].load())<240;
}
static void serviceEquipAuto(VPADStatus* b,unsigned count){
    auto phase=equipAutoPhase.load(std::memory_order_relaxed);
    if((!phase&&!equipVisualFadeTick.load(std::memory_order_relaxed))||!count)return;
    const auto now=uint32_t(OSGetTime()),copy=menuCopyTick.load();
    bool manual=false;
    for(unsigned i=0;i<count;++i){
        const auto& p=b[i];
        manual|=((p.hold|p.trigger)&~stockRepeatMask)||p.tpNormal.touched||p.tpFiltered1.touched||p.tpFiltered2.touched||
            std::fabs(p.leftStick.x)>0.15f||std::fabs(p.leftStick.y)>0.15f||std::fabs(p.rightStick.x)>0.15f||std::fabs(p.rightStick.y)>0.15f;
    }
    const bool owned=retainedMenuButton.load()==VPAD_BUTTON_PLUS&&!preGameMirror.load()&&!loadingMirrorState.load()&&slateWanted.load();
    if(!phase){
        // Navigation and a new touch must not expose a closing popup.
        // A real A press is allowed to open the ordinary native menu.
        bool manualA=false;
        for(unsigned i=0;i<count;++i)manualA|=(b[i].trigger&VPAD_BUTTON_A)!=0;
        if(manualA||!owned||now-equipVisualFadeTick.load()>uint32_t(OSMillisecondsToTicks(equipVisualFadeMs))){
            equipVisualFadeTick=0;equipVisualFadeInfo=0;
        }
        return;
    }
    const auto grid=equipAutoGridTick.load(),popup=equipAutoLabelTick.load();
    const bool current=currentInventoryDraw(now)||(phase==1&&grid&&now-grid<=uint32_t(OSMillisecondsToTicks(250)))||
        (phase==3&&popup&&now-popup<=uint32_t(OSMillisecondsToTicks(250)));
    const bool menu=owned&&menuTouchKind.load()==2&&copy&&now-copy<=uint32_t(OSMillisecondsToTicks(250))&&current;
    if(manual||!owned){
        if((phase==2||phase==4)&&!manual)for(unsigned i=0;i<count;++i)b[i].release|=VPAD_BUTTON_A;
        equipDiag(manual?11:10);resetEquipAuto();return;
    }
    if(phase==5){
        uint32_t flag=0;const auto item=equipAutoItem.load();
        if(item&&readWord(item+0x14,flag)&&((flag>>24)&255u)==1){
            const auto popupInfo=equipAutoPopupInfo.load();
            // Publish the visual closing window before releasing the
            // active equip phase: render never sees an unowned gap.
            if(popupInfo){equipVisualFadeInfo=popupInfo;equipVisualFadeTick=now;}
            equipDiag(7);resetEquipAuto(popupInfo!=0);
            return;
        }
        if(now-equipAutoPulse.load()>uint32_t(OSMillisecondsToTicks(900))){equipDiag(14);resetEquipAuto();}
        return;
    }
    if(now-equipAutoStart.load()>uint32_t(OSMillisecondsToTicks(3000))){
        if(phase==2||phase==4)for(unsigned i=0;i<count;++i)b[i].release|=VPAD_BUTTON_A;
        if(phase==3){
            if(!equipPopupSeenTick.load())equipDiag(30);
            else if(!equipAutoLabelTick.load()||!equipPopupHitTick.load())equipDiag(31);
            else {
                const auto fresh=[now](uint32_t t){return t&&now-t<=uint32_t(OSMillisecondsToTicks(180));};
                if(!fresh(equipAutoLabelTick.load())||!fresh(equipPopupHitTick.load()))equipDiag(34);
                else if(!verifiedEquipTopRow(now,equipAutoPulse.load()))equipDiag(36);
                else equipDiag(33);
            }
        }else if(equipDiagCode.load()<24)equipDiag(15);resetEquipAuto();return;
    }
    // Drawing can briefly disappear while the native popup opens. Wait
    // for fresh evidence rather than treating one missed scan as cancellation.
    if(phase==2||phase==4){
        if((menu||(phase==4&&owned&&liveRoute&&state==recording&&!promptState.load()&&!directRequestEpoch.load()))&&
           now-equipAutoPulse.load()<uint32_t(OSMillisecondsToTicks(65))){
            for(unsigned i=0;i<count;++i){b[i].hold|=VPAD_BUTTON_A;b[i].release&=~VPAD_BUTTON_A;}
            return;
        }
        for(unsigned i=0;i<count;++i)b[i].release|=VPAD_BUTTON_A;
        if(phase==4){equipAutoPhase=5;equipDiag(6);return;}
        equipAutoReady=0;equipAutoItemTick=0;equipAutoPhase=3;equipDiag(4);return;
    }
    if(phase==1){
        const auto ready=equipAutoReady.load();
        if(!menu||!ready||now-ready>uint32_t(OSMillisecondsToTicks(250)))return;
    }else if(phase==3){
        const auto label=equipAutoLabelTick.load(),hit=equipPopupHitTick.load();
        const auto opened=equipAutoPulse.load();
        const auto fresh=[now,opened](uint32_t tick){
            return tick&&int32_t(tick-opened)>=0&&now-tick<=uint32_t(OSMillisecondsToTicks(180));
        };
        // The action popup is its own native receiver. A GamePad scan-copy
        // timestamp is not an input ownership ticket for that popup.
        // Require fresh enabled first-row layout and focus after opening.
        if(!fresh(label)||!fresh(hit)||!verifiedEquipTopRow(now,opened)||
           now-opened<uint32_t(OSMillisecondsToTicks(100))||
           !liveRoute||state!=recording||promptState.load()||directRequestEpoch.load()||
           stockPanState.load()||configInputResume.load()||stockInputUntilSlate.load())return;
        // Revalidate both native receivers and the exact still-unequipped
        // owned item immediately before forwarding the second A.
        const auto ui=inspectUI();
        uintptr_t receiver=0,root=0,item=0;
        if(!inventoryRootFor(ui,receiver,root)){equipDiag(37);resetEquipAuto();return;}
        const auto action=inventorySlot(ui,0x3a);
        if(!action||action+0x1bd0!=equipAutoPopupInfo.load()||
           !named(action+0x1fb8,"RootPane")||readPtr(action+0x1fb8+0xc)){equipDiag(37);resetEquipAuto();return;}
        const auto reject=equippableSelected(receiver,item);
        if(reject){equipDiag(reject);resetEquipAuto();return;}
        if(item!=equipAutoItem.load()){equipDiag(9);resetEquipAuto();return;}
    }else return;
    equipAutoPulse=now;equipAutoPhase=phase==1?2u:4u;
    equipDiag(phase==1?3:5);
    b[0].trigger|=VPAD_BUTTON_A;
    for(unsigned i=0;i<count;++i){b[i].hold|=VPAD_BUTTON_A;b[i].release&=~VPAD_BUTTON_A;}
}
// The inventory uses the same standalone native cursor layout (slot 68)
// as other selections. Its pane origin is zero, so capture the actual
// projection and model/rectangle uploads made inside that exact receiver.
// This is observation only and issues no GPU operations.
struct InventoryFocusScope {
    bool active=false;
    InventoryFocusScope(void* panePtr,void* infoPtr,uintptr_t caller) {
        if(travelTraceState.load(std::memory_order_relaxed)!=1||
           menuTraceKind.load(std::memory_order_relaxed)!=2||retainedMenuButton.load()!=VPAD_BUTTON_PLUS||
           menuFocusOwner.load(std::memory_order_relaxed)||warpLink(caller)!=0x03c4aba4u)return;
        const auto now=uint32_t(OSGetTime()),tick=menuTraceTick.load();
        if(now-tick<uint32_t(OSMillisecondsToTicks(menuTraceDelay.load()))||
           now-tick>uint32_t(OSMillisecondsToTicks(750)))return;
        const auto p=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
        if(p<0x460u||p-0x460u+0x1c4u!=info||!named(p,"Pa_Cursor_00"))return;
        const auto screen=p-0x460u,root=screen+0x3b8u;
        if(!named(root,"RootPane")||readPtr(root+0x0c)||readPtr(p+0x0c)!=root)return;
        if(menuTraceGate.test_and_set())return;
        const auto serial=menuTraceSerial.load();
        if(menuFocusCount>=3||(menuFocusCount&&menuFocusSamples[menuFocusCount-1].serial==serial)){
            menuTraceGate.clear();return;
        }
        auto& a=menuFocusSamples[menuFocusCount++];a={};
        a.serial=serial;a.xy=menuTouchXY.load();a.screen=screen;a.info=info;
        readControlFloats(infoPtr,a.projection,16);
        for(unsigned i=0;i<menuFocusWords;++i)a.valid[i]=readWord(screen+4*i,a.words[i]);
        menuFocusOwner=reinterpret_cast<uintptr_t>(OSGetCurrentThread());active=true;
        menuTraceGate.clear();
    }
    ~InventoryFocusScope(){if(active)menuFocusOwner=0;}
};
static void captureInventoryUniform(unsigned offset,unsigned count,const void* data) {
    const auto owner=menuFocusOwner.load(std::memory_order_relaxed);
    if(!owner||!((count==12&&(offset==12||offset==16))||(count==16&&(offset==28||offset==32))||
       (count==4&&offset==56))||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    if(menuTraceGate.test_and_set())return;
    if(menuFocusCount){
        auto& a=menuFocusSamples[menuFocusCount-1];
        if(a.count<32){
            auto& u=a.uniforms[a.count];
            if(readControlFloats(data,u.values,count)){u.offset=offset;u.count=count;++a.count;}
        }
    }
    menuTraceGate.clear();
}
// v154 hardware: MainScreen RootPane+0xa8 is the direct parent of
// Pa_Sensor_00; N_InOut_00 / N_Alpha_00 contains the three detection gauges.
// Their native effective alpha was exactly zero before/after detection.
static void observeLiveSensor(void* panePtr,void* infoPtr) {
    if(!sensorPixelHookReady.load(std::memory_order_relaxed)||!slateWanted.load(std::memory_order_relaxed)||
       !liveRoute||loadingMirrorState.load(std::memory_order_relaxed)||preGameMirror.load(std::memory_order_relaxed))return;
    const auto p=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
    if(sensorLiveHud&&sensorLiveHud!=p)return;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerFrame.eligible)return;
    if(!sensorLiveHud){
        if(sensorLiveTriedCount>=48||!dataPtr(p)||!named(p,"RootPane")||readPtr(p+0x0c))return;
        for(unsigned i=0;i<sensorLiveTriedCount;++i)if(sensorLiveTriedRoots[i]==p)return;
        sensorLiveTriedRoots[sensorLiveTriedCount++]=p;
        // Bounded direct-child lookup, once per actual root, not a HUD/tree scan per frame.
        const auto parent=p+0xa8u;
        if(readPtr(parent+0x0c)!=p)return;
        const auto root=stockChild(parent,"Pa_Sensor_00");
        const auto in=root?stockChild(root,"N_InOut_00"):0;
        const auto alpha=in?stockChild(in,"N_Alpha_00"):0;
        const auto g0=alpha?stockChild(alpha,"N_Gauge_00"):0;
        const auto g1=alpha?stockChild(alpha,"N_Gauge_01"):0;
        const auto g2=alpha?stockChild(alpha,"N_Gauge_02"):0;
        if(!g0||!g1||!g2)return;
        sensorLiveHud=p;sensorLiveInfo=info;sensorLiveRoot=root;sensorLiveAlpha=alpha;
        sensorLiveGauges[0]=g0;sensorLiveGauges[1]=g1;sensorLiveGauges[2]=g2;
        const auto plus=stockChild(alpha,"N_TypePlus_00");
        sensorLiveGlow=plus?stockChild(plus,"N_Gauge_04"):0;
        sensorGlowLast=0;sensorPulsePhase=0;
    }
    unsigned level=0,total=0,glow=0;
    if(info==sensorLiveInfo&&readPtr(sensorLiveRoot+0x0c)==p+0xa8u&&visiblePane(sensorLiveRoot)){
        for(unsigned i=0;i<3;++i){
            uint32_t attrs=0;const auto g=sensorLiveGauges[i];
            if(readPtr(g+0x0c)!=sensorLiveAlpha||!readWord(g+0x44,attrs)){
                sensorLiveHud=slateProHudRoot=0;sensorLiveTick=0;sensorLiveLevel=0;sensorLiveTriedCount=0;return;
            }
            const unsigned nativeAlpha=(attrs>>8)&255u;
            if(attrs&0x01000000u){
                total+=nativeAlpha;if(nativeAlpha>level)level=nativeAlpha;
            }
        }
        uint32_t attrs=0;
        if(sensorLiveGlow&&readWord(sensorLiveGlow+0x44,attrs)&&(attrs&0x01000000u))
            glow=(attrs>>8)&255u;
    }
    const auto now=uint32_t(OSGetTime()),last=sensorLiveTick.load();
    if(!level){sensorPulsePhase=0;sensorGlowLast=0;}
    else {
        // Gauge sum is a proximity proxy. Use a continuous phase so changes
        // in strength accelerate the pulse without resetting every frame.
        const unsigned period=1150u-(850u*total/765u);
        const unsigned elapsed=last?uint32_t(OSTicksToMilliseconds(uint32_t(now-last))):0;
        unsigned phase=sensorPulsePhase.load();
        const unsigned delayedPeak=32768u-(100u*65536u/period);
        if(!sensorLiveLevel.load()||elapsed>150u)phase=delayedPeak;
        else phase=(phase+elapsed*65536u/period)&65535u;
        // Resynchronise on a rising native Sensor+ glow when present.
        // This is visual timing evidence, not an audio callback.
        if(glow>=12u&&sensorGlowLast<12u)phase=delayedPeak;
        sensorGlowLast=glow;sensorPulsePhase=phase;
    }
    sensorLiveLevel=level;sensorLiveTick=now;
}
// Optional visual-only Pro HUD. Leave the native Normal HUD update engine,
// minimap render target, map sampling, sensor state and audio completely intact.
static bool slateProTvScope() {
    if(!configuredSlatePro.load(std::memory_order_relaxed)||!slateWanted.load(std::memory_order_relaxed)||
       !liveRoute||state!=recording||preGameMirror.load()||loadingMirrorState.load()||
       retainedMenuButton.load()||inventoryReceiver.load())return false;
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    return owner&&owner==routeTvOwner.load(std::memory_order_relaxed)&&
        owner==reinterpret_cast<uintptr_t>(OSGetCurrentThread())&&markerFrame.eligible&&
        !markerFrame.relocating&&markerFrame.target.w==1280&&markerFrame.target.h==720;
}
// Hardware A/B confirmed this exact picture and parent carry the stamps.
// Match only the relocated native icon pass, not full-map or TV callbacks.
static bool relocatedStampPicture(void* panePtr,void* infoPtr){
    const auto owner=markerOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||!markerTrial.load())return false;
    const auto& f=markerFrame;
    if(!f.eligible||!f.relocating||!f.sourceImage||f.target.image!=f.sourceImage||
       f.target.w!=192||f.target.h!=192)return false;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr);
    const auto info=reinterpret_cast<uintptr_t>(infoPtr);
    if(!info||info!=markerCache.info||!named(pane,"P_StampIcon_00"))return false;
    return named(readPtr(pane+0x0c),"N_MapStampBtn_00");
}
// The batch bypasses the ordinary model/projection upload hooks. Test the
// TV-layout-to-capture transform with the existing native viewport, using
// the verified marker-cut anchor rather than hardcoding a screen position.
// Restore the original full capture viewport before any sibling draws.
struct StampViewportTrial {
    bool active=false;
    float width=0,height=0;
    StampViewportTrial(void* pane,void* info){
        if(!relocatedStampPicture(pane,info)||!hdBound||!hdVP||!hdSC||
           hdFrameTier>=hdTierCount||hdFrameSource!=markerFrame.sourceImage)return;
        float map[12]{},icon[12]{};
        if(!readAffine(markerFrame.map+0x48,map)||!readAffine(markerCache.child+0x48,icon))return;
        // The ordinary rebase has already verified the common linear basis.
        // Require the original icon anchor to be in the observed lower-right
        // TV minimap region and the terrain anchor to be capture-centred.
        const float cx=icon[3],cy=icon[7];
        if(std::fabs(map[3])>2.0f||std::fabs(map[7])>2.0f||
           cx<300.0f||cx>620.0f||cy<-350.0f||cy>-100.0f)return;
        const auto size=hdSizes[hdFrameTier];
        width=float(size.width);height=float(size.height);
        const float sx=width/192.0f*(markerFrame.aspectProjection?slateAspectX:1.0f);
        const float sy=height/192.0f;
        GX2SetViewport(width*0.5f-(640.0f+cx)*sx,
                       height*0.5f-(360.0f-cy)*sy,
                       1280.0f*sx,720.0f*sy,0.0f,1.0f);
        active=true;
    }
    ~StampViewportTrial(){
        if(active)GX2SetViewport(0.0f,0.0f,width,height,0.0f,1.0f);
    }
};
static bool hideSlateProHudPane(void* panePtr,void* infoPtr) {
    if(!configuredSlatePro.load(std::memory_order_relaxed)||!sensorLiveHud)return false;
    const auto pane=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
    if(info!=sensorLiveInfo)return false;
    if(pane==sensorLiveHud&&slateProHudRoot!=pane&&slateProTvScope()){
        // Known MainScreen sibling groups; resolve once for each native root.
        static constexpr const char* names[]={"Pa_Time_00","Pa_Sensor_00","Pa_SoundGauge_00","Pa_TempMeter_00","Pa_Weather_00"};
        const auto parent=pane+0xa8u;
        if(readPtr(parent+0x0c)==pane&&readPtr(sensorLiveRoot+0x0c)==parent){
            for(unsigned i=0;i<5;++i)slateProHudPanes[i]=stockChild(parent,names[i]);
            slateProHudRoot=pane;
        }
    }
    if(slateProHudRoot!=sensorLiveHud)return false;
    for(const auto hidden:slateProHudPanes)if(hidden&&pane==hidden){
        if(!slateProTvScope()||readPtr(pane+0x0c)!=sensorLiveHud+0xa8u)return false;
        ++slateProHudHidden;return true;
    }
    return false;
}
static bool hideSlateProMapDraw(GX2PrimitiveMode mode,uint32_t count,uint32_t offset,uint32_t instances) {
    // Keep every native pane callback and texture bind. Within the verified
    // gameplay AppMap root, suppress only indexed draws to the actual TV
    // output image; preserve the native offscreen map and relocated icons.
    if(!configuredSlatePro.load(std::memory_order_relaxed)||!slateProTvScope())return false;
    if(markerFrame.proMapScope&&markerFrame.proTvImage&&
       markerFrame.target.image==markerFrame.proTvImage){
        ++slateProMapHidden;return true;
    }
    // Retain v164's validated final-picture fallback if the root scope was not reached.
    if(unsigned(mode)!=19||count!=4||offset||instances!=1)return false;
    const auto pane=capturePane.load(std::memory_order_relaxed);
    if(!pane||markerFrame.current!=pane||!preview.captured||
       preview.epoch!=generation||preview.owner!=markerOwner.load(std::memory_order_relaxed))return false;
    const auto owner=preview.owner;
    if(captureOwner.load(std::memory_order_relaxed)!=owner&&
       (traceOwner.load(std::memory_order_relaxed)!=owner||tracePane.load(std::memory_order_relaxed)!=pane))return false;
    ++slateProMapHidden;return true;
}
static const void* sensorBreathColor(unsigned offset,unsigned count,const void* data,float (&color)[4]) {
    if(offset!=4||count!=4||!slateWanted.load()||
       !liveRoute||loadingMirrorState.load()||preGameMirror.load())return data;
    const auto owner=swapOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return data;
    const auto tick=sensorLiveTick.load(),now=uint32_t(OSGetTime());
    const auto rune=runeLiveKind.load(),runeTick=runeLiveTick.load(),aim=runeAimTick.load(),burst=bombBurstTick.load();
    const bool bombHeld=isBombRune(rune)&&bombState(rune).load()==1;
    const bool aimActive=rune>=2&&rune<=4&&aim&&now-aim<=uint32_t(OSMillisecondsToTicks(200));
    const bool explosion=isBombRune(rune)&&burst&&now-burst<uint32_t(OSMillisecondsToTicks(bombBurstMs));
    const bool repeated=bombHeld||aimActive;
    const bool previewRune=rune&&rune<=5&&runeTick&&!cameraMirrorReceiver.load()&&!retainedMenuButton.load()&&
        (repeated||explosion||((!isBombRune(rune)||!burst)&&now-runeTick<uint32_t(OSMillisecondsToTicks(480))));
    const bool sensor=sensorLiveLevel.load(std::memory_order_relaxed)&&tick&&now-tick<=uint32_t(OSMillisecondsToTicks(150));
    if(!readControlFloats(data,color,4))return data;
    // Verified v154 existing RGB multiplier: native breathing scales
    // (1, .988, .776), with alpha 1. Refuse any other register use.
    const float breath=color[0];
    if(breath<0.0f||breath>1.01f||std::fabs(color[1]-0.988f*breath)>0.025f||
       std::fabs(color[2]-0.776f*breath)>0.025f||std::fabs(color[3]-1.0f)>0.002f)return data;
    // Remap the native breathing amplitude without changing its phase or
    // timing. OFF is the exact v0.1.25 constant-brightness baseline.
    // Original preserves the native uniform; event effects remain enabled.
    const auto mode=configuredBreathing.load(std::memory_order_relaxed);
    if(mode!=BreathingOriginal){
        const float floor=mode==BreathingSoft?0.75f:(mode==BreathingReduced?0.50f:1.0f);
        const float level=floor+(1.0f-floor)*std::clamp(breath,0.0f,1.0f);
        color[0]=level;color[1]=0.988f*level;color[2]=0.776f*level;
    }
    if(pad.frozen||(!previewRune&&!sensor))return color;
    if(previewRune){
        // Same original DRC colour uniform; no additional GPU operation.
        constexpr float palette[runeProbeEvents][3]={
            {0.10f,0.38f,1.0f}, {1.0f,0.12f,0.68f}, {1.0f,0.82f,0.10f},
            {0.30f,0.88f,1.0f}, {0.10f,0.38f,1.0f}};
        if(explosion){
            // Instant full-strength impact, short hold, then a longer
            // smooth return to the map. Same envelope for both bombs.
            const unsigned ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-burst)));
            const float t=ms<=bombBurstHoldMs?0.0f:
                float(ms-bombBurstHoldMs)/float(bombBurstMs-bombBurstHoldMs);
            const float decay=1.0f-t*t*(3.0f-2.0f*t);
            for(unsigned i=0;i<3;++i)color[i]+=decay*(palette[rune-1][i]-color[i]);
        }else{
            const unsigned ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-runeTick)));
            const unsigned period=bombHeld?720u:600u;
            const float t=repeated?float(ms%period)/float(period):float(ms)/480.0f;
            const float envelope=1.0f-std::fabs(2.0f*t-1.0f);
            const float mix=envelope*envelope*(3.0f-2.0f*envelope);
            for(unsigned i=0;i<3;++i)color[i]+=mix*(palette[rune-1][i]-color[i]);
        }
        return color;
    }
    const float strength=float(sensorLiveLevel.load())/255.0f;
    const float phase=float(sensorPulsePhase.load())/65536.0f;
    const float triangle=1.0f-std::fabs(2.0f*phase-1.0f);
    const float pulse=triangle*triangle*(3.0f-2.0f*triangle);
    // Preserve the existing sensor pulse's bright-to-blue target envelope;
    // blend it over the selected idle baseline.
    const float bright[]={1.0f,0.988f,0.776f};
    const float blue[]={0.16f,0.34f,1.0f};
    for(unsigned i=0;i<3;++i){
        const float active=bright[i]+pulse*(blue[i]-bright[i]);
        color[i]+=strength*(active-color[i]);
    }
    return color;
}
// The known native MainScreen sensor pane is documented by the public
// Wii U GUI pane list. Search only during an explicitly armed diagnostic,
// then sample the verified live HUD receiver rather than doing per-frame scans.
static uintptr_t findSensorPane(uintptr_t pane,unsigned depth) {
    if(!dataPtr(pane)||depth>14||sensorSearchBudget>=4096)return 0;
    ++sensorSearchBudget;
    if(named(pane,"Pa_Sensor_00"))return pane;
    uint32_t n=0;if(!readWord(pane+0x10,n)||!n||n>128)return 0;
    auto child=readPtr(pane+0x14);
    for(unsigned i=0;i<n&&child&&sensorSearchBudget<4096;++i){
        if(readPtr(child+0x0c)!=pane)break;
        if(const auto found=findSensorPane(child,depth+1))return found;
        const auto next=readPtr(child);if(next==child)break;child=next;
    }
    return 0;
}
static void collectSensorPanes(uintptr_t pane,unsigned depth) {
    if(!dataPtr(pane)||depth>9||sensorPaneCount>=40)return;
    auto& p=sensorPanes[sensorPaneCount++];p={pane,readPtr(pane+0x0c),{}};
    copyPaneName(p.name,pane);
    uint32_t n=0;if(!readWord(pane+0x10,n)||!n||n>128)return;
    auto child=readPtr(pane+0x14);
    for(unsigned i=0;i<n&&child&&sensorPaneCount<40;++i){
        if(readPtr(child+0x0c)!=pane)break;
        collectSensorPanes(child,depth+1);
        const auto next=readPtr(child);if(next==child)break;child=next;
    }
}
// Trace-confirmed native selected-rune icon hierarchy. The texture is
// already bound by the game; only a small non-reproducing signature is saved.
struct RuneIconScope {
    bool active=false;
    explicit RuneIconScope(void* ptr){
        if(!runeActivationTick.load()||runeIconOwner.load()||!slateWanted.load()||
           retainedMenuButton.load()||preGameMirror.load()||loadingMirrorState.load())return;
        auto tick=runeActivationTick.load();const auto now=uint32_t(OSGetTime());
        if(!tick)return;
        if(now-tick>uint32_t(OSMillisecondsToTicks(650))){runeActivationTick.compare_exchange_strong(tick,0);return;}
        const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
        if(!tid||tid!=routeTvOwner.load())return;
        const auto p=reinterpret_cast<uintptr_t>(ptr);
        if(!named(p,"P_Icon_00"))return;
        const auto pic=readPtr(p+0xc),icon=readPtr(pic+0xc),all=readPtr(icon+0xc),main=readPtr(all+0xc);
        if(!named(pic,"N_PicLoad_00")||!named(icon,"Pa_IconNow_00")||!named(all,"N_All_00")||!named(main,"Pa_MainU_00"))return;
        runeIconPane=p;runeIconOwner=tid;active=true;
    }
    ~RuneIconScope(){if(active){runeIconOwner=0;runeIconPane=0;}}
};
static void captureRuneIconTexture(const GX2Texture* t,unsigned unit){
    const auto owner=runeIconOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||unit||!t)return;
    const auto& x=t->surface;const auto image=reinterpret_cast<uintptr_t>(x.image);
    // Match the exact four distinct v188 hardware-confirmed rune textures.
    if(!dataPtr(image)||x.imageSize!=36864||x.width!=96||x.height!=96||unsigned(x.format)!=1050||
       runeActivationImage.load()==image)return;
    runeActivationImage=image;
    uint32_t hash=2166136261u;
    for(unsigned i=0;i<32;++i){
        uint32_t word=0;const auto off=((x.imageSize/4-1)*i/31)*4;
        if(!readWord(image+off,word))return;
        hash=(hash^word)*16777619u;
    }
    unsigned kind=0;
    switch(hash){
        case 0xFA7216F5u:kind=1;break; // round remote bomb
        case 0x98332BAEu:kind=2;break; // magnesis
        case 0x24F3E448u:kind=3;break; // stasis
        case 0xC9FA8396u:kind=4;break; // cryonis
        case 0x00DC0401u:kind=5;break; // square remote bomb, v190 trace and user confirmed
    }
    if(kind){
        const auto now=uint32_t(OSGetTime());
        const auto priorKind=runeLiveKind.load(),burst=bombBurstTick.load();
        runeLiveKind=kind;runeLiveTick=now;runeSelectionTrusted=true;runeActivationTick=0;runeAimTick=0;runeAimPane=0;
        if(isBombRune(kind)){
            auto& state=bombState(kind);
            const auto phase=state.load();
            // The instant input burst may already have run before the icon
            // draw. Do not rearm it as a newly held bomb.
            if(priorKind==kind&&burst&&now-burst<uint32_t(OSMillisecondsToTicks(bombBurstMs))){}
            else if(phase==2){state=0;bombBurstTick=now;}
            else if(phase==0){state=1;bombBurstTick=0;}
            else {bombBurstTick=0;}
        }else bombBurstTick=0;
    }
    const auto event=runeProbeEvent.load();
    if(travelTraceState.load()!=1||!event||event>runeProbeEvents||runeProbeGate.test_and_set())return;
    struct Unlock{~Unlock(){runeProbeGate.clear();}} unlock;
    if(event!=runeProbeEvent.load())return;
    auto& n=runeIconCount[event-1];if(n<4)runeIconIdentities[event-1][n++]={runeIconPane.load(),image,x.width,x.height,unsigned(x.format),x.imageSize,hash};
}
static void observeRuneAim(void* panePtr){
    const auto rune=runeLiveKind.load(std::memory_order_relaxed),start=runeLiveTick.load(std::memory_order_relaxed);
    if(rune<2||rune>4||!start||retainedMenuButton.load()||cameraMirrorReceiver.load()||
       preGameMirror.load()||loadingMirrorState.load())return;
    const auto p=reinterpret_cast<uintptr_t>(panePtr),cached=runeAimPane.load(std::memory_order_relaxed);
    if(cached&&cached!=p)return;
    const auto tid=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
    if(!tid||tid!=routeTvOwner.load(std::memory_order_relaxed))return;
    const auto now=uint32_t(OSGetTime());
    if(!cached){
        if(now-start>uint32_t(OSMillisecondsToTicks(650))){runeAimPane=~uintptr_t(0);return;}
        if(!named(p,"N_Aim_00"))return;
        const auto in=readPtr(p+0xc),sun=readPtr(in+0xc),item=readPtr(sun+0xc);
        if(!named(in,"N_InOut_00")||!named(sun,"N_SunLight_00")||!named(item,"Pa_ItemPointer_00"))return;
        runeAimPane=p;
    }
    if(visiblePane(p))runeAimTick=now;
}
static void captureRuneProbe(void* panePtr,void* infoPtr){
    if(travelTraceState.load(std::memory_order_relaxed)!=1)return;
    const auto event=runeProbeEvent.load(std::memory_order_relaxed),tick=runeProbeTick.load(std::memory_order_relaxed);
    if(!event||event>runeProbeEvents||!tick)return;
    const auto owner=routeTvOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto now=uint32_t(OSGetTime());
    const auto ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-tick)));
    const unsigned stage=ms<90?0u:(ms>=180&&ms<270?1u:(ms>=500&&ms<600?2u:3u));
    if(stage>=runeProbeStages||runeProbeGate.test_and_set())return;
    struct Unlock{~Unlock(){runeProbeGate.clear();}} unlock;
    if(event!=runeProbeEvent.load()||tick!=runeProbeTick.load())return;
    auto& frame=runeProbeFrames[event-1][stage];
    if(frame.count>=runeProbePanes)return;
    const auto p=reinterpret_cast<uintptr_t>(panePtr);
    if(!dataPtr(p))return;
    for(unsigned i=0;i<frame.count;++i)if(frame.panes[i].pane==p)return;
    RuneProbePane row{};row.pane=p;row.parent=readPtr(p+0xc);row.info=reinterpret_cast<uintptr_t>(infoPtr);
    if(!readWord(p+0x44,row.attrs)||!visiblePane(p))return;
    copyPaneName(row.name,p);if(!row.name[0])return;
    if(row.parent)copyPaneName(row.parentName,row.parent);
    readWord(p,row.vt);
    if(!frame.count){frame.ms=ms;frame.camera=inventorySlot(inspectUI(),4);}
    frame.panes[frame.count++]=row;
}
static void resetRuneProbe(){
    if(runeProbeGate.test_and_set())return;
    runeProbeEvent=0;runeProbeTick=0;
    for(auto& n:runeIconCount)n=0;
    for(auto& event:runeProbeFrames)for(auto& frame:event){frame.count=0;frame.ms=0;frame.camera=0;}
    runeProbeGate.clear();
}
static void armRunePreview(uint32_t now){
    if(travelTraceState.load()!=1||!slateWanted.load()||!liveRoute||state!=recording||
       retainedMenuButton.load()||preGameMirror.load()||loadingMirrorState.load()||promptState.load()||
       directRequestEpoch.load()||runeProbeGate.test_and_set())return;
    const auto old=runeProbeEvent.load(),tick=runeProbeTick.load();
    if(old<runeProbeEvents&&(!tick||now-tick>=uint32_t(OSMillisecondsToTicks(650)))){
        runeProbeTick=now;runeProbeEvent=old+1;
    }
    runeProbeGate.clear();
}
static void captureSensorHUD(void* panePtr,void* infoPtr) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1)return;
    const auto owner=routeTvOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread()))return;
    const auto p=reinterpret_cast<uintptr_t>(panePtr),info=reinterpret_cast<uintptr_t>(infoPtr);
    if(sensorProbeGate.test_and_set())return;
    struct Unlock {~Unlock(){sensorProbeGate.clear();}} unlock;
    if(sensorFrameCount>=80)return;
    if(!sensorRoot){
        if(++sensorSearchCalls>20000||!dataPtr(p))return;
        if(named(p,"Pa_Sensor_00")){
            sensorRoot=p;sensorHudRoot=p;sensorHudInfo=info;
        } else if(sensorRootsCount<32&&sensorSearchBudget<4096&&named(p,"RootPane")&&!readPtr(p+0x0c)){
            for(unsigned j=0;j<sensorRootsCount;++j)if(sensorRootsSeen[j]==p)return;
            sensorRootsSeen[sensorRootsCount++]=p;
            if(const auto found=findSensorPane(p,0)){
                sensorRoot=found;sensorHudRoot=p;sensorHudInfo=info;
            }
        }
        if(!sensorRoot)return;
        collectSensorPanes(sensorRoot,0);
    }
    if(p!=sensorHudRoot||info!=sensorHudInfo||!named(sensorRoot,"Pa_Sensor_00"))return;
    const auto now=uint32_t(OSGetTime());
    if(sensorLastTick&&now-sensorLastTick<uint32_t(OSMillisecondsToTicks(125)))return;
    sensorLastTick=now;
    auto& r=sensorFrames[sensorFrameCount++];r={};
    r.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));
    const unsigned offsets[]={0x44,0x1c,0x20,0x30,0x34,0x38};
    for(unsigned i=0;i<sensorPaneCount;++i){
        const auto& v=sensorPanes[i];
        if(readPtr(v.pane+0x0c)!=v.parent||!named(v.pane,v.name))continue;
        for(unsigned j=0;j<6;++j)readWord(v.pane+offsets[j],r.state[i][j]);
    }
}
static void captureSlateColor(bool pixel,unsigned offset,unsigned count,const void* data) {
    if(travelTraceState.load(std::memory_order_relaxed)!=1||!count||!data)return;
    const auto owner=swapOwner.load(std::memory_order_relaxed);
    if(!owner||owner!=reinterpret_cast<uintptr_t>(OSGetCurrentThread())||pad.frozen)return;
    if(sensorProbeGate.test_and_set())return;
    struct Unlock {~Unlock(){sensorProbeGate.clear();}} unlock;
    if(sensorUniformCount>=128)return;
    const auto now=uint32_t(OSGetTime()),pass=routePasses.load();
    if(sensorColorPass!=pass){
        if(sensorColorTick&&now-sensorColorTick<uint32_t(OSMillisecondsToTicks(350)))return;
        sensorColorTick=now;sensorColorPass=pass;
    }
    auto& r=sensorUniforms[sensorUniformCount];r={};
    r.ms=uint32_t(OSTicksToMilliseconds(uint32_t(now-travelTraceStart)));r.pass=pass;
    r.pixel=pixel;r.offset=offset;r.requested=count;
    uint32_t attrs=0;readWord(routeBgPane.load()+0x44,attrs);r.alpha=(attrs>>8)&255;
    const unsigned n=count<24?count:24;
    for(unsigned i=0;i<n;++i){
        if(!readWord(reinterpret_cast<uintptr_t>(data)+4*i,r.values[i]))break;
        ++r.count;
    }
    if(r.count)++sensorUniformCount;
}
static void resetSensorProbe(){
    if(sensorProbeGate.test_and_set())return;
    sensorRoot=sensorHudRoot=sensorHudInfo=0;sensorRootsCount=sensorSearchBudget=sensorSearchCalls=0;
    sensorPaneCount=sensorFrameCount=sensorUniformCount=sensorColorPass=0;sensorLastTick=sensorColorTick=0;
    sensorProbeGate.clear();
}
static void drainStockActionA(VPADStatus* buffers,unsigned numSamples) {
    if(!stockActionDrain.load())return;
    bool stillHeld=false;
    for(unsigned i=0;i<numSamples;++i) {
        auto& b=buffers[i];
        if((b.hold|b.trigger)&VPAD_BUTTON_A)stillHeld=true;
        b.hold&=~VPAD_BUTTON_A;b.trigger&=~VPAD_BUTTON_A;b.release&=~VPAD_BUTTON_A;
    }
    if(!stillHeld)stockActionDrain=false;
}
static void forwardStockActionA(VPADStatus* buffers,unsigned numSamples,bool requestA,bool releaseA,bool requestMinus,
                                bool& sentA,bool& sentReleaseA) {
    if(!numSamples||((buffers[0].hold|buffers[0].trigger)&VPAD_BUTTON_A))return;
    if(requestA&&!requestMinus) {
        buffers[0].hold|=VPAD_BUTTON_A;buffers[0].trigger|=VPAD_BUTTON_A;
        buffers[0].release&=~VPAD_BUTTON_A;stockActionRelease=true;sentA=true;
    } else if(releaseA){buffers[0].release|=VPAD_BUTTON_A;sentReleaseA=true;}
}
static void settleLiveStop() {
    if(state!=stopping||lock.test_and_set())return;
    bool busy=routeTvOwner.load()||routeDrcOwner.load()||traceOwner.load()||captureOwner.load()||swapOwner.load()||replayOwner.load();
    for(auto& slot:scopes)if(slot.owner.load())busy=true;
    if(!busy){liveRoute=false;state=idle;}
    lock.clear();
}
static void remove() {
    if(!patcherReady)return;
    unsigned n=0;
    PatchedFunctionHandle retry[40]{};
    while(hookCount) {
        auto h=handles[--hookCount];
        if(FunctionPatcher_RemoveFunctionPatch(h)!=FUNCTION_PATCHER_RESULT_SUCCESS)retry[n++]=h;
    }
    while(n)handles[hookCount++]=retry[--n];
    if(!hookCount){mapEditHookActive=false;mapEditHookTried=false;FunctionPatcher_DeInitLibrary();patcherReady=false;layoutRegistered=false;layoutActive=false;paneRegistered=false;paneActive=false;metricsTried=false;metricsMask=0;diagTried=diagReady=targetTried=targetReady=geoHooksTried=false;geoHooksMask=0;controlDrawHookTried=false;sensorPixelHookTried=sensorPixelHookReady=false;proQueryTried=false;proQueryActive=false;}
}
static void activateSlate(bool manual) {
    if(state!=idle||!slateWanted.load())return;
            // Install the two proven marker hooks only on demand, never during Aroma boot.
            const bool markers=installTargetHook()&&installMarkerModelHook();
            markerCache={};markerFrameIndex=0;markerMoved=markerSkipped=markerGuard=markerTargetMiss=markerBinds=markerFaults=0;
            markerCorrected=markerLocal=markerReject=0;markerDone=false;markerTrial=false;
            navigationCache={};navigationMoveFault=false;
            touchZoomEnabled=true;touchMapTick=0;gameplaySourceTick=0;frozenMapTick=0;frozenScanTick=0;interiorMenuTick=0;retainedMenuButton=0;controlsDrawn=0;clearIconTouch();
            visualControls=installMarkerModelHook()&&installControlDrawHook();
            installSensorPixelHook();
            begin(textureRouteMode);
            if(state==recording) {
                markerTrial=markers;
                if(markers)installDirectHook();
                installProQueryHook();
                // Keep native fast travel exactly on the hardware-proven route.
                const bool scanReady=installDiagnostics();
                loadingMirrorReady=scanReady&&installTravelSceneHook();
                menuMirrorReady=scanReady;
                menuFrameTick=0;if(!preGameMirror.load())menuCopyTick=0;
                if(loadingMirrorReady)installLoadingFinalizerHook();
                // Default to the fixed 854x480 native target at every zoom level.
                const bool hdDefault=markers&&installResolutionHooks()&&(resolutionHooks&0xFu)==0xFu;
                if(hdDefault){hdCachePrevious=0;hdRequested=true;}
                activationNotice=true;
            } else if(manual)debugNote("Sheikah Slate U: not ready - retry in gameplay",3.0f);
 }
static void deactivateSlate() {
    stopCameraMirror();resetRuneEffect();
    if(state!=recording||!liveRoute)return;
    sensorLiveLevel=0;sensorLiveTick=0;
            // Restore auto only if we still own a native level, before
            // shutting off the live route. The flag itself is non-save.
            if(zoomManager&&!nativeZoomCommand(0,true))
                debugNote("Native scale could not be restored; game owns it or flag unavailable",3.0f);
            stopLoadingMirror();loadingMirrorReady=false;menuMirrorReady=false;menuFrameTick=0;menuCopyTick=0;clearInventoryMirror();
            touchZoomEnabled=false;touchMapTick=0;gameplaySourceTick=0;frozenMapTick=0;frozenScanTick=0;interiorMenuTick=0;retainedMenuButton=0;visualControls=false;clearIconTouch();
            hdRequested=false;hdReadySource=0;hdFrameValid=false;markerTrial=false;previewMode=0;state=stopping;
            activationNotice=false;preGameMirror=false;placeholderTick=0;
 }
static void serviceDefaultSlate() {
    if(configMenuOpen.load())return;
    if(!slateWanted.load()){
        preGameMirror=false;preGameHoldTick=0;placeholderTick=0;
        if(state==recording&&liveRoute)deactivateSlate();
        return;
    }
    const auto now=uint32_t(OSGetTime()),map=touchMapTick.load();
    if(activationNotice.load()&&map&&now-map<=uint32_t(OSMillisecondsToTicks(150))){
        if(activationNotice.exchange(false)&&!launchNoticeShown.exchange(true))showLaunchNotice("Sheikah Slate U : active",3.0f);
        preGameMirror=false;preGameHoldTick=0;
    }
    if(state!=idle)return;
    const auto last=autoCheckTick.load();
    if(last&&now-last<uint32_t(OSMillisecondsToTicks(500)))return;
    autoCheckTick=now;
    if(!autoProbeCaller.load()){
        collectModules();
        uint32_t sw=0,cr=0;
        verified=readWord(translateText(switchSite),sw)&&readWord(translateText(creationSite),cr)&&sw==switchExpected&&cr==creationExpected;
        if(!verified)return;
        selectDataRoots();
        const auto caller=translateText(0x03C5815Cu);
        if(!caller)return;
        autoProbeCaller=caller+4;
    }
    if(!preGameMirror.load()){
        menuMirrorReady=installScanHook();
        preGameMirror=menuMirrorReady.load();
        preGameHoldTick=0;
    }
    const auto ui=inspectUI();
    if(ui.proGameplay&&ui.map.nameOK&&ui.icon.nameOK){activateSlate(false);return;}
    const auto seen=autoMapTick.load();
    const bool normal=ui.modeOK&&ui.rawMapMode==0&&ui.icon.nameOK&&ui.map.nameOK&&visiblePane(ui.map.ptr);
    if(normal&&seen&&now-seen<=uint32_t(OSMillisecondsToTicks(1000))){
        autoVisibleScreen=0;autoVisibleTick=0;activateSlate(false);return;
    }
    // In Pro cold start the named map is already in gameplay layout before
    // the TV texture bind that previously served as the activation signal.
    // Require the exact v160 observed visible parent chain, not just a
    // screen object that may have been allocated during title loading.
    bool visibleGame=false;
    if(normal&&visiblePane(ui.icon.ptr)){
        const auto capture=readPtr(ui.map.ptr+0x0c);
        const auto cut=readPtr(capture+0x0c);
        const auto inout=readPtr(cut+0x0c);
        const auto root=readPtr(inout+0x0c);
        const auto iconCut=readPtr(ui.icon.ptr+0x0c);
        visibleGame=named(capture,"N_Capture_00")&&named(cut,"N_Cut_00")&&
            named(inout,"N_InOut_00")&&named(root,"RootPane")&&named(iconCut,"N_Cut_01")&&
            readPtr(iconCut+0x0c)==inout&&visiblePane(capture)&&visiblePane(cut)&&
            visiblePane(inout)&&visiblePane(root)&&visiblePane(iconCut);
    }
    if(!visibleGame){autoVisibleScreen=0;autoVisibleTick=0;return;}
    if(autoVisibleScreen!=ui.screen||!autoVisibleTick){autoVisibleScreen=ui.screen;autoVisibleTick=now;return;}
    if(now-autoVisibleTick>=uint32_t(OSMillisecondsToTicks(500))){
        autoVisibleTick=now;++autoVisibleStarts;activateSlate(false);
    }
}
// Reacquire input only with fresh evidence of the actual interactive surface.
// A generic TV mirror or retained outdoor frame is not evidence of a menu.
static bool freshSlateInputSurface(uint32_t now) {
    if(!slateWanted.load()||!liveRoute||state!=recording||preGameMirror.load()||loadingMirrorState.load())return false;
    const auto map=touchMapTick.load();
    if(map&&now-map<=uint32_t(OSMillisecondsToTicks(150)))return true;
    const auto copy=menuCopyTick.load(),kind=menuTouchKind.load();
    if(!copy||now-copy>uint32_t(OSMillisecondsToTicks(150))||!kind)return false;
    if(kind==1&&fullMapTouchOwned()){
        const auto ui=inspectUI();
        return ui.modeOK&&ui.mapMode==1&&!ui.proGameplay&&ui.map.nameOK&&ui.icon.nameOK&&visiblePane(ui.map.ptr);
    }
    if(kind==2&&retainedMenuButton.load()==VPAD_BUTTON_PLUS&&inventoryReceiver.load()){
        const auto ui=inspectUI();
        const auto receiver=inventoryReceiver.load();
        return ui.manager&&ui.manager==inventoryRegistry.load()&&
            receiver==inventorySlot(ui,0x2e)&&currentInventoryDraw(now);
    }
    return false;
}
// The game must see original VPAD samples after Aroma returns to a non-Slate
// screen. Drop only plugin-owned input tickets, not native menu/travel state.
static bool resumeStockInputIfNeeded(const VPADStatus* buffers) {
    if(!configInputResume.load()&&!stockInputUntilSlate.load())return false;
    if(!slateWanted.load()){configInputResume=false;stockInputUntilSlate=false;return false;}
    const auto now=uint32_t(OSGetTime());
    if(configInputResume.exchange(false)){
        if(!touchGate.test_and_set()){
            touchDown=buffers[0].tpNormal.touched;touchDrain=false;touchGate.clear();
        }
        latched=0;stockActionDrain=false;stockMapRelease=false;stockActionRelease=false;travelChordDrain=0;
        menuAimActive=false;menuAimDrive=0;inventoryNavActive=false;inventoryNavCollect=false;inventoryNavRelease=0;
        // Preserve a genuine interactive map/menu, including a native travel
        // prompt. Otherwise release stale ownership from the previous screen.
        if(!freshSlateInputSurface(now)){
            stockInputUntilSlate=true;
            clearIconTouch();touchCancelRelease=false;busyCancelPhase=0;directMessage=0;
            promptState=0;promptFadeTick=0;promptCancelTick=0;promptEpoch=0;
            retainedMenuButton=0;fullMapCancelOwner=false;menuTouchKind=0;clearInventoryMirror();
            return true;
        }
        stockInputUntilSlate=false;
    }
    if(stockInputUntilSlate.load()){
        if(!freshSlateInputSurface(now))return true;
        stockInputUntilSlate=false;
        // Do not treat a contact held through the native screen as a new
        // Slate selection when the actual live source returns.
        if(!touchGate.test_and_set()){
            touchDown=buffers[0].tpNormal.touched;touchDrain=false;touchGate.clear();
        }
    }
    return false;
}
static void slateSettingChanged(ConfigItemBoolean*,bool value){pendingSlate=value;}
static void slateProSettingChanged(ConfigItemBoolean*,bool value){pendingSlatePro=value;}
static void stampProbeSettingChanged(ConfigItemBoolean*,bool value){pendingStampProbe=value;}
static void mapEditProbeSettingChanged(ConfigItemBoolean*,bool value){pendingMapEditProbe=value;}
static constexpr WUPSConfigItemMultipleValues::ValuePair breathingOptions[]={
    {BreathingOff,"OFF (100%)"},{BreathingSoft,"Soft (75-100%)"},
    {BreathingReduced,"Reduced (50-100%)"},{BreathingOriginal,"Original"}};
static void slateBreathingChanged(ConfigItemMultipleValues*,uint32_t value){
    if(value<=BreathingOriginal)pendingBreathing=value;
}
static WUPSConfigAPICallbackStatus slateConfigOpen(WUPSConfigCategoryHandle handle){
    configMenuOpen=true;pendingSlate=configuredSlate.load();pendingSlatePro=configuredSlatePro.load();
    saveTerrainReport();
    pendingBreathing=configuredBreathing.load();pendingStampProbe=false;pendingMapEditProbe=false;
    WUPSConfigCategory root(handle);
    try {
        root.add(WUPSConfigItemBoolean::Create(std::optional<const std::string>("enabled"),"Enable Sheikah Slate U",false,pendingSlate,slateSettingChanged));
        root.add(WUPSConfigItemBoolean::Create(std::optional<const std::string>("slate_pro_hud"),"Slate Pro HUD (game HUD:PRO)",false,pendingSlatePro,slateProSettingChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue(
            std::optional<const std::string>("gamepad_breathing"),"GamePad Breathing",
            BreathingOff,pendingBreathing,
            std::span<const WUPSConfigItemMultipleValues::ValuePair>(breathingOptions),slateBreathingChanged));
        {
            const unsigned phase=terrainPathPhase.load(std::memory_order_acquire);
            char row[100]{};
            root.add(WUPSConfigItemStub::Create(std::string(phase==3?"Tile selector: scan complete":phase==2?"Tile selector: scanning code":phase==1?"Tile selector: scanning strings":"Tile selector: zoom once to start")));
            const auto report=terrainReportStatus.load();
            snprintf(row,sizeof row,"Terrain log: %s / levels %X",report==1?"SAVED":report==2?"SD write failed": "waiting",terrainReadyMask());
            if(report==2){root.add(WUPSConfigItemStub::Create(std::string(row)));
                snprintf(row,sizeof row,"SD method %u / error %d",terrainReportMethod.load(),terrainReportError.load());}
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            snprintf(row,sizeof row,"Tile quality: hook %u / upgrades %u %u %u",terrainQualityHook.load(),terrainQualityUpgrades[0].load(),terrainQualityUpgrades[1].load(),terrainQualityUpgrades[2].load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            if(phase==3){
                snprintf(row,sizeof row,"Path strings %u / format %u; refs %u / %u",terrainPathCounts[0],terrainPathCounts[1],terrainRefTotals[0],terrainRefTotals[1]);
                root.add(WUPSConfigItemStub::Create(std::string(row)));
                for(unsigned k=0;k<2;++k)for(unsigned i=0;i<terrainRefCounts[k]&&i<2;++i){
                    const auto& r=terrainPathRefs[k][i];
                    snprintf(row,sizeof row,"%c %08X entry %08X",k?'F':'P',r.pc,r.entry);
                    root.add(WUPSConfigItemStub::Create(std::string(row)));
                    snprintf(row,sizeof row,"Code %08X %08X %08X %08X",r.words[0],r.words[1],r.words[2],r.words[3]);
                    root.add(WUPSConfigItemStub::Create(std::string(row)));
                    snprintf(row,sizeof row,"Next %08X %08X %08X %08X",r.words[4],r.words[5],r.words[6],r.words[7]);
                    root.add(WUPSConfigItemStub::Create(std::string(row)));
                }
            }
        }
        root.add(WUPSConfigItemStub::Create(std::string("Terrain detail: zoom 0 (far) to 3 (near)")));
        for(unsigned z=0;z<4;++z){
            char row[100]{};
            if(!terrainDetailReady[z].load(std::memory_order_acquire)){
                snprintf(row,sizeof row,"Zoom %u: not sampled",z);
                root.add(WUPSConfigItemStub::Create(std::string(row)));continue;
            }
            const auto& f=terrainDetailLevels[z];
            snprintf(row,sizeof row,"Zoom %u: terrain %u / target %u",z,f.terrainCalls,f.targetCalls);
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            const auto* rows=f.terrainCount?f.terrain:f.target;
            const unsigned count=f.terrainCount?f.terrainCount:f.targetCount;
            for(unsigned i=0;i<count;++i){const auto& r=rows[i];
                snprintf(row,sizeof row,"%c %ux%u M%u V%u+%u F%X @%08X x%u",
                    f.terrainCount?'T':'B',r.w,r.h,r.mips,r.first,r.views,r.format,r.caller,r.calls);
                root.add(WUPSConfigItemStub::Create(std::string(row)));
            }
        }
        root.add(WUPSConfigItemBoolean::Create(std::optional<const std::string>("arm_stamp_probe"),
            "Arm stamp test (temporary)",false,pendingStampProbe,stampProbeSettingChanged));
        root.add(WUPSConfigItemBoolean::Create(std::optional<const std::string>("arm_map_edit_probe"),
            "Arm map edit test (temporary)",false,pendingMapEditProbe,mapEditProbeSettingChanged));
        {
            char row[100]{};
            snprintf(row,sizeof row,"Live selector: P%u R%u ID%X Vis%u",liveSelectorPhase.load(),liveSelectorResult.load(),liveSelectorStateID.load(),liveSelectorVisible.load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            snprintf(row,sizeof row,"Selector layer: TV%u / Pad%u / guard%u",selectorOverlayTV.load(),selectorOverlayPad.load(),selectorOverlayGuard.load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            snprintf(row,sizeof row,"State %08X > %08X",liveSelectorBefore.load(),liveSelectorAfter.load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            snprintf(row,sizeof row,"Pin touch: cells %u / focus %u / result %u",pinTouchCells.load(),pinTouchFocus.load(),pinTouchResult.load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            snprintf(row,sizeof row,"Tap scale: S%u X%u Y%u E%u",tapScaleSource.load(),tapScaleX1000.load(),tapScaleY1000.load(),tapScaleResidual100.load());
            root.add(WUPSConfigItemStub::Create(std::string(row)));
        }
        const auto editPhase=mapEditProbePhase.load();
        root.add(WUPSConfigItemStub::Create(editPhase==4?"Map edit: complete":
            editPhase==3?"Map edit: sampling selector":editPhase==2?"Map edit: press A on map":
            editPhase==1?"Map edit: open full map":"Map edit: not armed"));
        if(editPhase==4&&!mapEditProbeGate.test_and_set()){
            struct Unlock{~Unlock(){mapEditProbeGate.clear();}} unlock;
            for(unsigned i=0;i<2;++i){
                const auto& m=mapEditProbe[i];char row[120]{};
                snprintf(row,sizeof row,"%s G%08X W%08X T%X C%X N%u",i?"After":"Before",
                    unsigned(m.gate),unsigned(m.wrapper),unsigned(m.type),unsigned(m.action),m.count);
                root.add(WUPSConfigItemStub::Create(std::string(row)));
            }
            char actionRow[120]{};
            snprintf(actionRow,sizeof actionRow,"State closed %08X open %08X",editNativeState[0],editNativeState[1]);
            root.add(WUPSConfigItemStub::Create(std::string(actionRow)));
            for(unsigned j=0;j<2;++j)for(unsigned k=0;k<12;k+=4){
                const auto* w=editStateObjectWords[j]+k;
                snprintf(actionRow,sizeof actionRow,"%s+%02X %08X %08X %08X %08X",j?"Open":"Closed",k*4,w[0],w[1],w[2],w[3]);
                root.add(WUPSConfigItemStub::Create(std::string(actionRow)));
            }
            snprintf(actionRow,sizeof actionRow,"Code matches %u / shown %u / words %u",editCodeTotal,editCodeCount,editCodeScanned);
            root.add(WUPSConfigItemStub::Create(std::string(actionRow)));
            for(unsigned j=0;j<editCodeCount;++j){
                const auto& c=editCodeCandidates[j];
                snprintf(actionRow,sizeof actionRow,"%s %08X (entry %08X)",c.kind==1?"Store":"State",c.pc,c.entry);
                root.add(WUPSConfigItemStub::Create(std::string(actionRow)));
                snprintf(actionRow,sizeof actionRow,"Code %08X %08X %08X %08X",c.words[0],c.words[1],c.words[2],c.words[3]);
                root.add(WUPSConfigItemStub::Create(std::string(actionRow)));
            }

        }
        const auto phase=stampProbePhase.load();
        const char* status=phase==StampWaitFull?"Stamp test: open full map":
            phase==StampWaitLive?"Stamp test: return to gameplay":
            phase==StampWaitOverlay?"Stamp test: sampling GamePad overlay":
            phase==StampComplete?"Stamp test: complete":"Stamp test: not armed";
        root.add(WUPSConfigItemStub::Create(status));
        if(phase==StampComplete){
            char summary[100]{};
            snprintf(summary,sizeof summary,"DRC overlay: %u calls / %u detailed / loose %u+%u @%08X",
                stampDrcResult.calls,stampDrcResult.detailCount,stampDrcResult.looseDraws,
                stampDrcResult.looseLists,stampDrcResult.looseCaller);
            root.add(WUPSConfigItemStub::Create(std::string(summary)));
            for(unsigned j=0;j<stampDrcResult.detailCount;++j){
                const auto& d=stampDrcResult.details[j];
                char title[90]{},state[100]{};
                snprintf(title,sizeof title,"D%u: %s / %s",j+1,d.leaf,d.parent);
                snprintf(state,sizeof state,"D%u: XY %.1f %.1f M%u A%u tex %ux%u D%u L%u",
                    j+1,double(d.x),double(d.y),d.modelSeen,d.alpha,d.texW,d.texH,d.draws,d.lists);
                root.add(WUPSConfigItemStub::Create(std::string(title)));
                root.add(WUPSConfigItemStub::Create(std::string(state)));
            }
        }
        // Put the useful class comparison first; compact one row per class.
        if(phase>=StampWaitLive){
            root.add(WUPSConfigItemStub::Create("Marker classes: group/picture calls F vs L"));
            const auto& full=stampProbeResults[0];
            const auto& live=stampProbeResults[1];
            for(unsigned i=0;i<full.censusCount;++i){
                const auto& a=full.census[i];unsigned lg=0,lp=0,lm=0;
                if(phase==StampComplete)for(unsigned j=0;j<live.censusCount;++j)
                    if(!strcmp(a.name,live.census[j].name)){lg=live.census[j].groups;lp=live.census[j].pictures;lm=live.census[j].moved;break;}
                char row[100]{};
                if(phase==StampComplete)snprintf(row,sizeof row,"%s F%u/%u L%u/%u M%u",a.name,a.groups,a.pictures,lg,lp,lm);
                else snprintf(row,sizeof row,"%s F%u/%u L pending",a.name,a.groups,a.pictures);
                root.add(WUPSConfigItemStub::Create(std::string(row)));
            }
            if(phase==StampComplete)for(unsigned j=0;j<live.censusCount;++j){
                const auto& b=live.census[j];bool found=false;
                for(unsigned i=0;i<full.censusCount;++i)if(!strcmp(full.census[i].name,b.name)){found=true;break;}
                if(!found){
                    char row[100]{};
                    snprintf(row,sizeof row,"%s F0/0 L%u/%u M%u",b.name,b.groups,b.pictures,b.moved);
                    root.add(WUPSConfigItemStub::Create(std::string(row)));
                }
            }
            if(full.censusOverflow||(phase==StampComplete&&live.censusOverflow))
                root.add(WUPSConfigItemStub::Create("Marker census limit reached"));
        }
        for(unsigned i=0;i<2;++i){
            if((i==0&&phase<StampWaitLive)||(i==1&&phase!=StampComplete))continue;
            const auto& r=stampProbeResults[i];
            char row[100]{},row2[100]{};
            snprintf(row,sizeof row,"%s: groups %u / leaves %u / visible %u%s",
                i?"Live":"Full",r.groups.load(),r.leaves.load(),r.visible.load(),
                r.limited.load()?" (limit)":"");
            snprintf(row2,sizeof row2,"%s: calls %u / moved %u / detailed %u",
                i?"Live":"Full",r.calls.load(),r.relocated.load(),r.detailCount);
            root.add(WUPSConfigItemStub::Create(std::string(row)));
            root.add(WUPSConfigItemStub::Create(std::string(row2)));
            for(unsigned j=0;j<r.detailCount&&j<stampDetailLimit;++j){
                const auto& d=r.details[j];
                char name[90]{},model[90]{},state[100]{},target[90]{};
                const char* mode=i?"L":"F";
                snprintf(name,sizeof name,"%s%u: %s / %s",mode,j+1,d.leaf,d.parent);
                snprintf(model,sizeof model,"%s%u: XY %.1f %.1f M%u / P %.4f %.4f (%u)",
                    mode,j+1,double(d.x),double(d.y),d.modelSeen,double(d.projX),double(d.projY),d.projectionSeen);
                snprintf(state,sizeof state,"%s%u: A%u / shader %.2f (%u) / tex %ux%u (%u)",
                    mode,j+1,d.alpha,double(d.pixelAlpha),d.pixelSeen,d.texW,d.texH,d.textureBinds);
                snprintf(target,sizeof target,"%s%u: draws %u lists %u / target %ux%u HD%u",
                    mode,j+1,d.draws,d.lists,d.drawW,d.drawH,d.hd);
                root.add(WUPSConfigItemStub::Create(std::string(name)));
                root.add(WUPSConfigItemStub::Create(std::string(model)));
                root.add(WUPSConfigItemStub::Create(std::string(state)));
                root.add(WUPSConfigItemStub::Create(std::string(target)));
            }
        }
    }catch(...){configMenuOpen=false;return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;}
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}
static void saveSlatePreferences() {
    if(!preferencesDirty.exchange(false))return;
    const auto enabledValue=configuredSlate.load()?1u:0u;
    const auto proValue=configuredSlatePro.load()?1u:0u;
    const bool enabledOK=WUPSStorageAPI_StoreU32(nullptr,"enabled",enabledValue)==WUPS_STORAGE_ERROR_SUCCESS;
    const bool proOK=WUPSStorageAPI_StoreU32(nullptr,"slate_pro_hud",proValue)==WUPS_STORAGE_ERROR_SUCCESS;
    const bool breathingOK=WUPSStorageAPI_StoreU32(nullptr,"gamepad_breathing",configuredBreathing.load())==WUPS_STORAGE_ERROR_SUCCESS;
    const bool saved=enabledOK&&proOK&&breathingOK&&WUPSStorageAPI_SaveStorage(false)==WUPS_STORAGE_ERROR_SUCCESS;
    if(!saved)preferencesDirty=true; // retry on a later close or orderly title exit, not in a busy loop
}
static int preferencesWriter(int,const char**) {
    for(;;){
        OSWaitEvent(&preferencesEvent);
        if(!preferencesStop.load())OSSleepTicks(OSMillisecondsToTicks(500));
        if(preferencesStop.load()){saveSlatePreferences();return 0;}
        // A reopened menu must close before touching persistent storage.
        if(!configMenuOpen.load())saveSlatePreferences();
    }
}
static void queueSlatePreferences() {
    if(!preferencesDirty.load())return;
    if(!preferencesWorkerRunning){
        preferencesStop=false;
        OSInitEvent(&preferencesEvent,FALSE,OS_EVENT_MODE_AUTO);
        preferencesWorkerRunning=OSCreateThread(&preferencesThread,preferencesWriter,0,nullptr,
            preferencesStack+sizeof preferencesStack,sizeof preferencesStack,25,OS_THREAD_ATTRIB_AFFINITY_ANY);
        if(preferencesWorkerRunning)OSResumeThread(&preferencesThread);
    }
    if(preferencesWorkerRunning)OSSignalEvent(&preferencesEvent);
}
static void finishSlatePreferences() {
    if(preferencesWorkerRunning){
        preferencesStop=true;OSSignalEvent(&preferencesEvent);
        OSJoinThread(&preferencesThread,nullptr);preferencesWorkerRunning=false;
    }else saveSlatePreferences();
}
static void slateConfigClose(){
    bool changed=false;
    if(pendingSlate!=configuredSlate.load()){
        configuredSlate=pendingSlate;slateWanted=pendingSlate;changed=true;
    }
    if(pendingSlatePro!=configuredSlatePro.load()){
        configuredSlatePro=pendingSlatePro;changed=true;
    }
    if(pendingBreathing!=configuredBreathing.load()){
        configuredBreathing=pendingBreathing;changed=true;
    }
    if(changed)preferencesDirty=true;
    if(enabled.load())configInputResume=true;
    if(pendingMapEditProbe&&!mapEditProbeGate.test_and_set()){
        mapEditProbe[0]={};mapEditProbe[1]={};mapEditProbeTick=0;
        mapEditActionCalls=mapEditActionCaller=mapEditActionGateBefore=mapEditActionGateAfter=0;
        mapEditActionSelf=mapEditActionWrapper=0;mapEditActionType=mapEditActionClass=0;mapEditActionWorldOK=false;
        mapEditOpenFlags=0;memset(mapEditOpenContext,0,sizeof mapEditOpenContext);
        for(auto& sample:editStateSamples)sample={};editStateStage=0;editSelectorChain={};
        editCodeCount=editCodeTotal=editCodeScanned=0;memset(editNativeState,0,sizeof editNativeState);memset(editStateObjectWords,0,sizeof editStateObjectWords);memset(editStateObjectMask,0,sizeof editStateObjectMask);
        mapEditProbeRegistry=mapEditProbeScreen=0;mapEditProbePhase=1;mapEditProbeGate.clear();
    }
    if(pendingStampProbe){
        const auto phase=stampProbePhase.load();
        if(phase==StampIdle||phase==StampComplete)stampProbePhase=StampWaitFull;
    }
    configMenuOpen=false;
    queueSlatePreferences();
}
static void finish() {
    finishSlatePreferences();
    stopLoadingMirror();loadingMirrorReady=false;menuMirrorReady=false;menuFrameTick=0;menuCopyTick=0;clearInventoryMirror();
    preGameMirror=false;activationNotice=false;placeholderTick=0;autoProbeCaller=0;
    pinTouchRoot=0;liveSelectorPhase=0;selectorOverlayArmed=false;selectorOverlaySeen=false;selectorOverlayReadyTick=0;mapEditProbePhase=0;travelTraceState=0;resolutionState=0;promptState=0;prepareEpoch=0;promptFadeTick=0;promptCancelTick=0;hdRequested=false;hdReadySource=0;hdFrameValid=false;
    enabled=false;previewMode=0;markerTrial=false;touchZoomEnabled=false;touchMapTick=0;gameplaySourceTick=0;frozenMapTick=0;frozenScanTick=0;interiorMenuTick=0;retainedMenuButton=0;visualControls=false;clearIconTouch();
    remove();
    if(!session)return;
    session=false;
    // Do not reclaim a table still owned by a native callback during title teardown.
    if(!featureOwner.load())releaseFeatureBuffer();
    if(!markerOwner.load())releaseGeoTrace();
    if(!markerOwner.load()&&!routeDrcOwner.load())for(auto& target:hdTargets){
        if(target.allocated)GX2RDestroySurfaceEx(&target.allocation,GX2R_RESOURCE_BIND_NONE);
        target={};
    }
    if(notifyReady)NotificationModule_DeInitLibrary();
    notifyReady=false;
}
}

INITIALIZE_PLUGIN() {
    uint32_t value=0;
    native::configuredSlate=WUPSStorageAPI_GetU32(nullptr,"enabled",&value)==WUPS_STORAGE_ERROR_SUCCESS&&value==1;
    value=0;
    native::configuredSlatePro=WUPSStorageAPI_GetU32(nullptr,"slate_pro_hud",&value)==WUPS_STORAGE_ERROR_SUCCESS&&value==1;
    value=0;
    native::configuredBreathing=WUPSStorageAPI_GetU32(nullptr,"gamepad_breathing",&value)==WUPS_STORAGE_ERROR_SUCCESS&&
        value<=native::BreathingOriginal?value:static_cast<uint32_t>(native::BreathingOff);
    WUPSConfigAPIOptionsV1 options={.name="Sheikah Slate U"};
    (void)WUPSConfigAPI_Init(options,native::slateConfigOpen,native::slateConfigClose);
}

ON_APPLICATION_START() {
    using namespace native;
    auto id=OSGetTitleID();
    if(id!=0x00050000101C9300ULL&&id!=0x00050000101C9400ULL&&id!=0x00050000101C9500ULL)return;
    if(session)return;
    session=true;
    slateWanted=configuredSlate.load();configMenuOpen=false;configInputResume=false;stockInputUntilSlate=false;preGameMirror=false;activationNotice=false;launchNoticeShown=false;
    proQueryHits=0;proQueryOverrides=0;autoVisibleScreen=0;autoVisibleTick=0;autoVisibleStarts=0;
    autoProbeCaller=0;autoMapTick=0;autoCheckTick=0;preGameHoldTick=0;placeholderTick=0;interiorScene=0;interiorNotice=0;
    verified=false;
    titleID=unsigned(id);
    notifyReady=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    if(!install()){debugNote("Native Map: hook setup failed");finish();return;}
    state=idle;message=0;latched=0;liveRoute=false;
    hdRequested=false;hdReadySource=0;hdFrameValid=false;hdCompletedTier=0;hdFrameTier=0;frozenNoticeShown=false;frozenNoticePending=false;hdMessage=0;hdCacheNotice=0;hdCachePrevious=0;
    resolutionState=0;resolutionMessage=0;resolutionDrain=0;resolutionHooks=0;resolutionHooksTried=false;
    markerTrial=false;markerDone=false;markerCache={};navigationCache={};navigationMoveFault=false;
    stampProbePhase=StampIdle;stampProbeStablePhase=StampIdle;geoMessage=0;zoomManager=0;zoomExpected=-1;nativeZoomRefreshTick=0;zoomGate.clear();
    terrainDetailLevel=-1;terrainDetailZoom=0;terrainDetailFrame={};
    for(auto& ready:terrainDetailReady)ready.store(false,std::memory_order_relaxed);
    terrainPathPhase=0;terrainPathGate.clear();terrainPathSection=terrainPathOffset=terrainPathLast=0;
    memset(terrainPathStrings,0,sizeof terrainPathStrings);memset(terrainPathCounts,0,sizeof terrainPathCounts);
    memset(terrainRefCounts,0,sizeof terrainRefCounts);memset(terrainRefTotals,0,sizeof terrainRefTotals);
    terrainFileIntent=-1;terrainFileHooks=0;terrainFileHooksTried=false;terrainFileGate.clear();
    terrainQualityHook=terrainQualityPromoted=0;terrainQualityTried=false;
    for(auto& calls:terrainQualityCalls)calls=0;
    for(auto& upgraded:terrainQualityUpgrades)upgraded=0;
    terrainFileCount=terrainFileOverflow=0;terrainReportStatus=0;terrainReportMethod=0;terrainReportError=0;
    cancelWorldOpenZoom();
    touchGate.clear();touchDown=false;touchDrain=false;touchZoomEnabled=false;touchMapTick=0;gameplaySourceTick=0;frozenMapTick=0;frozenScanTick=0;interiorMenuTick=0;retainedMenuButton=0;
    menuMirrorReady=false;menuFrameTick=0;menuCopyTick=0;clearInventoryMirror();inventoryMiss=0;inventoryType32=0;inventoryType33=0;
    loadingMirrorReady=false;loadingMirrorState=0;loadingArmTick=0;loadingMirrorTick=0;loadingActiveTick=0;loadingTvMapTick=0;loadingHandoffTick=0;loadingSawGap=false;loadingArms=0;loadingCopies=0;loadingReturns=0;loadingDepartures=0;loadingHandoffs=0;
    visualControls=false;controlsDrawn=0;
    clearIconTouch();iconTouchFlipY=false;iconPickListening=false;iconResultReady=false;iconResultLock.clear();iconResult={};
    actionProbeState=0;actionProbeMessage=0;actionProbeGate.clear();actionSampleCount=0;
    actionSelectionEpoch=1;actionTarget={};lastOpenMapTick=0;openMapGate.clear();stockMapRelease=false;
    stockActionState=0;stockActionDrain=false;stockActionRelease=false;stockActionTick=stockActionEpoch=0;
    sensorLiveHud=sensorLiveInfo=sensorLiveRoot=sensorLiveAlpha=sensorLiveMap=slateProHudRoot=0;slateProHudHidden=0;slateProMapHidden=0;slateProMapRootCache={};sensorLiveTriedCount=0;sensorLiveTick=0;sensorLiveLevel=0;fullMapCancelOwner=false;touchCancelEpoch=0;touchCancelTick=0;touchCancelRelease=false;reselectTouch=0;reselectTick=0;reselectEpoch=0;promptClosedTick=0;promptState=0;promptId=0;prepareEpoch=0;promptEpoch=0;promptCancelTick=0;promptFadeTick=0;promptDialog=0;promptRegistry=0;promptMapScreen=0;promptCursorScreen=0;promptDrawSkipped=0;promptCaptureSkipped=0;promptCursorSkipped=0;promptDrawAttempts=0;promptDrawCount=0;promptPaneAttempts=0;promptPaneCount=0;promptFocusAttempts=0;promptFocusCount=0;promptGate.clear();promptTicket={};
    busyCancelPhase=0;busyCancelEpoch=0;busyRecoveredEpoch=0;menuTouchKind=0;menuTouchCount=0;menuTouchXY=0;
    inventoryNavActive=false;inventoryNavCollect=false;inventoryNavOwner=0;inventoryNavRelease=0;inventoryNavGate.clear();inventoryNav={};menuSnapCollect=false;menuAimActive=false;menuAimDrive=0;menuAimDriveTick=0;menuAimGate.clear();menuAim={};menuTraceKind=0;menuMapSamples=0;menuTraceAttempts=0;menuTraceTick=0;menuTraceSerial=0;menuTraceDelay=0;menuFocusCount=0;menuFocusOwner=0;menuTraceCount[0]=menuTraceCount[1]=0;menuTraceGate.clear();
    pinTouchRoot=0;liveSelectorPhase=0;mapEditHookActive=false;mapEditHookTried=false;mapEditProbePhase=0;
    directHookActive=false;directHookTried=false;directRequestEpoch=directRequestTick=directMessage=0;directCallbackCount=directCallbackCaller=0;directTrace={};
    stockPanState=0;stockPanFrameTick=0;stockPanTarget={};stockPanReleased=false;
    stockPanPulseMs=stockPanPulseCount=stockPanMisses=stockPanNoMotion=stockPanLastPulseMs=0;
    stockPanNeutralTick=0;stockPanStickX=stockPanStickY=stockPanGain=0;
    stockSmoothPhase=0;stockSmoothStrength=0;
    panTraceState=0;panTraceMessage=0;panTraceGate.clear();panTraceCount=panTraceRun=0;
    travelTraceState=0;travelTraceMessage=0;travelTraceGate.clear();travelTraceCount=travelTraceDropped=0;
    equipTraceActive=0;equipPressCount=0;equipNativeCount=0;equipFocusCount=0;equipTraceSession=false;equipTraceGate.clear();
    equipDiagCode=0;equipRawTouchDown=false;for(auto& n:equipDiagCount)n=0;
    stopCameraMirror();cameraMirrorOpens=0;cameraMirrorCloses=0;cameraLastSlot=0;cameraSlotRejects=0;resetRuneEffect();runeLiveKind=0;
    travelChordDrain=0;travelSnapshotCount=0;for(auto& g:travelGuard)g={};
    equipActorTried=equipActorActive=equipFlagTried=equipFlagActive=false;equipActorGuard={};equipFlagGuard={};
    travelEventTried=travelSceneTried=travelEventActive=travelSceneActive=false;
    travelMgrTried=travelEntryTried=travelWarpTried=travelMgrActive=travelEntryActive=travelWarpActive=false;
    routeCount=routeDropped=0;++routeEpoch;for(unsigned i=0;i<2;++i){routeCalls[i]=routeKept[i]=routeEmpty[i]=0;routeTried[i]=routeActive[i]=false;routeGuard[i]={};}
    producerCount=producerDropped=producerCalls=selectionContextCount=0;producerLiveSelf=0;producerLiveThread=producerFinalValid=producerSuppressed=receiverLinkCount=receiverLinksDropped=receiverRegistryCount=0;receiverScreen=receiverMapManager=receiverRegistry=0;producerTried=producerActive=false;producerGuard={};
    layoutReason="not-attempted";layoutOriginalWord=0;layoutPatchResult=0;
    paneReason="not-attempted";paneOriginalWord=0;panePatchResult=0;
    if(slateWanted.load())launchNoticeShown=showLaunchNotice("Sheikah Slate U : active",3.0f);
    enabled=true;

}
ON_APPLICATION_REQUESTS_EXIT(){native::enabled=false;}
ON_APPLICATION_ENDS(){native::finish();}
DEINITIALIZE_PLUGIN(){native::finish();}

DECL_FUNCTION(void,GX2Invalidate,GX2InvalidateMode mode,void* buffer,uint32_t size) {
    void* actual=buffer;uint32_t bytes=size;
    if(native::enabled)native::hdNativeCache(mode,buffer,size,actual,bytes);
    real_GX2Invalidate(mode,actual,bytes);
}
DECL_FUNCTION(void,GX2SetColorBuffer,const GX2ColorBuffer* b,GX2RenderTarget slot) {
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1&&b&&unsigned(slot)==0&&
       native::hdStockSurface(b->surface)&&native::warpLink(reinterpret_cast<uintptr_t>(__builtin_return_address(0)))==0x03A7701Cu)++native::proHudTargets;
    if(native::enabled){native::resolutionColor(b,unsigned(slot),reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));native::target(b,slot);}
    const auto* actual=native::enabled?native::hdChooseColor(b,unsigned(slot),reinterpret_cast<uintptr_t>(__builtin_return_address(0))):b;
    real_GX2SetColorBuffer(actual,slot);
}
// Native formatter at v208 02EF8164 takes coordinates, a numeric tile family,
// and destination. The observed call body uses the third argument for the
// family suffix before requesting the terrain resource. Forward all other
// arguments/result exactly; never redirect a low-level FS request.
DECL_FUNCTION(uintptr_t,TerrainQualityName,uint32_t x,uint32_t y,int tier,void* destination){
    if(tier>=0&&tier<4)++native::terrainQualityCalls[tier];
    const int zoom=native::terrainFileIntent.load();
    // Only promote the primary tile family for the active outdoor zoom.
    // Unrelated background tiers and the already-maximal closest view are unchanged.
    if(zoom>=0&&zoom<3&&tier==3-zoom&&native::liveRoute.load()&&
       native::state==native::recording&&native::hdRequested.load()&&
       native::interiorScene.load()<2&&!native::preGameMirror.load()&&
       !native::loadingMirrorState.load()&&!native::configMenuOpen.load()){
        const auto tick=native::gameplaySourceTick.load(),now=uint32_t(OSGetTime());
        if(tick&&now-tick<=uint32_t(OSMillisecondsToTicks(200))){
            --tier;++native::terrainQualityPromoted;++native::terrainQualityUpgrades[zoom];
        }
    }
    return real_TerrainQualityName(x,y,tier,destination);
}
DECL_FUNCTION(FSStatus,FSOpenFile,FSClient* client,FSCmdBlock* block,const char* path,const char* mode,FSFileHandle* handle,FSErrorFlag errorMask){
    native::observeTerrainFile(path,1,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return real_FSOpenFile(client,block,path,mode,handle,errorMask);
}
DECL_FUNCTION(FSStatus,FSOpenFileAsync,FSClient* client,FSCmdBlock* block,const char* path,const char* mode,FSFileHandle* handle,FSErrorFlag errorMask,FSAsyncData* asyncData){
    native::observeTerrainFile(path,2,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return real_FSOpenFileAsync(client,block,path,mode,handle,errorMask,asyncData);
}
DECL_FUNCTION(FSStatus,FSOpenFileExAsync,FSClient* client,FSCmdBlock* block,const char* path,const char* mode,FSMode createMode,FSOpenFileFlags openFlag,uint32_t preallocSize,FSFileHandle* handle,FSErrorFlag errorMask,FSAsyncData* asyncData){
    native::observeTerrainFile(path,3,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return real_FSOpenFileExAsync(client,block,path,mode,createMode,openFlag,preallocSize,handle,errorMask,asyncData);
}
DECL_FUNCTION(void,GX2SetPixelTexture,const GX2Texture* t,uint32_t unit) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const GX2Texture* actual=t;
    if(native::enabled) {
        if(native::slateWanted.load(std::memory_order_relaxed)&&native::state==native::idle&&!unit&&t&&
           caller==native::autoProbeCaller.load(std::memory_order_relaxed)&&native::hdStockSurface(t->surface))
            native::autoMapTick=uint32_t(OSGetTime());
        if(native::travelTraceState.load(std::memory_order_relaxed)==1&&!unit&&t&&native::hdStockSurface(t->surface)&&
           native::warpLink(caller)==0x03C58160u)++native::proHudPictures;
        native::resolutionTexture(t,unit,caller);
        native::observeTerrainDetail(t,unit,caller,reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
        if(native::hdRequested.load(std::memory_order_relaxed)&&!unit&&t&&caller==native::captureTextureCaller)native::hdCompleteCache(*t);
        native::observeIconTexture(t,unit);
        native::captureRuneIconTexture(t,unit);
        actual=native::chooseBackgroundTexture(t,unit,caller);
        native::texture(actual,unit,caller);
        if(!unit&&actual==t&&t&&native::hdOwner()&&native::warpLink(caller)==0x03C58160u)
            if(const auto* sample=native::hdSampling(*t))actual=sample;
    }
    native::stampTextureState(actual,unit);
    real_GX2SetPixelTexture(actual,unit);
}
DECL_FUNCTION(void,GX2CopyColorBufferToScanBuffer,const GX2ColorBuffer* b,GX2ScanTarget dst) {
    auto action=native::loadingScanAction(b,dst);
    const bool menu=!action&&!native::loadingMirrorState.load(std::memory_order_relaxed);
    if(menu)action=native::menuScanAction(b,dst);
    else {
        native::stopCameraMirror();native::resetRuneEffect();
        native::frozenScanTick=0; // an explicit loading scan supersedes the retained map
        if(native::menuFrameTick.load(std::memory_order_relaxed)||native::menuCopyTick.load(std::memory_order_relaxed)){
            native::menuFrameTick=0;native::menuCopyTick=0;
        }
        if(native::inventoryIntentTick.load(std::memory_order_relaxed)||native::inventoryReceiver.load(std::memory_order_relaxed))native::clearInventoryMirror();
    }
    if(action==1)return;
    if(native::enabled)native::scan(b,dst,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2CopyColorBufferToScanBuffer(b,dst);
    if(action==2){
        real_GX2CopyColorBufferToScanBuffer(b,GX2_SCAN_TARGET_DRC);
        if(menu)native::menuCopyTick=uint32_t(OSGetTime());
        else {native::loadingMirrorTick=uint32_t(OSGetTime());++native::loadingCopies;}
    }
}
DECL_FUNCTION(uint32_t,NativeProMapQuery,void* self,uint32_t mode) {
    const auto result=real_NativeProMapQuery(self,mode);
    if(!native::proQueryActive.load(std::memory_order_relaxed)||!native::enabled||
       !native::liveRoute.load()||native::state!=native::recording||!native::slateWanted.load()||mode!=0)return result;
    if(reinterpret_cast<uintptr_t>(__builtin_return_address(0))!=native::translateText(native::proQueryCall+4u))return result;
    ++native::proQueryHits;
    const auto ui=native::inspectUI();
    if(!ui.proGameplay||!ui.map.nameOK||!ui.icon.nameOK||ui.mapManager!=reinterpret_cast<uintptr_t>(self))return result;
    if(!result)++native::proQueryOverrides;
    return 1u;
}
DECL_FUNCTION(void,NativeEquipActor,void* manager,int slot,const void* name,int value,const void* tag) {
    native::observeNativeEquip(1,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(__builtin_frame_address(0)),
        unsigned(reinterpret_cast<uintptr_t>(manager)),unsigned(slot),unsigned(reinterpret_cast<uintptr_t>(name)),unsigned(value),unsigned(reinterpret_cast<uintptr_t>(tag)));
    real_NativeEquipActor(manager,slot,name,value,tag);
}
DECL_FUNCTION(void,NativeEquipFlag,bool equipped,int index,bool debug) {
    native::observeNativeEquip(2,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(__builtin_frame_address(0)),
        unsigned(equipped),unsigned(index),unsigned(debug),0,0);
    real_NativeEquipFlag(equipped,index,debug);
}
DECL_FUNCTION(uint32_t,NativeTravelEvent,void* request) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        native::captureTravel(1,caller,reinterpret_cast<uintptr_t>(request));
    const auto result=real_NativeTravelEvent(request);
    if(native::enabled&&native::directRequestEpoch.load(std::memory_order_relaxed)&&native::warpLink(caller)==native::travelPollCaller) {
        const auto ui=native::inspectUI();
        if(ui.modeOK&&ui.mapMode==0&&ui.screen)native::serviceDirectTravel(ui.screen,caller);
    }
    return result;
}
DECL_FUNCTION(void,NativeTravelScene,void* map,void* dest,uint32_t flags,uint32_t mode) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        native::captureTravel(2,caller,reinterpret_cast<uintptr_t>(map),reinterpret_cast<uintptr_t>(dest),flags,mode);
    if(map&&dest){native::observeInteriorScene(reinterpret_cast<uintptr_t>(map),reinterpret_cast<uintptr_t>(dest));native::armLoadingMirror(caller,flags,mode);}
    real_NativeTravelScene(map,dest,flags,mode);
}
DECL_FUNCTION(uint32_t,NativeTravelMgr,void* mgr,void* request) {
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        native::captureTravel(4,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(mgr),reinterpret_cast<uintptr_t>(request),0,0,
            reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
    return real_NativeTravelMgr(mgr,request);
}
DECL_FUNCTION(void,NativeTravelEntry,void* entry,const char* event,const char* name,const char* suffix) {
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        native::captureTravel(5,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(entry),reinterpret_cast<uintptr_t>(event),
            unsigned(reinterpret_cast<uintptr_t>(name)),unsigned(reinterpret_cast<uintptr_t>(suffix)));
    real_NativeTravelEntry(entry,event,name,suffix);
}
DECL_FUNCTION(void,NativeTravelWarp,void* self,void* params) {
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        native::captureTravel(6,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(self),reinterpret_cast<uintptr_t>(params));
    real_NativeTravelWarp(self,params);
}
// Native receiver and return are forwarded unchanged. No new native
// travel call is synthesized. No observer work outside an armed capture.
DECL_FUNCTION(void,NativeRouteFinalize,uintptr_t self) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    native::RouteToken token{};
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        token=native::beginRouteCapture(0,caller,self,reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
    real_NativeRouteFinalize(self);
    native::armDepartureMirror(caller,self);
    if(token.valid)native::endRouteCapture(token,self,0);
}
DECL_FUNCTION(uint32_t,NativeRouteDispatch,uintptr_t self) {
    native::RouteToken token{};
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        token=native::beginRouteCapture(1,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),self,
            reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
    const auto result=real_NativeRouteDispatch(self);
    if(token.valid)native::endRouteCapture(token,self,result);
    return result;
}
// The verified caller ignores the return; preserve the native GPR value.
DECL_FUNCTION(uint32_t,NativeRouteProducer,uintptr_t self) {
    native::RouteToken token{};
    if(native::enabled&&native::travelTraceState.load(std::memory_order_relaxed)==1)
        token=native::beginProducerCapture(reinterpret_cast<uintptr_t>(__builtin_return_address(0)),self);
    const auto result=real_NativeRouteProducer(self);
    if(token.valid)native::endProducerCapture(token,self,result);
    return result;
}
// This exact AppMap update callback was on the successful native warp
// stack; keep the original callback and native return value untouched.
DECL_FUNCTION(uint32_t,NativeDirectMapUpdate,uintptr_t self) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const auto r=real_NativeDirectMapUpdate(self);
    if(native::directRequestEpoch.load(std::memory_order_relaxed))native::serviceDirectTravel(self,caller);
    return r;
}
DECL_FUNCTION(int32_t,VPADRead,VPADChan chan,VPADStatus* buffers,uint32_t count,VPADReadError* error) {
    auto result=real_VPADRead(chan,buffers,count,error);
    using namespace native;
    if(!enabled||chan!=VPAD_CHAN_0||result<=0||!buffers||(error&&*error!=VPAD_READ_SUCCESS))return result;
    message.exchange(0);
    if(configMenuOpen.load())return result;
    frozenNoticePending.exchange(false);interiorNotice.exchange(0);
    timeout();settleLiveStop();serviceDefaultSlate();
    if(resumeStockInputIfNeeded(buffers))return result;
    hdCacheNotice.exchange(0);hdMessage.exchange(0);
    resolutionMessage.exchange(0);geoMessage.exchange(0);actionProbeMessage.exchange(0);
    if(iconTouchRequest.load()&&uint32_t(OSGetTime())-iconTouchTick.load()>uint32_t(OSMillisecondsToTicks(250))) {
        const auto expired=iconTouchRequest.exchange(0);if(expired&&!(expired&0x40000000u))publishIconResult(3);
    }
    IconResult selection{};
    if(iconResultReady.load(std::memory_order_relaxed)&&!iconResultLock.test_and_set()) {
        selection=iconResult;iconResult={};iconResultReady=false;iconResultLock.clear();
    }
    if(selection.status&&selection.epoch==actionSelectionEpoch.load()) {
        if(selection.status==1) {
            // Publish the identity with the corresponding touch result, so
            // a busy action-target lock cannot turn a verified ID into "Shrine".
            ShrineIdentity exact{};exact.valid=selection.shrineValid;exact.id=selection.shrineId;exact.travelCandidate=selection.travelCandidate;
            showSelectionNotice(selection.name,(exact.valid||exact.travelCandidate)?&exact:nullptr,selection.nativeLabel);
            travelSelectionEpoch=exact.travelCandidate?selection.epoch:0;
            if(exact.travelCandidate&&directHookActive.load())prepareEpoch=selection.epoch;
            const auto phase=liveSelectorPhase.load();
            if(!exact.travelCandidate&&glowingPinName(selection.name)&&(phase==0||phase==5)&&
               !promptState.load()){
                liveSelectorPinRoute=true;
                liveSelectorResult=liveSelectorBefore=liveSelectorAfter=liveSelectorVisible=liveSelectorStateID=0;
                liveSelectorScreen=0;liveSelectorEpoch=selection.epoch;
                liveSelectorTick=uint32_t(OSGetTime());liveSelectorPhase=2;
            }
        }
        else {
            clearSelectionNotice();
            const auto selectorPhase=liveSelectorPhase.load();
            const bool cancelOnly=cancelTerrainEpoch.load()==selection.epoch;
            if(selection.status==2&&!cancelOnly&&(selectorPhase==0||selectorPhase==5)){
                liveSelectorPinRoute=false;
                liveSelectorResult=liveSelectorBefore=liveSelectorAfter=liveSelectorVisible=liveSelectorStateID=0;
                liveSelectorScreen=0;liveSelectorEpoch=selection.epoch;
                liveSelectorTick=uint32_t(OSGetTime());liveSelectorPhase=2;
            }
            if(selection.status==3)debugNote("Slate: marker selection unavailable; retry in gameplay",2.0f);
        }
    }
    if(markerDone.exchange(false)) {
        clearSelectionNotice();
        debugNote("Native markers stopped by safety guard; live compass remains.",5.0f);
    }
    bool requestMinus=false,requestA=false,sentA=false,sentReleaseA=false;
    const bool releaseMinus=stockMapRelease.exchange(false),releaseA=stockActionRelease.exchange(false);
    const uint32_t numSamples=count<uint32_t(result)?count:uint32_t(result);
    serviceStockActionTicket(buffers,numSamples);
    serviceLiveSelectorInput(buffers,numSamples,requestMinus,requestA);
    const auto &p=buffers[0];
    serviceMapEditProbe(p);
    serviceTerrainPathScan();
    const uint32_t held=p.hold|p.trigger;
    const bool tv=held&VPAD_BUTTON_TV;
    if(!tv&&(p.trigger&(VPAD_BUTTON_B|VPAD_BUTTON_PLUS|VPAD_BUTTON_MINUS))){
        stopCameraMirror();resetRuneEffect(true);
        if(p.trigger&(VPAD_BUTTON_PLUS|VPAD_BUTTON_MINUS))runeSelectionTrusted=false;
    }
    const auto selectedRune=runeLiveKind.load();
    if(!tv&&!retainedMenuButton.load()&&isBombRune(selectedRune)&&bombState(selectedRune).load()==1&&
       (p.trigger&(VPAD_BUTTON_R|VPAD_BUTTON_A))){
        bombState(selectedRune)=2;runeLiveTick=0;
    }
    if(!tv&&(p.trigger&VPAD_BUTTON_UP)){resetRuneEffect(true);runeSelectionTrusted=false;}
    if(!tv&&(p.trigger&VPAD_BUTTON_L)){
        const auto now=uint32_t(OSGetTime());armCameraMirror(now);armRunePreview(now);
        const auto map=touchMapTick.load();
        if(slateWanted.load()&&liveRoute&&state==recording&&!retainedMenuButton.load()&&!preGameMirror.load()&&
           !loadingMirrorState.load()&&!cameraMirrorReceiver.load()&&map&&now-map<=uint32_t(OSMillisecondsToTicks(180))){
            // The detonate edge is already known when the selected rune
            // has not changed since its verified spawn. No wait for a HUD texture draw.
            if(runeSelectionTrusted.load()&&isBombRune(selectedRune)&&bombState(selectedRune).load()==2){
                bombState(selectedRune)=0;bombBurstTick=now;runeLiveTick=now;
            }
            runeActivationImage=0;runeActivationTick=now;
        }
    }
    if(!tv&&(p.trigger&VPAD_BUTTON_PLUS))armInventoryMirror();
    if(!tv&&liveRoute&&state==recording) {
        const auto now=uint32_t(OSGetTime()),last=interiorMenuTick.load(),map=touchMapTick.load();
        if(retainedMenuButton.load()&&last&&now-last>uint32_t(OSMillisecondsToTicks(500))&&
           map&&now-map<=uint32_t(OSMillisecondsToTicks(150))&&
           !(retainedMenuButton.load()==VPAD_BUTTON_PLUS&&currentInventoryDraw(now))){
            retainedMenuButton=0;resetEquipAuto();clearInventoryMirror();
        }
        const auto menuEdge=p.trigger&(VPAD_BUTTON_MINUS|VPAD_BUTTON_PLUS);
        if(menuEdge){
            const auto previous=retainedMenuButton.load();
            cancelWorldOpenZoom();
            if(menuEdge==VPAD_BUTTON_MINUS&&previous==0&&map&&now-map<=uint32_t(OSMillisecondsToTicks(180)))
                armWorldOpenZoom(now);
            fullMapCancelOwner=false;menuAimActive=false;inventoryNavActive=false;inventoryNavCollect=false;
            retainedMenuButton=retainedMenuButton.load()==menuEdge?0u:menuEdge;interiorMenuTick=now;resetEquipAuto();
            if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS)clearInventoryMirror();
        } else if((p.trigger&VPAD_BUTTON_B)&&(retainedMenuButton.load()||fullMapCancelOwner.load())){
            cancelWorldOpenZoom();
            fullMapCancelOwner=fullMapTouchOwned();menuAimActive=false;inventoryNavActive=false;inventoryNavCollect=false;
            // B may close a native inventory action popup, not the inventory.
            if(retainedMenuButton.load()!=VPAD_BUTTON_PLUS||!currentInventoryDraw(now))retainedMenuButton=0;
            interiorMenuTick=now;resetEquipAuto();
        }
        // Only reset the post-B touch ticket after actual live gameplay
        // returns. It does not influence the TV/DRC mirror state.
        if(fullMapCancelOwner.load()&&map&&now-map<=uint32_t(OSMillisecondsToTicks(120))&&
           last&&now-last>uint32_t(OSMillisecondsToTicks(180))&&menuTouchKind.load()!=1)fullMapCancelOwner=false;
    }
    inventoryMiss.exchange(0);
    if(promptState.load(std::memory_order_relaxed)&&!tv&&(held&VPAD_BUTTON_B)&&!(held&VPAD_BUTTON_A))
        promptCancelTick=uint32_t(OSGetTime());
    servicePendingTravel(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    const unsigned dm=directMessage.exchange(0);
    if(dm==6||dm==17){
        if(!actionProbeGate.test_and_set()){
            const auto target=actionTarget;actionProbeGate.clear();
            if(target.epoch==actionSelectionEpoch.load()&&target.shrine.valid){
                auto exact=target.shrine;exact.travelCandidate=0;travelSelectionEpoch=0;
                showSelectionNotice(target.name,&exact,exact.nativeLabel);
            }else clearIconTouch();
        }else clearIconTouch();
    }
    else if(dm==16){} // bounded native cancel recovery; no debug notification
    else if(dm) {

        if(dm==10&&promptState.load()){
            if(!promptGate.test_and_set()){
                ShrineIdentity exact{};exact.valid=promptTicket.shrine;exact.id=promptTicket.id;exact.travelCandidate=1;
                char label[64]{};strncpy(label,promptTicket.label,sizeof label-1);promptGate.clear();
                showSelectionNotice("",&exact,label);
            }else directMessage=10;
        }else clearIconTouch();
    }
    if(directRequestEpoch.load()&&uint32_t(OSGetTime())-directRequestTick.load()>uint32_t(OSMillisecondsToTicks(700))) {
        const unsigned expired=directRequestEpoch.exchange(0);if(expired){
            if(!travelTraceGate.test_and_set()){if(travelTraceState.load()==1||travelTraceState.load()==0||travelTraceState.load()==4)directTrace.reason=14;travelTraceGate.clear();}
            debugNote("Slate: native update not reached; use TV+R",3.0f);clearIconTouch();
        }
    }
    const bool queuedDirect=directRequestEpoch.load()!=0||(!tv&&prepareEpoch.load()&&queueDirectTravel(buffers,numSamples));
    if(selectionNoticeActive&&!promptState.load()&&!tv&&((!queuedDirect&&(p.trigger&VPAD_BUTTON_A))||
       (p.trigger&(VPAD_BUTTON_B|VPAD_BUTTON_MINUS|VPAD_BUTTON_PLUS))))clearIconTouch();
    if(selectionInStock&&!stockPanState.load()&&!stockActionState.load()) {
        const auto ui=inspectUI();
        if(ui.modeOK&&ui.mapMode==0)clearSelectionNotice();
    }
    // Aroma exclusively owns Slate enable/disable. Keep only legacy native
    // travel and zoom controls while the enabled live route is active.
    const uint32_t functionalKeys=state==recording&&liveRoute?
        (VPAD_BUTTON_R|VPAD_BUTTON_A|VPAD_BUTTON_UP|VPAD_BUTTON_DOWN):0u;
    const uint32_t selected=held&functionalKeys;
    const uint32_t action=tv&&selected&&!(selected&(selected-1))&&
        !(held&~(VPAD_BUTTON_TV|functionalKeys|stockRepeatMask))?selected:0u;
    const uint32_t pressed=action&~latched.exchange(action);
    if(state==recording&&liveRoute){
        if(pressed&VPAD_BUTTON_R){if(!stockPanState.load())requestMinus=requestStockMap();}
        else if(pressed&VPAD_BUTTON_A){
            const auto ui=inspectUI();
            if(ui.modeOK&&ui.mapMode==1){stockActionDrain=true;requestA=requestStockAction(buffers,numSamples);}
            else nativeZoomCommand(0);
        }else if(pressed&VPAD_BUTTON_UP)nativeZoomCommand(zoomInDirection,false,true);
        else if(pressed&VPAD_BUTTON_DOWN)nativeZoomCommand(zoomOutDirection,false,true);
    }
    const unsigned stageBefore=stockPanState.load(std::memory_order_relaxed);
    if(!requestMinus&&stageBefore) {
        // Compare all real samples before forwarding our stick. Never override
        // physical movement in an older sample from the same VPAD read.
        bool manual=false;
        const uint32_t chord=VPAD_BUTTON_TV|VPAD_BUTTON_R;
        for(uint32_t i=1;i<numSamples;++i) {
            const auto& b=buffers[i];
            if(((b.hold|b.trigger)&~(chord|stockRepeatMask))||
               std::fabs(b.leftStick.x)>0.15f||std::fabs(b.leftStick.y)>0.15f||
               std::fabs(b.rightStick.x)>0.15f||std::fabs(b.rightStick.y)>0.15f||
               b.tpNormal.touched||b.tpFiltered1.touched||b.tpFiltered2.touched){manual=true;break;}
        }
        if(manual)stopStockPan();
        else {
            const float beforeX=buffers[0].leftStick.x,beforeY=buffers[0].leftStick.y,
                        beforeRY=buffers[0].rightStick.y;
            serviceStockPan(buffers[0],requestMinus);
            if(stockPanState.load()==3){
                if(beforeX!=buffers[0].leftStick.x||beforeY!=buffers[0].leftStick.y)
                    for(uint32_t i=1;i<numSamples;++i)buffers[i].leftStick=buffers[0].leftStick;
                if(beforeRY!=buffers[0].rightStick.y)
                    for(uint32_t i=1;i<numSamples;++i)buffers[i].rightStick.y=buffers[0].rightStick.y;
            }
        }
    }
    serviceWorldOpenZoom(buffers,numSamples);
    const bool pinTouchOwns=servicePinTouch(buffers,numSamples);
    if(!pinTouchOwns){
        serviceMenuAim(buffers,numSamples);
        serviceInventoryNav(buffers,numSamples);
        serviceEquipAuto(buffers,numSamples);
        routeSlateTouch(buffers,numSamples);
    }
    // During the explicit native-action chord, consume the physical A
    // until every sample is released. This prevents a held chord or
    // releasing TV first from delivering a second A to the stock menu.
    drainStockActionA(buffers,numSamples);
    const uint32_t consumeButtons=action;
    if(consumeButtons)for(uint32_t i=0;i<count&&i<uint32_t(result);++i) {
        buffers[i].hold&=~consumeButtons;buffers[i].trigger&=~consumeButtons;buffers[i].release&=~consumeButtons;
    }
    // Exactly one synthetic ordinary Minus press in the latest VPAD sample.
    // Do not overwrite a physical Minus button; the next successful read
    // releases our own press.
    if(!((buffers[0].hold|buffers[0].trigger)&VPAD_BUTTON_MINUS)) {
        if(requestMinus) {
            if(liveSelectorPhase.load()==3){
                cancelWorldOpenZoom();fullMapCancelOwner=false;menuAimActive=false;
                retainedMenuButton=VPAD_BUTTON_MINUS;interiorMenuTick=uint32_t(OSGetTime());
            }
            buffers[0].hold|=VPAD_BUTTON_MINUS;
            buffers[0].trigger|=VPAD_BUTTON_MINUS;
            buffers[0].release&=~VPAD_BUTTON_MINUS;stockMapRelease=true;
        } else if(releaseMinus)buffers[0].release|=VPAD_BUTTON_MINUS;
    }
    // Exactly one ordinary A press after explicit TV+A, followed by one
    // release. Any native confirmation remains entirely manual.
    forwardStockActionA(buffers,numSamples,requestA,releaseA,requestMinus,sentA,sentReleaseA);
    serviceBusyCancel(buffers,numSamples);
    serviceTouchCancel(buffers,numSamples);
    return result;
}
DECL_FUNCTION(void,GameSceneLayout,void* userPtr,int* step) {
    if(native::hidePendingPrompt(userPtr,step,reinterpret_cast<uintptr_t>(__builtin_return_address(0))))return;
    native::LayoutToken token{};
    if(native::enabled&&native::state==native::recording)token=native::enterLayout(step);
    if(token.probeDrc)++native::drcInterest;
    real_GameSceneLayout(userPtr,step);
    native::previewFinishTV(token);
    if(token.markerTV)native::finishMarkerFrame();
    if(token.featureTV)native::finishFeature();
    if(token.routeDrc) {
        native::finishStampDrcSample();
        if(native::liveRoute) {
            if(native::pad.seenBg)native::bgMisses=0;
            else if(++native::bgMisses>=4){native::routeBgPane=0;native::routeTextPane=0;native::bgMisses=0;}
            if(native::pad.swapped)native::routeTextPane=0;
            if(!native::pad.touchMapReady)native::touchMapTick=0;
            if(!native::pad.frozenDrawn)native::frozenMapTick=0;
            if(native::pad.zoomHeld||(native::pad.seenBg&&!native::pad.touchMapReady&&!native::pad.swapped&&!native::pad.frozenDrawn))native::placeholderTick=uint32_t(OSGetTime());
            else native::placeholderTick=0;
        }
        native::routeDrcOwner=0;
    }
    if(token.previewTV&&native::liveRoute)native::routeTvOwner=0;
    if(token.traceTV){native::tracePane=0;native::traceOwner=0;}
    if(token.probeDrc)--native::drcInterest;
    native::leaveLayout(token);
}
DECL_FUNCTION(void,PaneDraw,void* pane,void* drawInfo) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if(native::hidePendingPromptPane(pane,drawInfo,caller)||native::hidePromptFocus(pane,drawInfo,caller))return;
    native::capturePromptPane(pane,drawInfo,caller);
    if(native::liveSelectorPhase.load(std::memory_order_relaxed)==4&&
       !native::liveSelectorVisible.load(std::memory_order_relaxed)){
        const auto p=reinterpret_cast<uintptr_t>(pane);
        if(native::named(p,"Pa_StampBox_00")&&native::visiblePane(p)&&
           native::named(native::readPtr(p+0x0c),"N_Cut_01"))native::liveSelectorVisible=1;
    }
    native::observeMapEditPane(pane,drawInfo,caller);
    native::observeInventoryRoot(pane,drawInfo);
    native::EquipVisualScope equipVisualScope(pane,drawInfo,caller);
    native::observeEquipPopup(pane,drawInfo,caller);
    if(native::travelTraceState.load(std::memory_order_relaxed)==1&&
       reinterpret_cast<uintptr_t>(pane)==native::watchedMap.load())++native::proHudMapDraws;
    native::observeRuneAim(pane);
    native::RuneIconScope runeIconScope(pane);
    native::observeLiveSensor(pane,drawInfo);
    if(native::hideSlateProHudPane(pane,drawInfo))return;
    native::StampViewportTrial stampViewportTrial(pane,drawInfo);
    native::captureMapSnapPane(pane);
    native::captureSelectorOverlay(pane,drawInfo,caller);
    native::capturePinTouchPane(pane,drawInfo);
    native::captureInventoryGrid(pane,drawInfo,caller);
    native::InventoryNavScope inventoryNavScope(pane,drawInfo,caller);
    native::InventoryFocusScope inventoryFocus(pane,drawInfo,caller);
    native::FeatureVisit featureVisit(pane,drawInfo,caller);
    native::StampDrawScope stampDrawScope(pane);
    native::MarkerVisit markerVisit(pane,drawInfo,caller);
    if(markerVisit.suppress)return; // the identical native branch already returned in the map capture this pass
    uintptr_t previous=0;
    const bool traced=native::traceEnter(reinterpret_cast<uintptr_t>(pane),previous);
    const bool sourceScope=native::beginCapturePane(pane);
    if(native::enabled&&native::state==native::recording&&!native::liveRoute)
        native::observePane(pane,drawInfo,caller);
    if(native::previewMode.load()==native::textureRouteMode&&native::enabled&&native::state==native::recording) {
        if(native::prepareSwap(pane,drawInfo,caller)) {
            real_PaneDraw(pane,drawInfo);
            native::finishSwap(drawInfo);
            if(const auto selector=native::takeSelectorOverlay();selector.root){
                // Same-thread, freshly witnessed native TV DrawInfo keeps
                // the selector's original projection and touch coordinates.
                real_PaneDraw(reinterpret_cast<void*>(selector.root),reinterpret_cast<void*>(selector.info));
                if(selector.focus)real_PaneDraw(reinterpret_cast<void*>(selector.focus),reinterpret_cast<void*>(selector.focusInfo));
                native::selectorOverlayReadyTick=uint32_t(OSGetTime());++native::selectorOverlayPad;
            }
            if(sourceScope)native::captureOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
        if(native::suppressText(pane,drawInfo,caller)) {
            if(sourceScope)native::captureOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
    }
    // Instead of appending after the root, replace only its verified visible T_Text_00 call.
    // The rest of the GamePad native UI executes unmodified. No suppression unless all guards pass.
    if(native::previewMode.load()&&native::state==native::recording&&native::enabled) {
        const auto args=native::takePreview(pane,drawInfo,caller);
        if(args.map&&native::state==native::recording&&native::previewMode.load()) {
            ++native::previewAttempts;
            native::replayOwner=reinterpret_cast<uintptr_t>(OSGetCurrentThread());
            auto* info=reinterpret_cast<void*>(args.info);
            real_PaneDraw(reinterpret_cast<void*>(args.map),info);
            ++native::previewMapReturned;
            if(args.mode==2&&native::previewMode.load()) {
                real_PaneDraw(reinterpret_cast<void*>(args.icon),info);
                ++native::previewIconReturned;
            }
            native::replayOwner=0;
            native::traceLeave(traced,previous);
            return;
        }
    }
    real_PaneDraw(pane,drawInfo);
    if(auto* marker=native::takeMarkerMove(markerVisit)) {
        real_PaneDraw(marker,drawInfo); // active TV capture DrawInfo, no new pass; later call is suppressed exactly once
        native::completeMarkerMove();
        // Keep the proven primary relocation and its touch-pick transaction
        // independent of experimental secondary roots.
        auto& f=native::markerFrame;
        for(unsigned i=0;i<native::navigationCache.count;++i){
            auto* root=native::takeNavigationMove(markerVisit,i);
            if(!root)continue;
            const auto corrected=f.corrected,local=f.alreadyLocal,rejected=f.rejected;
            const auto savedPick=f.pick;
            const auto target=f.target;
            // Only glowing pins are eligible on secondary roots. Preserve
            // the primary pass's player calibration and all shrine hits.
            f.secondaryPick=true;f.relocating=true;
            real_PaneDraw(root,drawInfo);
            f.relocating=false;f.secondaryPick=false;
            const bool changed=f.targetChanged||f.target.image!=target.image||
                f.target.w!=target.w||f.target.h!=target.h;
            const bool invalid=changed||f.rejected!=rejected;
            const bool drew=f.corrected!=corrected||f.alreadyLocal!=local;
            f.corrected=corrected;f.alreadyLocal=local;f.rejected=rejected;
            // Preserve original TV callbacks on failures. A harmless empty
            // navigation group is not suppressed or treated as a fault.
            if(invalid){f.pick=savedPick;native::navigationMoveFault=true;break;}
            if(drew&&f.navigationMovedCount<native::navigationRootLimit)
                f.navigationMoved[f.navigationMovedCount++]={reinterpret_cast<uintptr_t>(root),reinterpret_cast<uintptr_t>(drawInfo)};
            else f.pick=savedPick;
        }
    }
    if(sourceScope)native::captureOwner=0;
    native::traceLeave(traced,previous);
}
DECL_FUNCTION(void,GX2SetViewport,float x,float y,float w,float h,float n,float z) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    native::resolutionViewport(x,y,w,h,n,z,caller);native::geoViewport(x,y,w,h,n,z);
    native::hdViewport(x,y,w,h,n,z,caller);real_GX2SetViewport(x,y,w,h,n,z);
}
DECL_FUNCTION(void,GX2SetViewportReg,const GX2ViewportReg* reg) {
    if(reg&&(native::geoActive()||native::resolutionActive()||(native::hdOwner()&&native::hdBound))) {
        GX2ViewportReg copy=*reg;float x=0,y=0,w=0,h=0,n=0,z=0;
        const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
        GX2GetViewportReg(&copy,&x,&y,&w,&h,&n,&z);native::resolutionViewport(x,y,w,h,n,z,caller);native::geoViewport(x,y,w,h,n,z);
        if(native::hdViewport(x,y,w,h,n,z,caller)){GX2InitViewportReg(&copy,x,y,w,h,n,z);real_GX2SetViewportReg(&copy);return;}
    }
    real_GX2SetViewportReg(reg);
}
DECL_FUNCTION(void,GX2SetScissor,uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    native::resolutionScissor(x,y,w,h,caller);native::geoScissor(x,y,w,h);
    native::hdScissor(x,y,w,h,caller);real_GX2SetScissor(x,y,w,h);
}
DECL_FUNCTION(void,GX2SetScissorReg,const GX2ScissorReg* reg) {
    if(reg&&(native::geoActive()||native::resolutionActive()||(native::hdOwner()&&native::hdBound))) {
        GX2ScissorReg copy=*reg;uint32_t x=0,y=0,w=0,h=0;
        const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
        GX2GetScissorReg(&copy,&x,&y,&w,&h);native::resolutionScissor(x,y,w,h,caller);native::geoScissor(x,y,w,h);
        if(native::hdScissor(x,y,w,h,caller)){GX2InitScissorReg(&copy,x,y,w,h);real_GX2SetScissorReg(&copy);return;}
    }
    real_GX2SetScissorReg(reg);
}
DECL_FUNCTION(void,GX2SetContextState,GX2ContextState* context) {
    if(native::resolutionActive()&&native::resolutionTrace.bound)native::resolutionRow(6,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),reinterpret_cast<uintptr_t>(context));
    native::geoContext(context);real_GX2SetContextState(context);
}
DECL_FUNCTION(void,GX2SetVertexUniformReg,uint32_t offset,uint32_t count,const void* data) {
    native::observeInventoryNavUniform(offset,count,data);
    native::captureInventoryUniform(offset,count,data);
    native::recordControlUniform(offset,count,data);
    alignas(16) float rebased[12],wideProjection[16];
    const void* actual=native::correctedMarkerUpload(offset,count,data,rebased);
    actual=native::widescreenMapProjection(offset,count,actual,wideProjection);
    native::stampVertexState(offset,count,actual);
    real_GX2SetVertexUniformReg(offset,count,actual);
}
DECL_FUNCTION(void,GX2SetPixelUniformReg,uint32_t offset,uint32_t count,const void* data) {
    alignas(16) float sensorColor[4];
    const auto* actual=native::sensorBreathColor(offset,count,data,sensorColor);
    native::stampPixelState(offset,count,actual);
    real_GX2SetPixelUniformReg(offset,count,actual);
}
DECL_FUNCTION(void,GX2SetVertexUniformBlock,uint32_t location,uint32_t size,const void* data) {
    native::geoUniform(true,location,size,data);real_GX2SetVertexUniformBlock(location,size,data);
}
DECL_FUNCTION(void,GX2DrawEx,GX2PrimitiveMode mode,uint32_t count,uint32_t offset,uint32_t instances) {
    if(native::hideEquipVisualDraw())return;
    if(native::insideReplay())++native::replayDraws;
    native::stampActualDraw(false,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2DrawEx(mode,count,offset,instances);
}
DECL_FUNCTION(void,GX2DrawIndexedEx,GX2PrimitiveMode mode,uint32_t count,GX2IndexType type,const void* indices,uint32_t offset,uint32_t instances) {
    if(native::hideEquipVisualDraw())return;
    if(native::hideSlateProMapDraw(mode,count,offset,instances))return;
    if(native::insideReplay())++native::replayIndexed;
    native::stampActualDraw(false,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2DrawIndexedEx(mode,count,type,indices,offset,instances);
    // Keep the known, GPU-visible native source. Change only the four
    // component selectors in a temporary CPU descriptor: every output
    // component is hardware constant one. No pixel data or allocation.
    alignas(16) float models[3][12];
    if(native::makeControlModels(mode,count,indices,offset,instances,models)) {
        alignas(16) float original[12];
        memcpy(original,native::controlQuad.model,sizeof original);
        alignas(64) GX2Texture white=native::swapDesc;
        white.compMap=0x05050505u;
        white.regs[2]=(white.regs[2]&~native::selectorMask)|native::whiteSelectors;
        real_GX2SetPixelTexture(&white,0);
        for(unsigned stroke=0;stroke<3;++stroke) {
            real_GX2SetVertexUniformReg(12,12,models[stroke]);
            real_GX2DrawIndexedEx(mode,count,type,indices,offset,instances);
        }
        real_GX2SetPixelTexture(&native::swapDesc,0);
        real_GX2SetVertexUniformReg(12,12,original);
        ++native::controlsDrawn;
    }
}
DECL_FUNCTION(void,GX2DrawIndexedImmediateEx,GX2PrimitiveMode mode,uint32_t count,GX2IndexType type,const void* indices,uint32_t offset,uint32_t instances) {
    if(native::hideEquipVisualDraw())return;
    if(native::insideReplay())++native::replayImmediate;
    native::stampActualDraw(false,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2DrawIndexedImmediateEx(mode,count,type,indices,offset,instances);
}
DECL_FUNCTION(void,GX2CallDisplayList,const void* list,uint32_t bytes) {
    native::resolutionList(list,bytes,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),false);
    if(native::insideReplay())++native::replayLists;
    native::stampActualDraw(true,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2CallDisplayList(list,bytes);
}
DECL_FUNCTION(void,GX2DirectCallDisplayList,const void* list,uint32_t bytes) {
    native::resolutionList(list,bytes,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),true);
    if(native::insideReplay())++native::replayDirectLists;
    native::stampActualDraw(true,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    real_GX2DirectCallDisplayList(list,bytes);
}
DECL_FUNCTION(void,GX2SetDepthBuffer,const GX2DepthBuffer* b) {
    native::resolutionDepth(b,reinterpret_cast<uintptr_t>(__builtin_return_address(0)));real_GX2SetDepthBuffer(b);
}
DECL_FUNCTION(void,GX2ClearColor,GX2ColorBuffer* b,float r,float g,float bl,float a) {
    native::resolutionClear(b,nullptr,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),10,reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
    if(b&&native::hdOwner()&&native::hdBound&&reinterpret_cast<uintptr_t>(b->surface.image)==native::hdFrameSource)b=&native::hdTargets[native::hdFrameTier].color;
    real_GX2ClearColor(b,r,g,bl,a);
}
DECL_FUNCTION(void,GX2ClearBuffersEx,GX2ColorBuffer* b,GX2DepthBuffer* d,float r,float g,float bl,float a,float depth,uint8_t stencil,GX2ClearFlags mode) {
    native::resolutionClear(b,d,reinterpret_cast<uintptr_t>(__builtin_return_address(0)),11,reinterpret_cast<uintptr_t>(__builtin_frame_address(0)));
    if(b&&native::hdOwner()&&native::hdBound&&reinterpret_cast<uintptr_t>(b->surface.image)==native::hdFrameSource){b=&native::hdTargets[native::hdFrameTier].color;if(d)native::hdFault=true;}
    real_GX2ClearBuffersEx(b,d,r,g,bl,a,depth,stencil,mode);
}
namespace native {
static bool installTerrainQualityHook(){
    if(terrainQualityTried)return terrainQualityHook.load()==1;
    terrainQualityTried=true;
    if(!verified||!patcherReady||hookCount>=sizeof handles/sizeof handles[0])return false;
    constexpr uintptr_t site=0x02EF8164u;
    // Exact v208 hardware trace: the tail branch at +0x28C lands at this
    // stack frame, followed by r3/r4/r6/r5 saves and the level comparison.
    static constexpr uint32_t entry[]={0x9421FF10u,0x7C0802A6u,0xBF4100D8u,0x7C7A1B78u,
        0x7C9B2378u,0x7CDC3378u,0x900100F4u,0x7CBD2B78u};
    for(unsigned i=0;i<sizeof entry/sizeof entry[0];++i){uint32_t w=0;
        const auto pc=translateText(site+4*i);if(!pc||!readWord(pc,w)||w!=entry[i]){terrainQualityHook=2;return false;}}
    static constexpr unsigned checks[][2]={{0x02EF81C0u,0x2C1DFFFFu},{0x02EF81CCu,0x2C1D0000u},
        {0x02EF81ECu,0x7FA5EB78u},{0x02EF82F8u,0x3884384Cu},{0x02EF8308u,0x481B8B09u},
        {0x02EF83F0u,0x4BFFFD74u}};
    for(const auto& c:checks){uint32_t w=0;const auto pc=translateText(c[0]);
        if(!pc||!readWord(pc,w)||w!=c[1]){terrainQualityHook=2;return false;}}
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        TerrainQualityName,ids,3,"U-King.rpx",site-0x02000000u,208,208);
    bool active=false;
    const auto result=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    if(result!=FUNCTION_PATCHER_RESULT_SUCCESS){terrainQualityHook=3;return false;}
    ++hookCount;terrainQualityHook=active?1u:3u;return active;
}
static void installTerrainFileHooks(){
    if(terrainFileHooksTried||!patcherReady||!verified)return;
    terrainFileHooksTried=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(FSOpenFile,LIBRARY_COREINIT,FSOpenFile,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(FSOpenFileAsync,LIBRARY_COREINIT,FSOpenFileAsync,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(FSOpenFileExAsync,LIBRARY_COREINIT,FSOpenFileExAsync,FP_TARGET_PROCESS_GAME)
    };
    for(unsigned i=0;i<sizeof hooks/sizeof hooks[0]&&hookCount<sizeof handles/sizeof handles[0];++i){
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hooks[i],&handles[hookCount],&active)==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;if(active)terrainFileHooks.fetch_or(1u<<i);}
    }
}
static void installMetrics() {
    if(metricsTried||!patcherReady)return;
    metricsTried=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawEx,LIBRARY_GX2,GX2DrawEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedEx,LIBRARY_GX2,GX2DrawIndexedEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedImmediateEx,LIBRARY_GX2,GX2DrawIndexedImmediateEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CallDisplayList,LIBRARY_GX2,GX2CallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DirectCallDisplayList,LIBRARY_GX2,GX2DirectCallDisplayList,FP_TARGET_PROCESS_GAME)
    };
    for(unsigned i=0;i<sizeof hooks/sizeof hooks[0]&&hookCount<sizeof handles/sizeof handles[0];++i) {
        if(metricsMask&(1u<<i))continue;
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hooks[i],&handles[hookCount],&active)==FUNCTION_PATCHER_RESULT_SUCCESS) {
            ++hookCount;
            if(active)metricsMask|=1u<<i;
        }
    }
}
static bool installPane() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady||hookCount>=sizeof handles/sizeof handles[0]) {
        paneReason="patcher-not-ready";return false;
    }
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        PaneDraw,ids,3,"U-King.rpx",paneDrawSite-0x02000000u,208,208);
    bool active=false;
    auto result=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    panePatchResult=int(result);
    if(result!=FUNCTION_PATCHER_RESULT_SUCCESS){paneReason="patch-rejected";return false;}
    ++hookCount;paneRegistered=true;paneActive=active;
    paneReason=active?"active":"registered-inactive";
    return active;
}
static bool installLayout() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady||hookCount>=sizeof handles/sizeof handles[0]) {
        layoutReason="patcher-not-ready";return false;
    }
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        GameSceneLayout,ids,3,"U-King.rpx",layoutSite-0x02000000u,208,208);
    bool active=false;
    auto result=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    layoutPatchResult=int(result);
    if(result!=FUNCTION_PATCHER_RESULT_SUCCESS){layoutReason="patch-rejected";return false;}
    ++hookCount;layoutRegistered=true;layoutActive=active;
    layoutReason=active?"active":"registered-inactive";
    return active;
}
// v86 hardware capture observed two frameless wrappers, each reached from
// its documented v208 caller. FunctionPatcher's original trampoline does
// its address/CTR setup before replaying one instruction; it uses r11,
// not r4 or r12. Accept ONLY these exact captured entries and call sites.
// Other native hook prologue rules are unchanged.
static bool travelEntryMatches(uintptr_t link,const TravelGuardReport& g) {
    static constexpr uint32_t eventWords[]={0x7C641B78u,0x3D801098u,0x818CEACCu,0x38600000u,
        0x2C0C0000u,0x4D820020u,0x7D836378u,0x486969E4u};
    static constexpr uint32_t sceneWords[]={0x3D801097u,0x818C02F8u,0x2C0C0000u,0x4D820020u,
        0x7D8903A6u,0x4E800420u,0x3C6010A5u,0x38631864u};
    const auto* expected=link==travelEventSite?eventWords:link==travelSceneSite?sceneWords:nullptr;
    if(!expected||g.entryMask!=0xFFu)return false;
    for(unsigned i=0;i<8;++i)if(g.entryWords[i]!=expected[i])return false;
    return true;
}
static bool travelCallVerified(uintptr_t entryLink,uintptr_t callerLink,unsigned limit,TravelGuardReport& g) {
    g={};g.patchResult=-1;
    if(!verified||mainModule<0){g.reason=1;return false;}
    g.entry=translateText(entryLink);g.caller=translateText(callerLink);
    const auto checked=checkAddress(g.entry,true);g.physical=checked.physical;
    const auto& m=modules[mainModule];
    if(g.entry)for(unsigned n=0;n<8;++n)if(inside(m.text,m.textSize,g.entry+4*n,4)&&readWord(g.entry+4*n,g.entryWords[n]))g.entryMask|=1u<<n;
    if(g.caller)for(unsigned n=0;n<8;++n)if(inside(m.text,m.textSize,g.caller+4*n,4)&&readWord(g.caller+4*n,g.callerWords[n]))g.callerMask|=1u<<n;
    if(!g.caller||!checked.read||!checked.physical||g.entryMask!=0xFFu||g.callerMask!=0xFFu){g.reason=2;return false;}
    // Preserve the log's independent branch scan, but require the exact
    // observed branch offset and opcode as well as its resolved target.
    unsigned offset=0;uint32_t expected=0;
    if(entryLink==travelEventSite&&callerLink==0x02e8bfa0u){offset=0xA8u;expected=0x4836F231u;}
    else if(entryLink==travelEventSite&&callerLink==0x033ca304u){offset=0x94u;expected=0x4BE30EE1u;}
    else if(entryLink==travelSceneSite&&callerLink==0x021387ccu){offset=0x58u;expected=0x49253DD9u;}
    for(unsigned n=0;n<limit;++n) {
        const uintptr_t pc=g.caller+4*n;
        uint32_t w=0;
        if(!inside(m.text,m.textSize,pc,4)||!readWord(pc,w))break;
        ++g.scanned;
        if((w&0xfc000002u)==0x48000000u) {
            ++g.relativeBranches;
            const uint32_t bits=w&0x03fffffcu;
            const int32_t disp=int32_t((bits&0x02000000u)?(bits|0xfc000000u):bits);
            if(uintptr_t(int64_t(pc)+disp)==g.entry&&n*4==offset&&w==expected) {
                g.matchPC=pc;g.matchWord=w;break;
            }
        }
    }
    if(checked.word!=g.entryWords[0]||!travelEntryMatches(entryLink,g)){g.reason=3;return false;}
    if(!g.matchPC){g.reason=4;return false;}
    g.reason=5;return true;
}
// New observer candidates have two independent documented callers each.
// Require mapped text, a previously supported conventional first
// instruction and an actual direct relative branch at each caller.
// Refuse unfamiliar frameless entries and log their exact words instead.
static bool travelResearchCall(uintptr_t entryLink,uintptr_t callerLink,unsigned limit,TravelGuardReport& g) {
    g={};g.patchResult=-1;
    if(!verified||mainModule<0){g.reason=1;return false;}
    g.entry=translateText(entryLink);g.caller=translateText(callerLink);
    const auto checked=checkAddress(g.entry,true);g.physical=checked.physical;
    const auto& m=modules[mainModule];
    if(g.entry)for(unsigned n=0;n<8;++n)if(inside(m.text,m.textSize,g.entry+4*n,4)&&readWord(g.entry+4*n,g.entryWords[n]))g.entryMask|=1u<<n;
    if(g.caller)for(unsigned n=0;n<8;++n)if(inside(m.text,m.textSize,g.caller+4*n,4)&&readWord(g.caller+4*n,g.callerWords[n]))g.callerMask|=1u<<n;
    if(!g.caller||!checked.read||!checked.physical||g.entryMask!=0xFFu||!(g.callerMask&1u)){g.reason=2;return false;}
    for(unsigned n=0;n<limit;++n) {
        const uintptr_t pc=g.caller+4*n;
        uint32_t w=0;
        if(!inside(m.text,m.textSize,pc,4)||!readWord(pc,w))break;
        ++g.scanned;
        if((w&0xfc000002u)==0x48000000u) {
            ++g.relativeBranches;
            const uint32_t bits=w&0x03fffffcu;
            const int32_t disp=int32_t((bits&0x02000000u)?(bits|0xfc000000u):bits);
            if(uintptr_t(int64_t(pc)+disp)==g.entry){g.matchPC=pc;g.matchWord=w;break;}
        }
    }
    if(checked.word!=g.entryWords[0]||!safePrologue(checked.word)){g.reason=3;return false;}
    if(!g.matchPC){g.reason=4;return false;}
    g.reason=5;return true;
}
static void installEquipHooks() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady)return;
    if(!equipActorTried){
        equipActorTried=true;
        if(travelResearchCall(0x02a15e44u,0x02eb8180u,1024,equipActorGuard)&&hookCount<sizeof handles/sizeof handles[0]){
            function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(NativeEquipActor,ids,3,"U-King.rpx",0x02a15e44u-0x02000000u,208,208);
            bool active=false;auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);equipActorGuard.patchResult=int(rc);
            if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;equipActorActive=active;equipActorGuard.reason=active?8:7;}else equipActorGuard.reason=6;
        }
    }
    if(!equipFlagTried){
        equipFlagTried=true;
        // The v177 hardware trace identified a frameless three-argument
        // wrapper. Replay only its exact first mr r0,r4 instruction; do not
        // generalize the existing conventional-prologue guard.
        travelResearchCall(0x02e1a6c8u,0x02eb7988u,160,equipFlagGuard);
        constexpr uint32_t words[]={0x7C802378u,0x7CA62B78u,0x3C801097u,0x80849970u,
            0x7C050378u,0x4BFFE0ECu,0x7C601B78u,0x3C601097u};
        bool match=equipFlagGuard.reason==3&&equipFlagGuard.entryMask==0xffu&&
            equipFlagGuard.matchPC==equipFlagGuard.caller+0xa4u&&equipFlagGuard.matchWord==0x4BF62C9Du;
        for(unsigned i=0;i<8;++i)match=match&&equipFlagGuard.entryWords[i]==words[i];
        if(match&&hookCount<sizeof handles/sizeof handles[0]){
            function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(NativeEquipFlag,ids,3,"U-King.rpx",0x02e1a6c8u-0x02000000u,208,208);
            bool active=false;auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);equipFlagGuard.patchResult=int(rc);
            if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;equipFlagActive=active;equipFlagGuard.reason=active?8:7;}else equipFlagGuard.reason=6;
        }
    }
}
static bool installTravelPollHook() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady)return false;
    if(!travelEventTried) {
        travelEventTried=true;
        const bool primary=travelCallVerified(travelEventSite,0x02e8bfa0u,120,travelGuard[0]);
        // Independent decompilation caller requestLoadSlot_033ca304,
        // which explicitly uses the event dispatch's u32 return.
        const bool alternate=travelCallVerified(travelEventSite,0x033ca304u,100,travelGuard[1]);
        if(primary||alternate) {
            auto& report=travelGuard[primary?0:1];
            if(hookCount<sizeof handles/sizeof handles[0]) {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeTravelEvent,ids,3,"U-King.rpx",travelEventSite-0x02000000u,208,208);
                bool active=false;
                const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
                report.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;travelEventActive=active;report.reason=active?8:7;}
                else report.reason=6;
            } else report.reason=9;
        }
    }
    return travelEventActive;
}
static bool installTravelSceneHook() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady)return false;
    if(!travelSceneTried) {
        travelSceneTried=true;
        if(travelCallVerified(travelSceneSite,0x021387ccu,90,travelGuard[2])) {
            auto& report=travelGuard[2];
            if(hookCount<sizeof handles/sizeof handles[0]) {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeTravelScene,ids,3,"U-King.rpx",travelSceneSite-0x02000000u,208,208);
                bool active=false;
                const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
                report.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;travelSceneActive=active;report.reason=active?8:7;}
                else report.reason=6;
            } else report.reason=9;
        }
    }
    return travelSceneActive;
}
static bool installLoadingFinalizerHook() {
    if(routeTried[0])return routeActive[0];
    routeTried[0]=true;auto& report=routeGuard[0];
    if(!verified||!patcherReady||mainModule<0){report.reason=1;return false;}
    TravelGuardReport second{};
    if(!travelResearchCall(routeFinalizeSite,0x03056160u,1,report)||
       report.matchWord!=0x4bfff705u||
       !travelResearchCall(routeFinalizeSite,0x030561f0u,1,second)||
       second.matchWord!=0x4bfff675u){if(report.reason==5)report.reason=4;return false;}
    if(!routeEntryMatches(0,report)){report.reason=3;return false;}
    if(hookCount>=sizeof handles/sizeof handles[0]){report.reason=9;return false;}
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        NativeRouteFinalize,ids,3,"U-King.rpx",routeFinalizeSite-0x02000000u,208,208);
    bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
    report.patchResult=int(rc);
    if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;routeActive[0]=active;report.reason=active?8:7;}else report.reason=6;
    return routeActive[0];
}
static bool installTravelHooks() {
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    if(!patcherReady)return false;
    installTravelPollHook();
    installTravelSceneHook();
    installLoadingFinalizerHook();
    if(!travelMgrTried) {
        travelMgrTried=true;
        const bool ui=travelResearchCall(travelMgrSite,0x02ddf834u,180,travelGuard[3]);
        const bool action=travelResearchCall(travelMgrSite,0x02384960u,70,travelGuard[4]);
        if(ui&&action) {
            auto& report=travelGuard[3];
            if(hookCount<sizeof handles/sizeof handles[0]) {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeTravelMgr,ids,3,"U-King.rpx",travelMgrSite-0x02000000u,208,208);
                bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);report.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;travelMgrActive=active;report.reason=active?8:7;}else report.reason=6;
            } else report.reason=9;
        }
    }
    if(!travelEntryTried) {
        travelEntryTried=true;
        const bool ui=travelResearchCall(travelEntrySite,0x02ddf834u,180,travelGuard[5]);
        const bool copy=travelResearchCall(travelEntrySite,0x031cf92cu,90,travelGuard[6]);
        if(ui&&copy) {
            auto& report=travelGuard[5];
            if(hookCount<sizeof handles/sizeof handles[0]) {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeTravelEntry,ids,3,"U-King.rpx",travelEntrySite-0x02000000u,208,208);
                bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);report.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;travelEntryActive=active;report.reason=active?8:7;}else report.reason=6;
            } else report.reason=9;
        }
    }
    if(!travelWarpTried) {
        travelWarpTried=true;
        const bool named=travelResearchCall(travelWarpSite,0x0244e124u,1,travelGuard[7]);
        const bool coordinate=travelResearchCall(travelWarpSite,0x024521a0u,1,travelGuard[8]);
        if(named&&coordinate) {
            auto& report=travelGuard[7];
            if(hookCount<sizeof handles/sizeof handles[0]) {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeTravelWarp,ids,3,"U-King.rpx",travelWarpSite-0x02000000u,208,208);
                bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);report.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;travelWarpActive=active;report.reason=active?8:7;}else report.reason=6;
            } else report.reason=9;
        }
    }
    for(unsigned k=0;k<2;++k)if(!routeTried[k]) {
        routeTried[k]=true;auto& report=routeGuard[k];
        if(!verified||mainModule<0){report.reason=1;continue;}
        // Finalizer: two actual native calls, both independently verified.
        // Dispatch: the documented global wrapper, plus the exact native
        // consumer-call inside the observed dispatch body.
        if(k==0) {
            TravelGuardReport second{};
            if(!travelResearchCall(routeFinalizeSite,0x03056160u,1,report)||
               report.matchWord!=0x4bfff705u||
               !travelResearchCall(routeFinalizeSite,0x030561f0u,1,second)||
               second.matchWord!=0x4bfff675u){if(report.reason==5)report.reason=4;continue;}
        } else {
            if(!travelResearchCall(routeDispatchSite,0x03071040u,3,report))continue;
            const auto at=translateText(0x030585dcu),consumer=translateText(0x030480c4u);
            uint32_t w=0;
            if(!at||!consumer||!readWord(at,w)||w!=0x4bfefae9u||requestBranchTarget(at,w)!=consumer){report.reason=4;continue;}
        }
        if(!routeEntryMatches(k,report)){report.reason=3;continue;}
        if(hookCount>=sizeof handles/sizeof handles[0]){report.reason=9;continue;}
        function_replacement_data_t h[]={
            REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(NativeRouteFinalize,ids,3,"U-King.rpx",routeFinalizeSite-0x02000000u,208,208),
            REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(NativeRouteDispatch,ids,3,"U-King.rpx",routeDispatchSite-0x02000000u,208,208)
        };
        bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h[k],&handles[hookCount],&active);
        report.patchResult=int(rc);
        if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;routeActive[k]=active;report.reason=active?8:7;}else report.reason=6;
    }
    if(!producerTried) {
        producerTried=true;auto& g=producerGuard;
        static constexpr uint32_t expected[]={0x9421FFD8u,0xBF610014u,0x7C0802A6u,0x9001002Cu,
            0x7C7D1B78u,0x3D201098u,0x81290850u,0x81490014u};
        if(travelResearchCall(producerSite,producerCaller,1,g)) {
            bool same=g.matchWord==0x4BF7321Du;
            for(unsigned k=0;k<8;++k)if(g.entryWords[k]!=expected[k])same=false;
            if(!same)g.reason=3;
            else if(hookCount>=sizeof handles/sizeof handles[0])g.reason=9;
            else {
                function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
                    NativeRouteProducer,ids,3,"U-King.rpx",producerSite-0x02000000u,208,208);
                bool active=false;const auto rc=FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active);
                g.patchResult=int(rc);
                if(rc==FUNCTION_PATCHER_RESULT_SUCCESS){++hookCount;producerActive=active;g.reason=active?8:7;}else g.reason=6;
            }
        }
    }
    return travelEventActive||travelSceneActive||travelMgrActive||travelEntryActive||travelWarpActive||producerActive;
}
static bool install() {
    if(patcherReady)remove();
    if(patcherReady||FunctionPatcher_InitLibrary()!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    patcherReady=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetPixelTexture,LIBRARY_GX2,GX2SetPixelTexture,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(VPADRead,LIBRARY_VPAD,VPADRead,FP_TARGET_PROCESS_GAME)
    };
    for(auto& h:hooks) {
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
        ++hookCount;
        if(!active)return false;
    }
    return true;
}
static bool installDirectHook() {
    if(directHookTried)return directHookActive.load();
    directHookTried=true;
    if(!verified||!patcherReady)return false;
    // Known gameplay poll at 0383B5E8; v102 measured 257 calls in mode 0.
    const auto pc=translateText(travelPollCaller-4u);
    uint32_t word=0;
    if(!pc||!readWord(pc,word)||requestBranchTarget(pc,word)!=translateText(travelEventSite))return false;
    directHookActive=installTravelPollHook();
    return directHookActive.load();
}
static bool installTargetHook() {
    if(targetTried)return targetReady;
    targetTried=true;
    if(hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2SetColorBuffer,LIBRARY_GX2,GX2SetColorBuffer,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;targetReady=active;return active;
}
static bool installScanHook() {
    if(diagTried)return diagReady;
    diagTried=true;
    if(hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2CopyColorBufferToScanBuffer,LIBRARY_GX2,GX2CopyColorBufferToScanBuffer,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;diagReady=active;return active;
}
static bool installDiagnostics() {return installTargetHook()&&installScanHook();}
static bool installMarkerModelHook() {
    if(geoHooksTried)return (geoHooksMask&(1u<<5))!=0;
    geoHooksTried=true;
    if(hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2SetVertexUniformReg,LIBRARY_GX2,GX2SetVertexUniformReg,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;if(active)geoHooksMask|=1u<<5;
    return active;
}
static bool installProQueryHook() {
    if(proQueryTried)return proQueryActive.load();
    proQueryTried=true;
    if(!verified||!patcherReady||hookCount>=sizeof handles/sizeof handles[0])return false;
    // v208 RCODE: the complete predicate compares a computed enum to r4.
    static constexpr uint32_t words[]={0x7C0802A6u,0x9421FFF0u,0x93E1000Cu,0x7C9F2378u,
        0x90010014u,0x4BFFD779u,0x7C6CFA78u,0x7D800034u,0x5403D97Eu};
    uint32_t call=0;const auto at=translateText(proQueryCall);
    if(!directSignature(proQuerySite,words,sizeof words/sizeof words[0])||
       !at||!readWord(at,call)||call!=0x4BF43CF1u||requestBranchTarget(at,call)!=translateText(proQuerySite))return false;
    static constexpr uint64_t ids[]={0x00050000101C9300ULL,0x00050000101C9400ULL,0x00050000101C9500ULL};
    function_replacement_data_t h=REPLACE_FUNCTION_OF_EXECUTABLE_BY_ADDRESS_WITH_VERSION(
        NativeProMapQuery,ids,3,"U-King.rpx",proQuerySite-0x02000000u,208,208);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;proQueryActive=active;return active;
}
static bool installSensorPixelHook() {
    if(sensorPixelHookTried)return sensorPixelHookReady.load();
    sensorPixelHookTried=true;
    if(!patcherReady||hookCount>=sizeof handles/sizeof handles[0])return false;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2SetPixelUniformReg,LIBRARY_GX2,GX2SetPixelUniformReg,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;sensorPixelHookReady=active;return active;
}
static bool installResolutionHooks() {
    if(resolutionHooksTried)return resolutionHooks!=0;
    resolutionHooksTried=true;
    function_replacement_data_t hooks[]={
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetViewport,LIBRARY_GX2,GX2SetViewport,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetViewportReg,LIBRARY_GX2,GX2SetViewportReg,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetScissor,LIBRARY_GX2,GX2SetScissor,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetScissorReg,LIBRARY_GX2,GX2SetScissorReg,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetContextState,LIBRARY_GX2,GX2SetContextState,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2CallDisplayList,LIBRARY_GX2,GX2CallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2DirectCallDisplayList,LIBRARY_GX2,GX2DirectCallDisplayList,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2SetDepthBuffer,LIBRARY_GX2,GX2SetDepthBuffer,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2ClearColor,LIBRARY_GX2,GX2ClearColor,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2ClearBuffersEx,LIBRARY_GX2,GX2ClearBuffersEx,FP_TARGET_PROCESS_GAME),
        REPLACE_FUNCTION_FOR_PROCESS(GX2Invalidate,LIBRARY_GX2,GX2Invalidate,FP_TARGET_PROCESS_GAME)
    };
    for(unsigned i=0;i<sizeof hooks/sizeof hooks[0]&&hookCount<sizeof handles/sizeof handles[0];++i) {
        if((i==5||i==6)&&(metricsMask&(1u<<(i-2)))){resolutionHooks|=1u<<i;continue;}
        bool active=false;
        if(FunctionPatcher_AddFunctionPatch(&hooks[i],&handles[hookCount],&active)==FUNCTION_PATCHER_RESULT_SUCCESS) {
            ++hookCount;if(active){resolutionHooks|=1u<<i;if(i==5||i==6)metricsMask|=1u<<(i-2);}
        }
    }
    return resolutionHooks!=0;
}
static bool installControlDrawHook() {
    if(metricsMask&(1u<<1))return true;
    if(controlDrawHookTried||metricsTried||hookCount>=sizeof handles/sizeof handles[0])return false;
    controlDrawHookTried=true;
    function_replacement_data_t h=REPLACE_FUNCTION_FOR_PROCESS(GX2DrawIndexedEx,LIBRARY_GX2,GX2DrawIndexedEx,FP_TARGET_PROCESS_GAME);
    bool active=false;
    if(FunctionPatcher_AddFunctionPatch(&h,&handles[hookCount],&active)!=FUNCTION_PATCHER_RESULT_SUCCESS)return false;
    ++hookCount;if(active)metricsMask|=1u<<1;
    return active;
}

}


