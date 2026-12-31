// SPDX-License-Identifier: GPL-3.0-or-later
// The co-op hook site table: every place the party layer writes into the 1.09 game code, with its feature, offset
// and the bytes (or call target) it expects there. The install helpers (coop_hooks.h) take a site from here by name
// and still compare the bytes at run time exactly as before. What the table adds is that the sites can be checked
// offline: tests/test_coop_sites.cpp (well formed, unique names, no two writes overlapping, every feature has
// sites) and tests/test_coop_eboot.cpp (every site holds its original bytes in a real eboot, every call/jump goes
// where the table says), and `coop_sites.json` for scripts/patches.py, which refuses an XML patch that writes over a
// required site.
//
// Offsets are "our offsets" (coop_hooks.h). The site names are the install names the party version check hashes
// (InstalledHooks): do not rename one without bumping what that check compares.
//
// Every party-layer site with a fixed name and address is here. Still inline: names or addresses made at run time
// (director trace points, the B2 call wrapper, 6-player patch set, bell sign timer, the lamp packet loop) and a patch's
// restore.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace coop::sites {

enum class Kind : std::uint8_t {
    Prologue,  // an entry hook on a function: `orig` is its first bytes (relocated into the stub)
    Replace,   // the function is replaced: same `orig` rules
    Call,      // a `call rel32` at `off` that calls `target`, retargeted
    TailJump,  // a `jmp rel32` at `off` that jumps to `target`, retargeted
    Patch,     // `orig` is rewritten to `patched`
    Filter,    // a value filter: `orig` is relocated, `patched` loads the filter's arguments, `target` is where it resumes
};

constexpr std::size_t kMaxBytes = 32;

struct Bytes {
    std::uint8_t b[kMaxBytes] = {};
    std::uint8_t n = 0;
    constexpr Bytes() = default;
    constexpr Bytes(std::initializer_list<std::uint8_t> v) {
        for (std::uint8_t x : v) {
            if (n < kMaxBytes) b[n++] = x;
        }
    }
};

struct Site {
    const char* name;     // the install name (hashed by the party version check)
    const char* feature;  // what stops working without it
    Kind kind;
    std::uint64_t off;    // our offset (guest address - image base)
    Bytes orig;           // Prologue / Replace / Patch / Filter
    std::uint64_t target; // Call / TailJump; Filter: the resume offset
    bool required;        // the feature does not work (or is unsafe) without this site
    Bytes patched = {};   // Patch: the new bytes; Filter: the argument-loading code
    bool alternate = false;  // another site writes the same offset on purpose (a variant, a probe, a fallback)
    // The bytes this site writes over: a hook's 5-byte branch or the whole prologue; a patch its length.
    constexpr std::size_t span() const {
        if (kind == Kind::Patch) return orig.n;
        return (kind == Kind::Call || kind == Kind::TailJump) ? 5 : (orig.n < 5 ? 5 : orig.n);
    }
};

// ---- balance (party_balance.cpp): rot and the killer log -------------------------------------------------------
inline constexpr Site kBalMaxHpRate{"balance: max HP rate (rot)", "balance", Kind::Replace, 0x17e46e0,
                                    {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50}, 0, true};
inline constexpr Site kBalMaxStaminaRate{"balance: max stamina rate (rot)", "balance", Kind::Replace, 0x17e4a20,
                                         {0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xec, 0x10}, 0, false};
inline constexpr Site kBalDiscovery{"balance: item discovery sum (rot)", "balance", Kind::Replace, 0x17e8010,
                                    {0x48, 0x8b, 0x47, 0x08, 0xc5, 0xf8, 0x57, 0xc0}, 0, false};
inline constexpr Site kBalKilledBy{"balance: kill log (rot: the killer)", "balance", Kind::Replace, 0x1feb2a0,
                                   {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56}, 0, false};

// ---- progress (party_progress.cpp): the event flag hooks -------------------------------------------------------
inline constexpr Site kProgSetEventFlag{"progress: SetEventFlag", "progress", Kind::Prologue, 0x13cfcc0,
                                        {0x41, 0x89, 0xd0, 0x8b, 0x4f, 0x1c}, 0, true};
inline constexpr Site kProgSetEventFlagValue{"progress: SetEventFlagValue", "progress", Kind::Prologue, 0x13d0060,
                                             {0x55, 0x41, 0x57, 0x41, 0x56}, 0, false};
inline constexpr Site kProgCompleteEvent{"progress: CompleteEvent (BroadcastSetFlag)", "progress", Kind::Prologue,
                                         0x132aad0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kProgEmkEndOrRestart{"progress: EMEVD EndOrRestart", "progress", Kind::Prologue, 0x12ed100,
                                           {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};

// ---- items (party_items.cpp): the award, the give log and the summoned key view -------------------------------------
inline constexpr Site kItemAward{"item award (0x17DDC50)", "items", Kind::Replace, 0x17ddc50,
                                 {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0,
                                 true};
inline constexpr Site kItemGiveLog{"item give log (0x17D89F0)", "items", Kind::Prologue, 0x17d89f0,
                                   {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0,
                                   false};
inline constexpr Site kItemKeyView{"summoned key view (0x1937A97)", "items", Kind::Call, 0x1937a97, {}, 0x1ac5600,
                                   false};

// ---- enemy AI (party_enemyai.cpp): who drives a lone guest's enemies --------------------------------------------
inline constexpr Site kEnemySetManipulator{"enemy AI: NpcIns::SetManipulator (lone guest)", "enemy AI", Kind::Replace,
                                           0x18e6540, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};

// ---- boss clear (party_phantom.cpp) ----------------------------------------------------------------------------
inline constexpr Site kBossClearWatch{"party boss clear watch", "boss clear", Kind::Call, 0x1384b92, {}, 0x1335400,
                                      true};

// ---- story (party_story.cpp): the cutscene capture -------------------------------------------------------------
inline constexpr Site kStoryRemo{"story capture (EMEVD bank 2002 handler)", "story", Kind::Prologue, 0x17c53b0,
                                 {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
                                  0x83, 0xec, 0x68},
                                 0, true};

// ---- NPC talk (party_npctalk.cpp): shared dialogue observers ---------------------------------------------------
inline constexpr Site kNpcTalkLine{"NPC talk line (observer)", "NPC talk", Kind::Prologue, 0x2049170,
                                   {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec,
                                    0x70, 0x01, 0x00, 0x00},
                                   0, true};
inline constexpr Site kNpcTalkCommand{"talk command switch (observer)", "NPC talk", Kind::Prologue, 0x203ffd0,
                                      {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                       0x48, 0x81, 0xec, 0xc8, 0x03, 0x00, 0x00},
                                      0, false};

// ---- drop roll (party_droproll.cpp): one enemy drop roll for the party ----------------------------------------
inline constexpr Site kDropRollEnemy{"enemy drop roll", "drop roll", Kind::Replace, 0x17dd0b0,
                                     {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0,
                                     true};
inline constexpr Site kDropRollLot{"lot roll request (shared drop discovery)", "drop roll", Kind::Prologue, 0x1a8b080,
                                   {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0,
                                   false};
inline constexpr Site kDropRollInsert{"drop insert (shared drop log)", "drop roll", Kind::Prologue, 0x17d5320,
                                      {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0,
                                      false};

// ---- auto HUD (auto_hud.cpp) ----
inline constexpr Site kAutoHUDTheHUDView{"auto HUD: the HUD view",
    "auto HUD", Kind::Prologue, 0x1bf41c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};

// ---- lamp travel (lamp_travel.cpp) ----
inline constexpr Site kDirectLampTravelTalkCommandObserver{"direct lamp travel (talk command observer)",
    "lamp travel", Kind::Replace, 0x203ffd0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x03, 0x00, 0x00}, 0, true, {}, true};
inline constexpr Site kLampTravelMainThreadTickObserver{"lamp travel main-thread tick (observer)",
    "lamp travel", Kind::Prologue, 0x2034770, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38}, 0, true};

// ---- mirror (mirror_frame.cpp) ----
inline constexpr Site kMirrorMenuStepWatchChrMakeCommandList{"mirror: menu step watch (ChrMakeCommandList)",
    "mirror", Kind::Prologue, 0x1c1cce0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};

// ---- B2 session (party_b2.cpp) ----
inline constexpr Site kPartyBannerFilter{"party banner filter (0x1BFFE80)",
    "B2 session", Kind::Replace, 0x1bffe80, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};
inline constexpr Site kOwnWorldChrTypeMoveMapStepStep0x1939470{"own-world chr type (MoveMapStep step 0x1939470)",
    "B2 session", Kind::Prologue, 0x1939470, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0xfe}, 0, true};
inline constexpr Site kRemoteChrStaleMapHitGuard{"remote chr stale map hit guard (0x18CB0E0)",
    "B2 session", Kind::Prologue, 0x18cb0e0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xf8, 0x07, 0x00, 0x00}, 0, true};
inline constexpr Site kGuestBlowsInTheHostSDamageRecords{"guest blows in the host's damage records (0x13D5190)",
    "B2 session", Kind::Replace, 0x13d5190, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56}, 0, true};
inline constexpr Site kB2StaleBossClearBlockClear20x13849A0{"B2 stale boss clear (BlockClear2 0x13849A0)",
    "B2 session", Kind::Replace, 0x13849a0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};
inline constexpr Site kB2K12GuestHostDeadState{"B2 K12 guest HostDead state (0x1381870)",
    "B2 session", Kind::Replace, 0x1381870, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};
inline constexpr Site kB2LeaveTrace{"B2 leave trace (0x1ED07A0)",
    "B2 session", Kind::Replace, 0x1ed07a0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kF5SendQueueLimit100130000IrregularLeave{"F5 send queue limit 1001 -> 30000 (irregular leave)",
    "B2 session", Kind::Patch, 0x17897ae, {0xe9, 0x03, 0x00, 0x00}, 0, true, {0x30, 0x75, 0x00, 0x00}};
inline constexpr Site kEMEVDEventStepTestAidBBPARTYTESTFORCEWAIT{"EMEVD event step (test aid BB_PARTY_TEST_FORCE_WAIT)",
    "B2 session", Kind::Prologue, 0x12ecdc0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};

// ---- chalice (party_chalice.cpp) ----
inline constexpr Site kChaliceSummonMessageProbe{"chalice: summon message probe",
    "chalice", Kind::Prologue, 0x14ba340, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kChaliceQuickJoinRequestProbe{"chalice: quick join request probe",
    "chalice", Kind::Prologue, 0x1aa5280, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kChaliceQuickJoinStepProbe{"chalice: quick join step probe",
    "chalice", Kind::Prologue, 0x1aa81d0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kChaliceCancelStepProbe{"chalice: cancel step probe",
    "chalice", Kind::Prologue, 0x1aa8410, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};
inline constexpr Site kChaliceCarryTheSlotRecordIntoLoadMode1{"chalice: carry the slot record into load mode 1",
    "chalice", Kind::Replace, 0x13bb590, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, true};
inline constexpr Site kChaliceTheMapLoadReadsTheQuickJoinedSlot{"chalice: the map load reads the quick-joined slot",
    "chalice", Kind::Call, 0x192876a, {}, 0x13cfd80, true};
inline constexpr Site kChaliceTheInGameChannelIdFrpgNetMan0xa88ReadsThe{"chalice: the in-game ChannelId (FrpgNetMan +0xa88) reads the quick-joined slot",
    "chalice", Kind::Call, 0x1941b05, {}, 0x13cfd80, true};
inline constexpr Site kChaliceTheMapLoadSChannelObjectFrpgNetMan0xb14Re{"chalice: the map load's channel object (FrpgNetMan +0xb14) reads the quick-joined slot",
    "chalice", Kind::Call, 0x1937e7b, {}, 0x13cfd80, true};
inline constexpr Site kChaliceTheDungeonSFeatureFlagsIsEventFlagReadThe{"chalice: the dungeon's feature flags (IsEventFlag) read the quick-joined slot",
    "chalice", Kind::Replace, 0x13cfc00, {0x53, 0x49, 0x89, 0xd0, 0x8b, 0x4f, 0x1c}, 0, true};
inline constexpr Site kChaliceTheDungeonSFeatureFlagsGetEventFlagValueR{"chalice: the dungeon's feature flags (GetEventFlagValue) read the quick-joined slot",
    "chalice", Kind::Replace, 0x13cfd80, {0x55, 0x41, 0x57, 0x41, 0x56, 0x53}, 0, true};
inline constexpr Site kChaliceTheRitualAltarSInventoryTestCommunityGlyp{"chalice: the Ritual Altar's inventory test (community glyph list)",
    "chalice", Kind::Call, 0x203eaea, {}, 0x14d9310, false};

// ---- director (party_director.cpp) ----
inline constexpr Site kSsInfoParseLog{"ss.info parse log",
    "director", Kind::Call, 0x1e89a21, {}, 0x1eb65e0, false};
inline constexpr Site kMainThreadTickSprjFlipperUpdate{"main-thread tick (SprjFlipper::Update)",
    "director", Kind::Prologue, 0x2034770, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38}, 0, true, {}, true};
inline constexpr Site kLuaEventLogLuaEventDispatchByName{"Lua event log (LuaEvent_DispatchByName)",
    "director", Kind::Prologue, 0x1339870, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};

// ---- 4 players (party_fourp.cpp) ----
inline constexpr Site kC6TraceSsInfoStage{"C6 trace: ss.info stage",
    "4 players", Kind::Prologue, 0x1c492c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kC6TraceLoginStage{"C6 trace: login stage",
    "4 players", Kind::Prologue, 0x1c48aa0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kC6TraceLoginAnswer{"C6 trace: login answer",
    "4 players", Kind::Prologue, 0x1c48ca0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kC6TraceSsInfoAnswer{"C6 trace: ss.info answer",
    "4 players", Kind::Prologue, 0x1e89850, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kC6TraceFROMClientUpdate{"C6 trace: FROM client update (0x1E7DF20)",
    "4 players", Kind::Prologue, 0x1e7df20, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kA7PacketQueuePushLock{"A7 packet queue push lock (0x178D510)",
    "4 players", Kind::Call, 0x178d5cc, {}, 0x1790c20, true};
inline constexpr Site kA7PacketQueuePopLock{"A7 packet queue pop lock (0x1789200)",
    "4 players", Kind::TailJump, 0x1789364, {}, 0x17910f0, true};
inline constexpr Site kA7RemoteChrPacketReadTrace{"A7 remote chr packet read trace (0x1A6D390)",
    "4 players", Kind::Call, 0x1a6d449, {}, 0x1789200, false};
inline constexpr Site kA7ChrPacketWithoutAWorld{"A7 chr packet 0xD while no world is up (0x1783160)",
    "4 players", Kind::Call, 0x1783605, {}, 0x1789200, true};
inline constexpr Site k4pH1CooperatorSlotsSessionSlotSummary{"4p H1 cooperator slots (SessionSlotSummary)",
    "4 players", Kind::Replace, 0x186fe40, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, true};
inline constexpr Site k4pSOSFilterProbe{"4p SOS filter probe (0x1874710)",
    "4 players", Kind::Replace, 0x1874710, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site k4pH2BossScalingCountEMEVD1003109{"4p H2 boss scaling count (EMEVD 1003[109])",
    "4 players", Kind::Call, 0x17bf187, {}, 0x15bdc20, true};
inline constexpr Site k4pH3MultiDopingCount2{"4p H3 MultiDoping count >= 2",
    "4 players", Kind::Patch, 0x138bcbf, {0x83, 0xf8, 0x02, 0x75, 0x32}, 0, true, {0x83, 0xf8, 0x02, 0x7c, 0x32}};
inline constexpr Site k4pH4BossDopingChrApplySpEffect75017502OneDopingR{"4p H4 boss doping (chr ApplySpEffect: 7501 -> 7502, one doping row per chr)",
    "4 players", Kind::Replace, 0x18c6db0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, true};
inline constexpr Site k4pH6SOSFilterGuests66Players{"4p H6 SOS filter guests < 6 (6 players)",
    "4 players", Kind::Patch, 0x1874bbe, {0x83, 0xfe, 0x04}, 0, true, {0x83, 0xfe, 0x06}};
inline constexpr Site k4pH6SOSFilterGuests55Players{"4p H6 SOS filter guests < 5 (5 players)",
    "4 players", Kind::Patch, 0x1874bbe, {0x83, 0xfe, 0x04}, 0, true, {0x83, 0xfe, 0x05}, true};
inline constexpr Site k4pP5RecruitNum23{"4p P5 RecruitNum 2 -> 3",
    "4 players", Kind::Patch, 0x1e97770, {0xb9, 0x02, 0x00, 0x00, 0x00}, 0, true, {0xb9, 0x03, 0x00, 0x00, 0x00}};

// ---- guest services (party_guestsvc.cpp) ----
inline constexpr Site kBathMessengersPerPlayerAnimationEventEMEVDSyncPa{"Bath Messengers: per-player animation event (EMEVD sync packet 0x31)",
    "guest services", Kind::Call, 0x12f1744, {}, 0x1789200, true};
inline constexpr Site kTalkIsMultiplayerInProgressPartyHeadstones{"talk IsMultiplayerInProgress (party headstones)",
    "guest services", Kind::Filter, 0x203c564, {0x08, 0xc1, 0x0f, 0xb6, 0xc1}, 0x203eecf, true, {0x4c, 0x89, 0xff, 0x89, 0xc6}};
inline constexpr Site kLampMultiplayerGate0x49PartyLamps{"lamp multiplayer gate +0x49 (party lamps)",
    "guest services", Kind::Patch, 0x12f831c, {0x85, 0xc9, 0x0f, 0x9f, 0xc1, 0x08, 0xc1}, 0, true, {0x31, 0xc9, 0x90, 0x90, 0x90, 0x90, 0x90}};
inline constexpr Site kActionButtonRegistrationTestProbe{"action-button registration (test probe)",
    "guest services", Kind::Prologue, 0x1cd91f0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x58}, 0, false};
inline constexpr Site kTalkActionButtonUpdateTestProbe{"talk action-button update (test probe)",
    "guest services", Kind::Prologue, 0x13adcc0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68}, 0, false};
inline constexpr Site kLampObjectUpdateTestProbe{"lamp object update (test probe)",
    "guest services", Kind::Prologue, 0x12f5c40, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x48, 0x28, 0x00, 0x00}, 0, false};
inline constexpr Site kLevelUpMenuFactoryLog{"level-up menu factory (log)",
    "guest services", Kind::Prologue, 0x1bb7f60, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x48}, 0, false};
inline constexpr Site kMenuRequestLog{"menu request (log)",
    "guest services", Kind::Prologue, 0x1c4a520, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x48}, 0, false};
inline constexpr Site kTalkIsClientPlayerGuestServices{"talk IsClientPlayer (guest services)",
    "guest services", Kind::Filter, 0x203ba78, {0x41, 0x0f, 0xb6, 0x47, 0x25}, 0x203eecf, true, {0x4c, 0x89, 0xff, 0x89, 0xc6}};

// ---- game HUD (party_hud_game.cpp) ----
inline constexpr Site kGamePhantomPlateOff{"game phantom plate off",
    "game HUD", Kind::Patch, 0x176cfc3, {0x41, 0x8a, 0x45, 0x0c}, 0, true, {0xb0, 0x00, 0x90, 0x90}};
inline constexpr Site kGameEnemyBarFilter{"game enemy bar filter",
    "game HUD", Kind::Filter, 0x1645310, {0xc6, 0x83, 0x94, 0x00, 0x00, 0x00, 0x01}, 0x1645327, true, {0x48, 0x89, 0xdf}};

// ---- items (party_items.cpp) ----
inline constexpr Site kHUDTickItemGetProbe{"HUD tick (item-get probe)",
    "items", Kind::Prologue, 0x1bfb2a0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kGetItemListRowItemGetProbe{"GetItemList row (item-get probe)",
    "items", Kind::Prologue, 0x1c02290, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kIngameTopUpdateItemGetProbe{"ingameTop update (item-get probe)",
    "items", Kind::Prologue, 0x1bf7c20, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMenuMovieLoadItemGetProbe{"menu movie load (item-get probe)",
    "items", Kind::Replace, 0x1f5e200, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};

// ---- diagnostics (party_npc_test.cpp) ----
inline constexpr Site kNPCFixtureSOSFilterObserver{"NPC fixture: SOS filter observer (0x1874710)",
    "diagnostics", Kind::Replace, 0x1874710, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28}, 0, false, {}, true};

// ---- diagnostics (party_online.cpp) ----
inline constexpr Site kFROMClientDropOfflineLog{"FROM client drop-offline log (0x1ea5ce0)",
    "diagnostics", Kind::Replace, 0x1ea5ce0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, 0, false};

// ---- load seam (party_seam.cpp) ----
inline constexpr Site kSeamProbeInGameStartScreenClear{"seam probe: InGameStart screen clear",
    "diagnostics", Kind::Call, 0x193a755, {}, 0x176d3c0, false};
inline constexpr Site kSeamProbeMoveMapStepScreenGateStep12{"seam probe: MoveMapStep screen gate (step 12)",
    "diagnostics", Kind::Prologue, 0x193a3e0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x58}, 0, false};
inline constexpr Site kSeamProbeMoveMapStepSpawnPositionStep7A{"seam probe: MoveMapStep spawn position (step 7 a)",
    "diagnostics", Kind::Call, 0x19396eb, {}, 0x19423a0, false};
inline constexpr Site kSeamProbeMoveMapStepSpawnPositionStep7B{"seam probe: MoveMapStep spawn position (step 7 b)",
    "diagnostics", Kind::Call, 0x193993f, {}, 0x19423a0, false};
inline constexpr Site kSeamProbeMoveMapStepSpawnPositionStep9{"seam probe: MoveMapStep spawn position (step 9)",
    "diagnostics", Kind::Call, 0x1939c02, {}, 0x1939c80, false};

// ---- 6 players (party_sixp.cpp) ----
inline constexpr Site k6pProbeMenuEventId{"6p probe menu event id",
    "6 players", Kind::Filter, 0x1bf993e, {0x4c, 0x63, 0xb4, 0x88, 0xc8, 0x15, 0x00, 0x00}, 0x1bf9946, false, {0x48, 0x89, 0xc7, 0x4c, 0x89, 0xf6}};
inline constexpr Site k6pGameDataManInit5thRow{"6p GameDataMan init (5th row)",
    "6 players", Kind::Replace, 0x14e4e80, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, true};
inline constexpr Site k6pPresentationCtorSlot5TrackedHandles{"6p presentation ctor (slot 5, tracked handles)",
    "6 players", Kind::Replace, 0x15ba630, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, true};
inline constexpr Site k6pPresentationReleaseSlot54{"6p presentation release (slot 5 -> 4)",
    "6 players", Kind::Replace, 0x15bc080, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53}, 0, true};
inline constexpr Site k6pPresentationResetSlot5TrackedHandles{"6p presentation reset (slot 5, tracked handles)",
    "6 players", Kind::Call, 0x1942312, {}, 0x15bcfc0, true};

// ---- travel (party_travel.cpp) ----
inline constexpr Site kTravelFunnelSessionWorldTransition{"travel funnel (SessionWorldTransition)",
    "travel", Kind::Replace, 0x13cde30, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50}, 0, true};
inline constexpr Site kTravelLampWarp{"travel lamp warp (0x13CDF30)",
    "travel", Kind::Replace, 0x13cdf30, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x38}, 0, true};
inline constexpr Site kTravelHunterSMarkOnReviveMagic{"travel Hunter's Mark (OnReviveMagic)",
    "travel", Kind::Prologue, 0x1389d20, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50}, 0, true};
inline constexpr Site kSendHomeOnLeaveLimit{"send-home OnLeave_Limit",
    "travel", Kind::Call, 0x138a51c, {}, 0x13cde30, true};
inline constexpr Site kSendHomeHostDead1{"send-home HostDead_1",
    "travel", Kind::Call, 0x1381a93, {}, 0x13cde30, true};
inline constexpr Site kSendHomeBlockClear21{"send-home BlockClear2_1",
    "travel", Kind::Call, 0x13856f4, {}, 0x13cde30, true};
inline constexpr Site kSendHomeBlockClear23{"send-home BlockClear2_3",
    "travel", Kind::Replace, 0x1385930, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50}, 0, true};
inline constexpr Site kGuestHunterSMarkRedirectOnReviveMagic1{"guest Hunter's Mark redirect (OnReviveMagic_1)",
    "travel", Kind::TailJump, 0x1389f20, {}, 0x13cde30, true};

// ---- world actions (party_worldact.cpp) ----
inline constexpr Site kTreasureSpawnOnAClientRole6{"treasure spawn on a client (role 6)",
    "world actions", Kind::Patch, 0x17dc3d6, {0x0f, 0x84, 0xa5, 0x0c, 0x00, 0x00}, 0, true, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kTreasureSpawnOnAClientSlot{"treasure spawn on a client (slot)",
    "world actions", Kind::Patch, 0x17dc3e3, {0x0f, 0x85, 0x98, 0x0c, 0x00, 0x00}, 0, true, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kPickupFlagOnAClientInAnotherWorld{"pickup flag on a client in another world",
    "world actions", Kind::Patch, 0x17d6838, {0x0f, 0x84, 0x2b, 0x02, 0x00, 0x00}, 0, true, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kKeepOwnTreasureAtTheHostSItemSyncAllKinds{"keep own treasure at the host's item sync (all kinds)",
    "world actions", Kind::Patch, 0x17d34a0, {0xe8, 0x9b, 0x26, 0x00, 0x00}, 0, true, {0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kKeepOwnTreasureAtTheHostSItemSyncTreasure{"keep own treasure at the host's item sync (treasure)",
    "world actions", Kind::Patch, 0x17d40ab, {0xe8, 0x90, 0x1a, 0x00, 0x00}, 0, true, {0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kOwnTreasureHandlesOnAClientRole6{"own treasure handles on a client (role 6)",
    "world actions", Kind::Patch, 0x17d52d9, {0x74, 0x26}, 0, true, {0x66, 0x90}};
inline constexpr Site kOwnTreasureHandlesOnAClientSlot{"own treasure handles on a client (slot)",
    "world actions", Kind::Patch, 0x17d52e6, {0x75, 0x1c}, 0, true, {0x66, 0x90}};
inline constexpr Site kPickupFlagOnAClientLotFlag{"pickup flag on a client (lot flag)",
    "world actions", Kind::Patch, 0x17d6af6, {0x0f, 0x84, 0x5c, 0x05, 0x00, 0x00}, 0, true, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}};
inline constexpr Site kFullEnemyDropsOnAClient{"full enemy drops on a client",
    "world actions", Kind::Patch, 0x17dd764, {0x0f, 0x84, 0x3a, 0x02, 0x00, 0x00}, 0, true, {0xe9, 0x3b, 0x02, 0x00, 0x00, 0x90}};
inline constexpr Site kObjActLocalKickLog{"ObjAct local kick (log)",
    "world actions", Kind::Prologue, 0x13ae370, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kObjActRemoteKickLog{"ObjAct remote kick (log)",
    "world actions", Kind::Prologue, 0x13af830, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kLiftCarAnimationHeldUntilTheCarIsBuilt{"lift car animation held until the car is built (0x15A25C0)",
    "world actions", Kind::Replace, 0x15a25c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56}, 0, true};
inline constexpr Site kLiftCarsNearTheLocalChrStayBuilt{"lift cars near the local chr stay built (0x15A4810)",
    "world actions", Kind::Replace, 0x15a4810, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56}, 0, true};
inline constexpr Site kLiftCarAnimationWaitHeldWhileTheCarIsBuilt{"lift car animation wait held while the car is built (0x13CC180)",
    "world actions", Kind::Replace, 0x13cc180, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56}, 0, true};
inline constexpr Site kMapItemPickupLog{"map item pickup (log)",
    "world actions", Kind::Prologue, 0x17d8570, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMSBTreasureSpawnTestFixture{"MSB treasure spawn (test fixture)",
    "world actions", Kind::Prologue, 0x17dc300, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMapItemManInsertKind1Test{"MapItemMan insert kind 1 (test)",
    "world actions", Kind::Prologue, 0x17d4c40, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMapItemManInsertKind2Test{"MapItemMan insert kind 2 (test)",
    "world actions", Kind::Prologue, 0x17d5320, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false, {}, true};
inline constexpr Site kMapItemManInsertKind3Test{"MapItemMan insert kind 3 (test)",
    "world actions", Kind::Prologue, 0x17d4fb0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMapItemManRemoveTest{"MapItemMan remove (test)",
    "world actions", Kind::Prologue, 0x17d6780, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMapItemManClearTreasureTest{"MapItemMan clear treasure (test)",
    "world actions", Kind::Prologue, 0x17d57c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};
inline constexpr Site kMapItemManClearTreasureNetTest{"MapItemMan clear treasure, net (test)",
    "world actions", Kind::Prologue, 0x17d5b40, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, 0, false};

// ---- seamless rules (seamless_rules.cpp) ----
inline constexpr Site kEMEVDInstructionDispatchFilter{"EMEVD instruction dispatch filter",
    "seamless rules", Kind::Replace, 0x17b93a0, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50}, 0, true};

// ---- world warper (world_warper.cpp) ----
inline constexpr Site kWorldWarperMainThreadTick{"world warper main-thread tick",
    "world warper", Kind::Prologue, 0x2034770, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38}, 0, true, {}, true};

inline constexpr const Site* kAll[] = {
    &kBalMaxHpRate,        &kBalMaxStaminaRate,   &kBalDiscovery,    &kBalKilledBy,
    &kProgSetEventFlag,    &kProgSetEventFlagValue, &kProgCompleteEvent, &kProgEmkEndOrRestart,
    &kItemAward,           &kItemGiveLog,         &kItemKeyView,
    &kEnemySetManipulator, &kBossClearWatch,      &kStoryRemo,
    &kNpcTalkLine,         &kNpcTalkCommand,
    &kDropRollEnemy,       &kDropRollLot,         &kDropRollInsert,
    &kAutoHUDTheHUDView, &kDirectLampTravelTalkCommandObserver, &kLampTravelMainThreadTickObserver,
    &kMirrorMenuStepWatchChrMakeCommandList, &kPartyBannerFilter, &kOwnWorldChrTypeMoveMapStepStep0x1939470,
    &kRemoteChrStaleMapHitGuard, &kGuestBlowsInTheHostSDamageRecords, &kB2StaleBossClearBlockClear20x13849A0,
    &kB2K12GuestHostDeadState, &kB2LeaveTrace, &kF5SendQueueLimit100130000IrregularLeave,
    &kEMEVDEventStepTestAidBBPARTYTESTFORCEWAIT, &kChaliceSummonMessageProbe, &kChaliceQuickJoinRequestProbe,
    &kChaliceQuickJoinStepProbe, &kChaliceCancelStepProbe, &kChaliceCarryTheSlotRecordIntoLoadMode1,
    &kChaliceTheMapLoadReadsTheQuickJoinedSlot, &kChaliceTheInGameChannelIdFrpgNetMan0xa88ReadsThe, &kChaliceTheMapLoadSChannelObjectFrpgNetMan0xb14Re,
    &kChaliceTheDungeonSFeatureFlagsIsEventFlagReadThe, &kChaliceTheDungeonSFeatureFlagsGetEventFlagValueR, &kChaliceTheRitualAltarSInventoryTestCommunityGlyp,
    &kSsInfoParseLog, &kMainThreadTickSprjFlipperUpdate, &kLuaEventLogLuaEventDispatchByName,
    &kC6TraceSsInfoStage, &kC6TraceLoginStage, &kC6TraceLoginAnswer,
    &kC6TraceSsInfoAnswer, &kC6TraceFROMClientUpdate, &kA7PacketQueuePushLock,
    &kA7PacketQueuePopLock, &kA7RemoteChrPacketReadTrace, &kA7ChrPacketWithoutAWorld, &k4pH1CooperatorSlotsSessionSlotSummary,
    &k4pSOSFilterProbe, &k4pH2BossScalingCountEMEVD1003109, &k4pH3MultiDopingCount2,
    &k4pH4BossDopingChrApplySpEffect75017502OneDopingR, &k4pH6SOSFilterGuests66Players, &k4pH6SOSFilterGuests55Players,
    &k4pP5RecruitNum23, &kBathMessengersPerPlayerAnimationEventEMEVDSyncPa, &kTalkIsMultiplayerInProgressPartyHeadstones,
    &kLampMultiplayerGate0x49PartyLamps, &kActionButtonRegistrationTestProbe, &kTalkActionButtonUpdateTestProbe,
    &kLampObjectUpdateTestProbe, &kLevelUpMenuFactoryLog, &kMenuRequestLog,
    &kTalkIsClientPlayerGuestServices, &kGamePhantomPlateOff, &kGameEnemyBarFilter,
    &kHUDTickItemGetProbe, &kGetItemListRowItemGetProbe, &kIngameTopUpdateItemGetProbe,
    &kMenuMovieLoadItemGetProbe, &kNPCFixtureSOSFilterObserver, &kFROMClientDropOfflineLog,
    &kSeamProbeInGameStartScreenClear, &kSeamProbeMoveMapStepScreenGateStep12, &kSeamProbeMoveMapStepSpawnPositionStep7A,
    &kSeamProbeMoveMapStepSpawnPositionStep7B, &kSeamProbeMoveMapStepSpawnPositionStep9, &k6pProbeMenuEventId,
    &k6pGameDataManInit5thRow, &k6pPresentationCtorSlot5TrackedHandles, &k6pPresentationReleaseSlot54,
    &k6pPresentationResetSlot5TrackedHandles, &kTravelFunnelSessionWorldTransition, &kTravelLampWarp,
    &kTravelHunterSMarkOnReviveMagic, &kSendHomeOnLeaveLimit, &kSendHomeHostDead1,
    &kSendHomeBlockClear21, &kSendHomeBlockClear23, &kGuestHunterSMarkRedirectOnReviveMagic1,
    &kTreasureSpawnOnAClientRole6, &kTreasureSpawnOnAClientSlot, &kPickupFlagOnAClientInAnotherWorld,
    &kKeepOwnTreasureAtTheHostSItemSyncAllKinds, &kKeepOwnTreasureAtTheHostSItemSyncTreasure, &kOwnTreasureHandlesOnAClientRole6,
    &kOwnTreasureHandlesOnAClientSlot, &kPickupFlagOnAClientLotFlag, &kFullEnemyDropsOnAClient,
    &kObjActLocalKickLog, &kObjActRemoteKickLog, &kLiftCarAnimationHeldUntilTheCarIsBuilt,
    &kLiftCarsNearTheLocalChrStayBuilt, &kLiftCarAnimationWaitHeldWhileTheCarIsBuilt, &kMapItemPickupLog,
    &kMSBTreasureSpawnTestFixture, &kMapItemManInsertKind1Test, &kMapItemManInsertKind2Test,
    &kMapItemManInsertKind3Test, &kMapItemManRemoveTest, &kMapItemManClearTreasureTest,
    &kMapItemManClearTreasureNetTest, &kEMEVDInstructionDispatchFilter, &kWorldWarperMainThreadTick,
};
inline constexpr std::size_t kCount = sizeof(kAll) / sizeof(kAll[0]);

}  // namespace coop::sites
