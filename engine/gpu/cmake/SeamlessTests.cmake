# Seamless regression targets, carried from visy v0.6.5.
enable_testing()
file(GLOB PARTY_NET_SOURCES CONFIGURE_DEPENDS shim/net/*.cpp)
set(PARTY_LINK_SOURCES shim/party/party_link.cpp shim/party/party_options.cpp shim/party/party_rudp.cpp
    shim/party/party_code.cpp shim/party/party_addr.cpp shim/party/party_crypto.cpp
    shim/party/party_lan.cpp shim/party/upnp_win.cpp shim/party/upnp_rules.cpp shim/party/party_nat.cpp)
add_executable(party-net-test EXCLUDE_FROM_ALL ../tests/test_party_net.cpp ${PARTY_NET_SOURCES})

target_compile_options(party-net-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-net-test PRIVATE shim/net ..)

set_target_properties(party-net-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-host-test EXCLUDE_FROM_ALL ../tests/test_party_host.cpp ${PARTY_NET_SOURCES})

target_compile_options(party-host-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-host-test PRIVATE shim/net shim ..)

set_target_properties(party-host-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-link-test EXCLUDE_FROM_ALL ../tests/test_party_link.cpp ${PARTY_LINK_SOURCES}
    shim/net/net_stun.cpp shim/net/netsim.cpp third_party/monocypher/monocypher.c)

target_compile_options(party-link-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-link-test PRIVATE shim)

set_target_properties(party-link-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-nat-test EXCLUDE_FROM_ALL ../tests/test_party_nat.cpp ${PARTY_LINK_SOURCES}
    shim/party/party_rdv.cpp shim/party/party_netpath.cpp shim/net/party_route.cpp
    shim/net/party_udp.cpp shim/net/net_stun.cpp shim/net/netsim.cpp
    third_party/monocypher/monocypher.c)

target_compile_options(party-nat-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-nat-test PRIVATE shim)

set_target_properties(party-nat-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-collision-test EXCLUDE_FROM_ALL ../tests/test_party_collision.cpp)
target_include_directories(party-collision-test PRIVATE shim)
target_compile_options(party-collision-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-collision-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-flow-test EXCLUDE_FROM_ALL ../tests/test_party_flow.cpp shim/party/party_flow.cpp shim/net/json.cpp)

target_compile_options(party-flow-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-flow-test PRIVATE shim)

set_target_properties(party-flow-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-start-test EXCLUDE_FROM_ALL ../tests/test_party_start.cpp shim/party/party_start.cpp)

target_compile_options(party-start-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-start-test PRIVATE shim)

set_target_properties(party-start-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-dsummon-test EXCLUDE_FROM_ALL ../tests/test_party_dsummon.cpp shim/party/party_dsummon.cpp)

target_compile_options(party-dsummon-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-dsummon-test PRIVATE shim)

set_target_properties(party-dsummon-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-newgame-test EXCLUDE_FROM_ALL ../tests/test_party_newgame.cpp shim/party/test_newgame.cpp)

target_compile_definitions(party-newgame-test PRIVATE BB_TEST_NEWGAME_NO_GAME)

target_compile_options(party-newgame-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-newgame-test PRIVATE shim)

set_target_properties(party-newgame-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-watchdog-test EXCLUDE_FROM_ALL ../tests/test_party_watchdog.cpp shim/party/party_watchdog.cpp)

target_compile_options(party-watchdog-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-watchdog-test PRIVATE shim)

set_target_properties(party-watchdog-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-log-test EXCLUDE_FROM_ALL ../tests/test_party_log.cpp shim/party/party_log.cpp
    shim/party/party_async_io.cpp)

target_compile_options(party-log-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-log-test PRIVATE shim)

set_target_properties(party-log-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# A side file whose replacement fails is left as it was (src/replace_file.h, party_async_io.cpp's Replace).
add_executable(replace-file-test EXCLUDE_FROM_ALL ../tests/test_replace_file.cpp shim/party/party_async_io.cpp)
target_compile_options(replace-file-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(replace-file-test PRIVATE shim)
set_target_properties(replace-file-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-env-test EXCLUDE_FROM_ALL ../tests/test_party_env.cpp)

target_compile_options(party-env-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

set_target_properties(party-env-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-stick-test EXCLUDE_FROM_ALL ../tests/test_party_stick.cpp)

target_compile_options(party-stick-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-stick-test PRIVATE shim)

set_target_properties(party-stick-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-spectate-test EXCLUDE_FROM_ALL ../tests/test_party_spectate.cpp)

target_compile_options(party-spectate-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-spectate-test PRIVATE shim)

set_target_properties(party-spectate-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-spectator-hide-test EXCLUDE_FROM_ALL ../tests/test_party_spectator_hide.cpp)

target_compile_options(party-spectator-hide-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-spectator-hide-test PRIVATE shim)

set_target_properties(party-spectator-hide-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-gather-test EXCLUDE_FROM_ALL ../tests/test_party_gather.cpp)
target_compile_options(party-gather-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-gather-test PRIVATE shim)
set_target_properties(party-gather-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-remote-show-test EXCLUDE_FROM_ALL ../tests/test_party_remote_show.cpp)
target_compile_options(party-remote-show-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-remote-show-test PRIVATE shim)
set_target_properties(party-remote-show-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-npc-mirror-test EXCLUDE_FROM_ALL ../tests/test_party_npc_mirror.cpp)
target_compile_options(party-npc-mirror-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-npc-mirror-test PRIVATE shim)
set_target_properties(party-npc-mirror-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# 0.7.3 lamp travel voting (party_vote_rules.h). ninja -C out/gpu party-vote-test
add_executable(party-vote-test EXCLUDE_FROM_ALL ../tests/test_party_vote.cpp)
target_compile_options(party-vote-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-vote-test PRIVATE shim)
set_target_properties(party-vote-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# NPC hunter fights with the whole party (party_npcfight_rules.h, header only). ninja -C out/gpu party-npcfight-test
add_executable(party-npcfight-test EXCLUDE_FROM_ALL ../tests/test_party_npcfight.cpp)
target_compile_options(party-npcfight-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-npcfight-test PRIVATE shim)
set_target_properties(party-npcfight-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# 0.7.3 "Anyone can be abducted" (party_kidnap_rules.h, header only). ninja -C out/gpu party-kidnap-test
add_executable(party-kidnap-test EXCLUDE_FROM_ALL ../tests/test_party_kidnap.cpp)
target_compile_options(party-kidnap-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-kidnap-test PRIVATE shim)
set_target_properties(party-kidnap-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# 0.7.5 guests' blows in the host's damage records (party_npchit_rules.h, header only).
# ninja -C out/gpu party-npchit-test
add_executable(party-npchit-test EXCLUDE_FROM_ALL ../tests/test_party_npchit.cpp)
target_compile_options(party-npchit-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-npchit-test PRIVATE shim)
set_target_properties(party-npchit-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-death-rules-test EXCLUDE_FROM_ALL ../tests/test_party_death_rules.cpp)

target_compile_options(party-death-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-death-rules-test PRIVATE shim)

set_target_properties(party-death-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# Split travel notice text + rate limit (party_split_notice.h; visy 0.7.4).
add_executable(party-split-notice-test EXCLUDE_FROM_ALL ../tests/test_party_split_notice.cpp)
target_compile_options(party-split-notice-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-split-notice-test PRIVATE shim)
set_target_properties(party-split-notice-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-guestvals-test EXCLUDE_FROM_ALL ../tests/test_party_guestvals.cpp)

target_compile_options(party-guestvals-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-guestvals-test PRIVATE shim)

set_target_properties(party-guestvals-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-enemy-census-test EXCLUDE_FROM_ALL ../tests/test_party_enemy_census.cpp)

target_compile_options(party-enemy-census-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-enemy-census-test PRIVATE shim)

set_target_properties(party-enemy-census-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-nr-drop-test EXCLUDE_FROM_ALL ../tests/test_party_nr_drop.cpp)

target_compile_options(party-nr-drop-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-nr-drop-test PRIVATE shim)

set_target_properties(party-nr-drop-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-progress-test EXCLUDE_FROM_ALL ../tests/test_party_progress.cpp
    shim/party/party_progress.cpp shim/net/json.cpp)

target_compile_definitions(party-progress-test PRIVATE BB_PARTY_PROGRESS_NO_GAME
    BB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")

target_compile_options(party-progress-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-progress-test PRIVATE shim)

set_target_properties(party-progress-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-desync-test EXCLUDE_FROM_ALL ../tests/test_party_desync.cpp shim/party/party_desync.cpp
    shim/party/party_progress.cpp shim/net/json.cpp)

target_compile_definitions(party-desync-test PRIVATE BB_PARTY_PROGRESS_NO_GAME)

target_compile_options(party-desync-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-desync-test PRIVATE shim)

set_target_properties(party-desync-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-host-harness EXCLUDE_FROM_ALL ../tests/party_host_harness.cpp ${PARTY_NET_SOURCES}
    ${PARTY_LINK_SOURCES} third_party/monocypher/monocypher.c)

target_compile_options(party-host-harness PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-host-harness PRIVATE shim shim/net ..)

set_target_properties(party-host-harness PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-status-test EXCLUDE_FROM_ALL ../tests/test_party_status.cpp shim/party/party_status.cpp)

target_compile_options(party-status-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-status-test PRIVATE shim)

set_target_properties(party-status-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# Connection warnings (shim/party/party_connwarn.cpp): firewall rule classification, thresholds, seam.
add_executable(party-connwarn-test EXCLUDE_FROM_ALL ../tests/test_party_connwarn.cpp shim/party/party_connwarn.cpp
    shim/party/party_status.cpp)
target_compile_options(party-connwarn-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-connwarn-test PRIVATE shim)
set_target_properties(party-connwarn-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# Chalice Dungeon progress brought home (party_chalice_merge.h). ninja -C out/gpu party-chalice-merge-test
add_executable(party-chalice-merge-test EXCLUDE_FROM_ALL ../tests/test_party_chalice_merge.cpp)
target_compile_options(party-chalice-merge-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-chalice-merge-test PRIVATE shim)
set_target_properties(party-chalice-merge-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-soak EXCLUDE_FROM_ALL ../tests/party_soak.cpp ${PARTY_NET_SOURCES} ${PARTY_LINK_SOURCES}
    third_party/monocypher/monocypher.c)

target_compile_options(party-soak PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-soak PRIVATE shim/net shim ..)

set_target_properties(party-soak PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)


add_executable(party-balance-test EXCLUDE_FROM_ALL ../tests/test_party_balance.cpp shim/party/party_balance_rules.cpp
    shim/net/json.cpp)

target_compile_options(party-balance-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-balance-test PRIVATE shim)

set_target_properties(party-balance-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-pvp-test EXCLUDE_FROM_ALL ../tests/test_party_pvp.cpp shim/party/party_balance_rules.cpp
    shim/net/json.cpp)

target_compile_options(party-pvp-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-pvp-test PRIVATE shim)

set_target_properties(party-pvp-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-hud-test EXCLUDE_FROM_ALL ../tests/test_party_hud.cpp shim/party/party_hud.cpp
    ${PARTY_LINK_SOURCES} shim/net/net_stun.cpp shim/net/netsim.cpp third_party/monocypher/monocypher.c)

target_compile_options(party-hud-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-hud-test PRIVATE shim)

set_target_properties(party-hud-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-status-bridge-test EXCLUDE_FROM_ALL ../tests/test_party_status_bridge.cpp
    shim/party/party_status_bridge.cpp shim/party/party_status.cpp shim/party/party_async_io.cpp
    ${PARTY_LINK_SOURCES} shim/net/net_stun.cpp shim/net/netsim.cpp third_party/monocypher/monocypher.c)

target_compile_definitions(party-status-bridge-test PRIVATE BB_PARTY_BRIDGE_NO_GAME)

target_compile_options(party-status-bridge-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-status-bridge-test PRIVATE shim)

set_target_properties(party-status-bridge-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-travel-test EXCLUDE_FROM_ALL ../tests/test_party_travel.cpp shim/party/party_travel.cpp
    shim/party/party_chalice.cpp shim/net/json.cpp)

target_compile_definitions(party-travel-test PRIVATE BB_PARTY_TRAVEL_NO_GAME BB_PARTY_CHALICE_NO_GAME)

target_compile_options(party-travel-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-travel-test PRIVATE shim)

set_target_properties(party-travel-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-story-test EXCLUDE_FROM_ALL ../tests/test_party_story.cpp shim/party/party_story.cpp
    shim/net/json.cpp)

target_compile_definitions(party-story-test PRIVATE BB_PARTY_STORY_NO_GAME)

target_compile_options(party-story-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-story-test PRIVATE shim)

set_target_properties(party-story-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-items-test EXCLUDE_FROM_ALL ../tests/test_party_items.cpp shim/party/party_items.cpp
    shim/net/json.cpp)

target_compile_definitions(party-items-test PRIVATE BB_PARTY_ITEMS_NO_GAME)

target_compile_options(party-items-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-items-test PRIVATE shim)

set_target_properties(party-items-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-phantom-test EXCLUDE_FROM_ALL ../tests/test_party_phantom.cpp shim/party/party_phantom.cpp
    shim/party/party_travel.cpp shim/net/json.cpp)

target_compile_definitions(party-phantom-test PRIVATE BB_PARTY_PHANTOM_NO_GAME BB_PARTY_TRAVEL_NO_GAME)

target_compile_options(party-phantom-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-phantom-test PRIVATE shim)

set_target_properties(party-phantom-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-guestsvc-test EXCLUDE_FROM_ALL ../tests/test_party_guestsvc.cpp shim/party/party_guestsvc.cpp
    shim/party/party_phantom.cpp shim/party/party_travel.cpp shim/net/json.cpp)

target_compile_definitions(party-guestsvc-test PRIVATE BB_PARTY_GUESTSVC_NO_GAME BB_PARTY_PHANTOM_NO_GAME
    BB_PARTY_TRAVEL_NO_GAME)

target_compile_options(party-guestsvc-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-guestsvc-test PRIVATE shim)

set_target_properties(party-guestsvc-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-worldact-test EXCLUDE_FROM_ALL ../tests/test_party_worldact.cpp shim/party/party_worldact.cpp
    shim/party/party_progress.cpp shim/net/json.cpp)

target_compile_definitions(party-worldact-test PRIVATE BB_PARTY_WORLDACT_NO_GAME BB_PARTY_PROGRESS_NO_GAME
    BB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")

target_compile_options(party-worldact-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-worldact-test PRIVATE shim)

set_target_properties(party-worldact-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-npctalk-test EXCLUDE_FROM_ALL ../tests/test_party_npctalk.cpp shim/party/party_npctalk.cpp
    shim/net/json.cpp)

target_compile_definitions(party-npctalk-test PRIVATE BB_PARTY_NPCTALK_NO_GAME)

target_compile_options(party-npctalk-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-npctalk-test PRIVATE shim)

set_target_properties(party-npctalk-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-ping-test EXCLUDE_FROM_ALL ../tests/test_party_ping.cpp shim/party/party_ping.cpp
    shim/net/json.cpp)

target_compile_options(party-ping-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-ping-test PRIVATE shim)

set_target_properties(party-ping-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-droproll-test EXCLUDE_FROM_ALL ../tests/test_party_droproll.cpp shim/party/party_droproll.cpp
    shim/net/json.cpp)

target_compile_definitions(party-droproll-test PRIVATE BB_PARTY_DROPROLL_NO_GAME)

target_compile_options(party-droproll-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)

target_include_directories(party-droproll-test PRIVATE shim)

set_target_properties(party-droproll-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_executable(party-fourp-test EXCLUDE_FROM_ALL ../tests/test_party_fourp.cpp shim/party/party_fourp.cpp)

target_compile_definitions(party-fourp-test PRIVATE BB_PARTY_FOURP_NO_GAME)

target_compile_options(party-fourp-test PRIVATE -UNDEBUG -Wall -Wextra)

target_include_directories(party-fourp-test PRIVATE shim)

set_target_properties(party-fourp-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

set(PARTY_FUZZ_SOURCES ../tests/party_fuzz.cpp ${PARTY_NET_SOURCES} ${PARTY_LINK_SOURCES}
    third_party/monocypher/monocypher.c shim/party/party_travel.cpp shim/party/party_story.cpp
    shim/party/party_items.cpp shim/party/party_phantom.cpp shim/party/party_progress.cpp
    shim/party/party_guestsvc.cpp shim/party/party_worldact.cpp shim/party/party_balance_rules.cpp
    shim/party/party_chalice.cpp shim/party/party_droproll.cpp shim/party/party_dsummon.cpp
    shim/party/party_desync.cpp shim/party/party_npctalk.cpp shim/party/party_ping.cpp
    shim/party/party_gestures.cpp shim/party/party_rdv.cpp)
add_executable(party-security-test EXCLUDE_FROM_ALL ${PARTY_FUZZ_SOURCES})
target_compile_definitions(party-security-test PRIVATE PARTY_FUZZ_QUICK
    BB_PARTY_TRAVEL_NO_GAME BB_PARTY_STORY_NO_GAME BB_PARTY_ITEMS_NO_GAME
    BB_PARTY_PHANTOM_NO_GAME BB_PARTY_PROGRESS_NO_GAME BB_PARTY_GUESTSVC_NO_GAME
    BB_PARTY_WORLDACT_NO_GAME BB_PARTY_NPCTALK_NO_GAME BB_PARTY_PING_NO_GAME
    BB_PARTY_CHALICE_NO_GAME BB_PARTY_DROPROLL_NO_GAME BB_PARTY_GESTURES_NO_GAME
    PARTY_FUZZ_REGRESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/fuzz/regressions")
target_include_directories(party-security-test PRIVATE shim shim/net ..)
target_link_libraries(party-security-test PRIVATE ws2_32 iphlpapi ole32 oleaut32)
target_compile_options(party-security-test PRIVATE -UNDEBUG -Wall -Wextra)
set_target_properties(party-security-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Long fuzz runs (not in ctest, not in seamless-tests; scripts/fuzz_party.py and docs/party/fuzzing.md):
# ninja -C out/gpu party-fuzz party-fuzz-ubsan. Same sources as party-security-test without the quick run.
foreach(_fuzz_target party-fuzz party-fuzz-ubsan)
    add_executable(${_fuzz_target} EXCLUDE_FROM_ALL ${PARTY_FUZZ_SOURCES})
    target_compile_definitions(${_fuzz_target} PRIVATE
        BB_PARTY_TRAVEL_NO_GAME BB_PARTY_STORY_NO_GAME BB_PARTY_ITEMS_NO_GAME
        BB_PARTY_PHANTOM_NO_GAME BB_PARTY_PROGRESS_NO_GAME BB_PARTY_GUESTSVC_NO_GAME
        BB_PARTY_WORLDACT_NO_GAME BB_PARTY_NPCTALK_NO_GAME BB_PARTY_PING_NO_GAME
        BB_PARTY_CHALICE_NO_GAME BB_PARTY_DROPROLL_NO_GAME BB_PARTY_GESTURES_NO_GAME
        PARTY_FUZZ_REGRESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/fuzz/regressions")
    target_include_directories(${_fuzz_target} PRIVATE shim shim/net ..)
    target_link_libraries(${_fuzz_target} PRIVATE ws2_32 iphlpapi ole32 oleaut32 synchronization)
    target_compile_options(${_fuzz_target} PRIVATE -UNDEBUG -Wall -Wextra)
    target_link_options(${_fuzz_target} PRIVATE -static-libstdc++)
    set_target_properties(${_fuzz_target} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
endforeach()
target_compile_options(party-fuzz-ubsan PRIVATE -fsanitize=undefined -fsanitize-undefined-trap-on-error
    -D_GLIBCXX_ASSERTIONS -U_LIBCPP_HARDENING_MODE -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG
    -fno-omit-frame-pointer)
target_link_options(party-fuzz-ubsan PRIVATE -fsanitize=undefined -fsanitize-undefined-trap-on-error)
# Party gestures (shim/party/party_gestures.cpp; in bbgpu through SHIM_SOURCES): ids, JSON, the
# owed store and the decision (BB_PARTY_GESTURES_NO_GAME). ninja -C out/gpu party-gestures-test
add_executable(party-gestures-test EXCLUDE_FROM_ALL ../tests/test_party_gestures.cpp shim/party/party_gestures.cpp
    shim/net/json.cpp)
target_compile_definitions(party-gestures-test PRIVATE BB_PARTY_GESTURES_NO_GAME)
target_compile_options(party-gestures-test PRIVATE -UNDEBUG -Wall -Wextra)
target_include_directories(party-gestures-test PRIVATE shim)
set_target_properties(party-gestures-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Lifts in a party: the table and the decisions (party_lift_rules.h). ninja -C out/gpu party-lift-rules-test
add_executable(party-lift-rules-test EXCLUDE_FROM_ALL ../tests/test_party_lift_rules.cpp)
target_compile_options(party-lift-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-lift-rules-test PRIVATE shim)
set_target_properties(party-lift-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# A player's own world is built with chr type 0 (party_ownworld_rules.h). ninja -C out/gpu party-ownworld-rules-test
add_executable(party-ownworld-rules-test EXCLUDE_FROM_ALL ../tests/test_party_ownworld_rules.cpp)
target_compile_options(party-ownworld-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-ownworld-rules-test PRIVATE shim)
set_target_properties(party-ownworld-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Isz chalice fix: flags 5290/5291 once per load in the own world (party_isz_chalice_rules.h).
add_executable(party-isz-chalice-rules-test EXCLUDE_FROM_ALL ../tests/test_party_isz_chalice_rules.cpp)
target_compile_options(party-isz-chalice-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-isz-chalice-rules-test PRIVATE shim)
set_target_properties(party-isz-chalice-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# A guest the party keeps where it stands (party_stay_rules.h). ninja -C out/gpu party-stay-rules-test
add_executable(party-stay-rules-test EXCLUDE_FROM_ALL ../tests/test_party_stay_rules.cpp)
target_compile_options(party-stay-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-stay-rules-test PRIVATE shim)
set_target_properties(party-stay-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Companions without the phantom glow (party_glow_rules.h). ninja -C out/gpu party-glow-test
add_executable(party-glow-test EXCLUDE_FROM_ALL ../tests/test_party_glow.cpp)
target_compile_options(party-glow-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-glow-test PRIVATE shim)
set_target_properties(party-glow-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The open party's join rule (party_open_rules.h). ninja -C out/gpu party-open-test
add_executable(party-open-test EXCLUDE_FROM_ALL ../tests/test_party_open.cpp)
target_compile_options(party-open-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-open-test PRIVATE shim)
set_target_properties(party-open-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# "Stay in my world" (party_stayhome_rules.h). ninja -C out/gpu party-stayhome-test
add_executable(party-stayhome-test EXCLUDE_FROM_ALL ../tests/test_party_stayhome.cpp)
target_compile_options(party-stayhome-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-stayhome-test PRIVATE shim)
set_target_properties(party-stayhome-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Splitscreen mode: messages filter, compass-only HUD (party_splitscreen_rules.h). ninja -C out/gpu party-splitscreen-test
add_executable(party-splitscreen-test EXCLUDE_FROM_ALL ../tests/test_party_splitscreen.cpp)
target_compile_options(party-splitscreen-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-splitscreen-test PRIVATE shim)
set_target_properties(party-splitscreen-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Level sync and phantom health (party_levelsync_rules.h). ninja -C out/gpu party-levelsync-test
add_executable(party-levelsync-test EXCLUDE_FROM_ALL ../tests/test_party_levelsync.cpp)
target_compile_options(party-levelsync-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-levelsync-test PRIVATE shim)
set_target_properties(party-levelsync-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Boot watchdog (shim/bbport_boot_watch.h, BB_BOOT_WATCHDOG): the rules. ninja -C out/gpu boot-watch-test
add_executable(boot-watch-test EXCLUDE_FROM_ALL ../tests/test_boot_watch.cpp)
target_compile_options(boot-watch-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(boot-watch-test PRIVATE shim)
set_target_properties(boot-watch-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# C4 rot cleanses (0.7.2, shim/party/party_rot_rules.h, header only) with the rules / party_rot.txt
# fields of party_balance_rules. cmake --build out/gpu --target party-rot-test
add_executable(party-rot-test EXCLUDE_FROM_ALL ../tests/test_party_rot.cpp shim/party/party_balance_rules.cpp
    shim/net/json.cpp)
target_compile_options(party-rot-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-rot-test PRIVATE shim)
set_target_properties(party-rot-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Boss fights after a party load (party_bossfog_rules.h), over every boss fog (party_worldact.cpp).
# cmake --build out/gpu --target party-bossfog-rules-test
add_executable(party-bossfog-rules-test EXCLUDE_FROM_ALL ../tests/test_party_bossfog_rules.cpp
    shim/party/party_worldact.cpp shim/party/party_progress.cpp shim/net/json.cpp)
target_compile_definitions(party-bossfog-rules-test PRIVATE BB_PARTY_WORLDACT_NO_GAME BB_PARTY_PROGRESS_NO_GAME
    BB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_options(party-bossfog-rules-test PRIVATE -UNDEBUG -Wall -Wextra)
target_include_directories(party-bossfog-rules-test PRIVATE shim)
set_target_properties(party-bossfog-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME boot-watch-test COMMAND boot-watch-test)
# Who runs an enemy's AI on a guest's game, the limbo boss target (party_enemyai_rules.h). ninja -C out/gpu party-enemyai-rules-test
add_executable(party-enemyai-rules-test EXCLUDE_FROM_ALL ../tests/test_party_enemyai_rules.cpp)
target_compile_options(party-enemyai-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-enemyai-rules-test PRIVATE shim)
set_target_properties(party-enemyai-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# The party patches win on overlapping bytes (start/party_wins.h). ninja -C out/gpu party-wins-test
add_executable(party-wins-test EXCLUDE_FROM_ALL ../tests/test_party_wins.cpp)
target_compile_options(party-wins-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-wins-test PRIVATE ..)
set_target_properties(party-wins-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# The mods' host-only boss events merged into out/party_host_only.txt (start/host_only.h, scripts/mods.py's rules).
# ninja -C out/gpu start-host-only-test
add_executable(start-host-only-test EXCLUDE_FROM_ALL ../tests/test_start_host_only.cpp)
target_compile_options(start-host-only-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(start-host-only-test PRIVATE ..)
set_target_properties(start-host-only-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME start-host-only-test COMMAND start-host-only-test)

# Jump on L3: the player script's dash-jump test moved to L3, bytecode and text (start/jump_l3.h, header only).
# ninja -C out/gpu jump-l3-test
add_executable(jump-l3-test EXCLUDE_FROM_ALL ../tests/test_jump_l3.cpp)
target_compile_options(jump-l3-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(jump-l3-test PRIVATE ..)
set_target_properties(jump-l3-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME jump-l3-test COMMAND jump-l3-test)

# Nightwatch 0.3.0 mod manifests, feature tables and the hit_effects table (start/features.h,
# shim/party/hit_effects_rules.h). ninja -C out/gpu hit-effects-test
add_executable(hit-effects-test EXCLUDE_FROM_ALL ../tests/test_hit_effects.cpp)
target_compile_options(hit-effects-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(hit-effects-test PRIVATE ..)
set_target_properties(hit-effects-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME hit-effects-test COMMAND hit-effects-test)

# Nightwatch 0.3.0 feature weapon_clip_groups (start/features.h, shim/party/weapon_clip_groups_rules.h).
# ninja -C out/gpu weapon-clip-groups-test
add_executable(weapon-clip-groups-test EXCLUDE_FROM_ALL ../tests/test_weapon_clip_groups.cpp)
target_compile_options(weapon-clip-groups-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(weapon-clip-groups-test PRIVATE ..)
set_target_properties(weapon-clip-groups-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME weapon-clip-groups-test COMMAND weapon-clip-groups-test)

# Nightwatch 0.3.0 feature sounds (start/features.h, shim/party/sounds_rules.h). ninja -C out/gpu sounds-test
add_executable(sounds-test EXCLUDE_FROM_ALL ../tests/test_sounds.cpp)
target_compile_options(sounds-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(sounds-test PRIVATE ..)
set_target_properties(sounds-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME sounds-test COMMAND sounds-test)

# Feature animated_attachments (start/features.h, shim/party/animated_attachments_rules.h).
# ninja -C out/gpu animated-attachments-test
add_executable(animated-attachments-test EXCLUDE_FROM_ALL ../tests/test_animated_attachments.cpp)
target_compile_options(animated-attachments-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(animated-attachments-test PRIVATE ..)
set_target_properties(animated-attachments-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME animated-attachments-test COMMAND animated-attachments-test)

# Navmesh test walker (shim/party/nav_walk.h). ninja -C out/gpu nav-walk-test
add_executable(nav-walk-test EXCLUDE_FROM_ALL ../tests/test_nav_walk.cpp)
target_compile_options(nav-walk-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(nav-walk-test PRIVATE shim)
set_target_properties(nav-walk-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# The Chalice glyph pick list (party_chalice_glyphs.h). ninja -C out/gpu party-chalice-glyphs-test
add_executable(party-chalice-glyphs-test EXCLUDE_FROM_ALL ../tests/test_party_chalice_glyphs.cpp shim/net/json.cpp)
target_compile_options(party-chalice-glyphs-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-chalice-glyphs-test PRIVATE shim)
set_target_properties(party-chalice-glyphs-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Community Chalice glyph list (visy 0.8.1): cache parser, record to FormData (party_chalice_glyphdb.h). ninja -C out/gpu party-chalice-glyphdb-test
add_executable(party-chalice-glyphdb-test EXCLUDE_FROM_ALL ../tests/test_party_chalice_glyphdb.cpp shim/net/json.cpp)
target_compile_options(party-chalice-glyphdb-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-chalice-glyphdb-test PRIVATE shim)
set_target_properties(party-chalice-glyphdb-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# visy 0.8.1 loading speed-up rules (bbport_load_policy.h: load threads, faster fades). ninja -C out/gpu load-policy-test
add_executable(load-policy-test EXCLUDE_FROM_ALL ../tests/test_load_policy.cpp)
target_compile_options(load-policy-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(load-policy-test PRIVATE shim)
set_target_properties(load-policy-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME load-policy-test COMMAND load-policy-test)

# Party text chat (visy 0.7.8, shim/party/party_chat.cpp): sanitising, EVENT party_chat JSON, rate limits, word masking.
add_executable(party-chat-test EXCLUDE_FROM_ALL ../tests/test_party_chat.cpp shim/party/party_chat.cpp
    shim/party/name_filter.cpp shim/net/json.cpp)
target_compile_options(party-chat-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-chat-test PRIVATE shim)
set_target_properties(party-chat-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Invasions into open public games (visy 0.7.8, party_invade_rules.h). ninja -C out/gpu party-invade-test
add_executable(party-invade-test EXCLUDE_FROM_ALL ../tests/test_party_invade.cpp)
target_compile_options(party-invade-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-invade-test PRIVATE shim)
set_target_properties(party-invade-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Give items to a party member (visy 0.7.8, party_give_rules.h). ninja -C out/gpu party-give-test
add_executable(party-give-test EXCLUDE_FROM_ALL ../tests/test_party_give.cpp)
target_compile_options(party-give-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-give-test PRIVATE shim)
set_target_properties(party-give-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Auto-hide HUD rules (visy 0.7.8, shim/party/auto_hud_rules.h, header only). ninja -C out/gpu auto-hud-test
add_executable(auto-hud-test EXCLUDE_FROM_ALL ../tests/test_auto_hud.cpp)
target_compile_options(auto-hud-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(auto-hud-test PRIVATE shim)
set_target_properties(auto-hud-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME auto-hud-test COMMAND auto-hud-test)
# Area check rules (shim/area_check_rules.h, header only). ninja -C out/gpu area-check-test
add_executable(area-check-test EXCLUDE_FROM_ALL ../tests/test_area_check.cpp)
target_compile_options(area-check-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(area-check-test PRIVATE shim)
set_target_properties(area-check-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME area-check-test COMMAND area-check-test)
# Party tables derived from the player's game files in C++ (visy 0.7.9, shim/gamedata/, in bbgpu through
# SHIM_SOURCES). party-tables-cli compares with scripts/partydata/oracle.py; gamedata-test builds synthetic
# DCX / BND4 / PARAM / EMEVD / MSB data; party-gamedata-test is the cache parser (party_gamedata.h).
file(GLOB GAMEDATA_SOURCES CONFIGURE_DEPENDS shim/gamedata/*.cpp)
add_executable(party-tables-cli EXCLUDE_FROM_ALL ../tests/party_tables_cli.cpp ${GAMEDATA_SOURCES})
target_compile_options(party-tables-cli PRIVATE -Wall -Wextra)  # no -Werror: our miniz is fetched (not a system header)
target_include_directories(party-tables-cli PRIVATE shim shim/party)
target_link_libraries(party-tables-cli PRIVATE miniz::miniz)
add_executable(gamedata-test EXCLUDE_FROM_ALL ../tests/test_gamedata.cpp ${GAMEDATA_SOURCES})
target_compile_options(gamedata-test PRIVATE -UNDEBUG -Wall -Wextra)  # no -Werror: our miniz is fetched (not a system header)
target_include_directories(gamedata-test PRIVATE shim shim/party)
target_link_libraries(gamedata-test PRIVATE miniz::miniz)
set_target_properties(gamedata-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME gamedata-test COMMAND gamedata-test)
add_executable(party-gamedata-test EXCLUDE_FROM_ALL ../tests/test_party_gamedata.cpp)
target_compile_options(party-gamedata-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-gamedata-test PRIVATE shim)
set_target_properties(party-gamedata-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# visy 0.8.3: cheat watch (report only), CLS_AMG #7. His target party-cheat-watch-test.
add_executable(party-cheat-watch-test EXCLUDE_FROM_ALL ../tests/test_party_cheat_watch.cpp)
target_compile_options(party-cheat-watch-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-cheat-watch-test PRIVATE shim)
set_target_properties(party-cheat-watch-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# visy 0.8.3: B2's peer event ops and which role may receive them (shim/party/party_b2_ops.h). His party-b2-ops-test.
add_executable(party-b2-ops-test EXCLUDE_FROM_ALL ../tests/test_party_b2_ops.cpp)
target_include_directories(party-b2-ops-test PRIVATE shim)
target_compile_options(party-b2-ops-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-b2-ops-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The party port's game-datagram gate (shim/net/party_game_admit.h; CLS_AMG's packet admission #1). His target
# game-admit-test; the name here is the `online` branch's.
add_executable(party-game-admit-test EXCLUDE_FROM_ALL ../tests/test_game_admit.cpp)
target_include_directories(party-game-admit-test PRIVATE shim)
target_compile_options(party-game-admit-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-game-admit-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# visy 0.8.3 (wetnurse083): boss fight effects the whole party carries (party_fightfx_rules.h). His party-fightfx-test.
add_executable(party-fightfx-test EXCLUDE_FROM_ALL ../tests/test_party_fightfx.cpp)
target_compile_options(party-fightfx-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(party-fightfx-test PRIVATE shim)
set_target_properties(party-fightfx-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# visy 0.8.3: the co-op hook site table (shim/party/coop_sites.h, patches/coop-sites.json) and, with BB_TEST_EBOOT,
# the game. ninja -C out/gpu coop-sites-test
add_executable(coop-sites-test EXCLUDE_FROM_ALL ../tests/test_coop_sites.cpp)
target_include_directories(coop-sites-test PRIVATE shim)
target_compile_definitions(coop-sites-test PRIVATE COOP_SITES_JSON="${CMAKE_CURRENT_SOURCE_DIR}/../patches/coop-sites.json")
target_compile_options(coop-sites-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(coop-sites-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME coop-sites-test COMMAND coop-sites-test)
# visy 0.8.3 (absol083): Absolution rules (shim/party/absolution_rules.h, header only). ninja -C out/gpu absolution-test
add_executable(absolution-test EXCLUDE_FROM_ALL ../tests/test_absolution.cpp)
target_compile_options(absolution-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(absolution-test PRIVATE shim)
set_target_properties(absolution-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME absolution-test COMMAND absolution-test)

# The IPv6 address a party code carries (shim/net/party_ipv6_pick.h).
add_executable(party-ipv6-pick-test EXCLUDE_FROM_ALL ../tests/test_ipv6_pick.cpp)
target_include_directories(party-ipv6-pick-test PRIVATE shim)
target_compile_options(party-ipv6-pick-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-ipv6-pick-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# The source address of the party port's IPv6 datagrams (shim/net/party_ipv6_send.h), over this PC's own global
# addresses; passes as skipped on a PC without one.
add_executable(party-ipv6-send-test EXCLUDE_FROM_ALL ../tests/test_ipv6_send.cpp)
target_include_directories(party-ipv6-send-test PRIVATE shim)
target_compile_options(party-ipv6-send-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-ipv6-send-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# Online features: the launcher's in-game questions and the request file (shim/party/online_ask_rules.h).
add_executable(party-online-ask-test EXCLUDE_FROM_ALL ../tests/test_online_ask.cpp shim/party/online_friends.cpp
    shim/party/online_ask_queue.cpp shim/net/json.cpp)
target_include_directories(party-online-ask-test PRIVATE shim)
target_compile_options(party-online-ask-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-online-ask-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The launcher -> game command file: numbered, claimed, acknowledged (shim/party/online_commands_rules.h, review T2).
add_executable(party-online-commands-test EXCLUDE_FROM_ALL ../tests/test_online_commands.cpp shim/party/online_commands_rules.cpp
    shim/net/json.cpp)
target_include_directories(party-online-commands-test PRIVATE shim)
target_compile_options(party-online-commands-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-online-commands-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# Nightwatch: the relay of last resort, the game's side (shim/net/party_srelay.h over a fake relay with the party's own
# crypto; shim/party/online_relay_rules.h).
add_executable(party-srelay-test EXCLUDE_FROM_ALL ../tests/test_server_relay.cpp shim/net/party_srelay.cpp
    shim/net/party_route.cpp shim/party/online_relay_rules.cpp shim/party/party_crypto.cpp third_party/monocypher/monocypher.c)
target_include_directories(party-srelay-test PRIVATE shim)
target_compile_options(party-srelay-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-srelay-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The verdict of a failed direct join (shim/party/online_verdict_rules.h, header only) and the in-game question gate.
add_executable(party-online-verdict-test EXCLUDE_FROM_ALL ../tests/test_online_verdict.cpp)
target_include_directories(party-online-verdict-test PRIVATE shim)
target_compile_options(party-online-verdict-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-online-verdict-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The title while a sign-in runs: the Cross hold and the game's request timer (shim/party/title_rules.h, header only).
add_executable(party-title-rules-test EXCLUDE_FROM_ALL ../tests/test_title_rules.cpp)
target_include_directories(party-title-rules-test PRIVATE shim)
target_compile_options(party-title-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-title-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# The party port is never the port the launcher's Join list listens on (shim/net/party_port_rules.h).
add_executable(party-port-rules-test EXCLUDE_FROM_ALL ../tests/test_party_port_rules.cpp)
target_include_directories(party-port-rules-test PRIVATE shim shim/net)
target_compile_options(party-port-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-port-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

# UPnP port mapping, the text side (shim/party/upnp_rules.h): SSDP, URLs, HTTP, the description, SOAP.
add_executable(party-upnp-rules-test EXCLUDE_FROM_ALL ../tests/test_upnp_rules.cpp shim/party/upnp_rules.cpp)
target_include_directories(party-upnp-rules-test PRIVATE shim)
target_compile_options(party-upnp-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(party-upnp-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The same against the network's real router (maps a test port for a few seconds): run by hand, not a ctest.
add_executable(upnp-live-check EXCLUDE_FROM_ALL ../tests/upnp_live_check.cpp shim/party/upnp_win.cpp
    shim/party/upnp_rules.cpp shim/party/party_code.cpp shim/party/party_crypto.cpp third_party/monocypher/monocypher.c)
target_include_directories(upnp-live-check PRIVATE shim)
target_compile_options(upnp-live-check PRIVATE -UNDEBUG -Wall -Wextra)
target_link_libraries(upnp-live-check PRIVATE ws2_32 iphlpapi crypt32 synchronization)
set_target_properties(upnp-live-check PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

get_property(all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(party_tests)
foreach(target IN LISTS all_targets)
    if(target MATCHES "^party-.*-test$")
        target_link_libraries(${target} PRIVATE ws2_32 iphlpapi ole32 oleaut32 crypt32 synchronization)
        list(APPEND party_tests ${target})
        add_test(NAME ${target} COMMAND ${target})
    endif()
endforeach()
# Every member through add_dependencies, not DEPENDS: the check at the end of this file reads that list.
add_custom_target(seamless-tests)
add_dependencies(seamless-tests ${party_tests} party-soak party-host-harness auto-hud-test area-check-test gamedata-test)
add_dependencies(seamless-tests boot-watch-test start-host-only-test jump-l3-test hit-effects-test weapon-clip-groups-test sounds-test animated-attachments-test)

target_link_libraries(party-soak PRIVATE ws2_32 iphlpapi ole32 oleaut32 crypt32 synchronization winmm)
target_link_libraries(party-host-harness PRIVATE ws2_32 iphlpapi ole32 oleaut32 crypt32 synchronization winmm)
# The allocation counter overrides new/delete; keep libc++ allocations in the same module.
target_link_options(party-security-test PRIVATE -static-libstdc++)

# Save commit (src/runtime_savecommit.c): background commit of a closed save file, ordering and kills.
# Log drain (visy 4b0a8c39; src/runtime_logdrain.c, in bb-probe through build.sh's src/runtime*.c): the game's log
# output through a background thread. ninja -C out/gpu logdrain-test
add_executable(logdrain-test EXCLUDE_FROM_ALL ../tests/test_logdrain.c ../src/runtime_logdrain.c ../src/runtime_ipmask.c)
target_compile_options(logdrain-test PRIVATE -UNDEBUG -Wall -Wextra)
target_include_directories(logdrain-test PRIVATE ../src)
set_target_properties(logdrain-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_executable(savecommit-test EXCLUDE_FROM_ALL ../tests/test_savecommit.c ../src/runtime_savecommit.c ../src/win32_compat.c)
target_compile_options(savecommit-test PRIVATE -UNDEBUG -Wall -Wextra)
target_include_directories(savecommit-test PRIVATE ../src)
target_link_libraries(savecommit-test PRIVATE ws2_32 bcrypt winpthread)
set_target_properties(savecommit-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_dependencies(seamless-tests savecommit-test nav-walk-test logdrain-test load-policy-test coop-sites-test absolution-test)
add_test(NAME nav-walk-test COMMAND nav-walk-test)

add_executable(save-policy-test EXCLUDE_FROM_ALL ../tests/test_save_policy.c ../src/runtime_savepolicy.c)
target_include_directories(save-policy-test PRIVATE ../src)
target_compile_options(save-policy-test PRIVATE -UNDEBUG)
add_test(NAME save-policy-test COMMAND save-policy-test)
add_dependencies(seamless-tests save-policy-test)
target_link_libraries(save-policy-test PRIVATE winpthread)

# The save's description, icon and save memory when a write fails (src/runtime_savedata.c).
add_executable(save-metadata-test EXCLUDE_FROM_ALL ../tests/test_save_metadata.c ../src/win32_compat.c ../src/runtime_savecommit.c)
target_include_directories(save-metadata-test PRIVATE ../src ..)
target_compile_options(save-metadata-test PRIVATE -UNDEBUG)
target_compile_definitions(save-metadata-test PRIVATE _WIN32_WINNT=0x0A00)
target_link_libraries(save-metadata-test PRIVATE winpthread ws2_32)
add_test(NAME save-metadata-test COMMAND save-metadata-test)
add_dependencies(seamless-tests save-metadata-test)

add_executable(atomic-save-test EXCLUDE_FROM_ALL ../tests/test_atomic_save.c ../src/win32_compat.c ../src/runtime_savecommit.c)
target_include_directories(atomic-save-test PRIVATE ../src ..)
target_compile_options(atomic-save-test PRIVATE -UNDEBUG)
target_link_libraries(atomic-save-test PRIVATE winpthread)
target_compile_definitions(atomic-save-test PRIVATE _WIN32_WINNT=0x0A00)
target_link_libraries(atomic-save-test PRIVATE ws2_32)
add_test(NAME atomic-save-test COMMAND atomic-save-test)
add_dependencies(seamless-tests atomic-save-test)
set_tests_properties(party-link-test PROPERTIES TIMEOUT 180)
set_tests_properties(party-security-test PROPERTIES TIMEOUT 90)

add_executable(seamless-launcher-test EXCLUDE_FROM_ALL ../tests/test_seamless_launcher.cpp shim/seamless_launcher.cpp shim/party/party_status.cpp shim/party/online_ask_queue.cpp shim/party/online_commands_rules.cpp shim/net/json.cpp)
target_include_directories(seamless-launcher-test PRIVATE shim)
target_compile_options(seamless-launcher-test PRIVATE -UNDEBUG)
add_test(NAME seamless-launcher-test COMMAND seamless-launcher-test)
add_dependencies(seamless-tests seamless-launcher-test)

add_executable(game-menu-rows-test EXCLUDE_FROM_ALL ../tests/test_game_menu_rows.cpp
    shim/bbport_game_menu_pages.cpp shim/party/party_npctalk.cpp shim/party/party_flow_rows.cpp
    shim/bbport_settings.cpp shim/bbport_menu_i18n.cpp shim/party/party_status.cpp shim/party/party_balance_rules.cpp shim/net/json.cpp
    shim/party/online_friends.cpp shim/party/online_ask_queue.cpp)
target_compile_definitions(game-menu-rows-test PRIVATE BB_PARTY_NPCTALK_NO_GAME)
target_compile_options(game-menu-rows-test PRIVATE -UNDEBUG)
target_include_directories(game-menu-rows-test PRIVATE .. shim)
set_target_properties(game-menu-rows-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME game-menu-rows-test COMMAND game-menu-rows-test)
add_dependencies(seamless-tests game-menu-rows-test)
# The port's pages in the game's System menu (shim/bbport_game_menu_pages.cpp): limits, settings, party buttons.
add_executable(game-menu-pages-test EXCLUDE_FROM_ALL ../tests/test_game_menu_pages.cpp
    shim/bbport_game_menu_pages.cpp shim/party/party_npctalk.cpp
    shim/bbport_settings.cpp shim/bbport_menu_i18n.cpp shim/party/party_status.cpp shim/party/party_balance_rules.cpp shim/net/json.cpp
    shim/party/online_friends.cpp shim/party/online_ask_queue.cpp)
target_compile_definitions(game-menu-pages-test PRIVATE BB_PARTY_NPCTALK_NO_GAME)
target_compile_options(game-menu-pages-test PRIVATE -UNDEBUG)  # as game-menu-rows-test: our pages file has unused tables
target_include_directories(game-menu-pages-test PRIVATE .. shim)
set_target_properties(game-menu-pages-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME game-menu-pages-test COMMAND game-menu-pages-test)
add_dependencies(seamless-tests game-menu-pages-test)

# The on-screen keyboards' layouts and d-pad moves (the glyph browser's search, the Contract screen's name).
add_executable(osk-test EXCLUDE_FROM_ALL ../tests/test_osk.cpp shim/bbport_osk.cpp)
target_compile_options(osk-test PRIVATE -UNDEBUG)
target_include_directories(osk-test PRIVATE shim)
add_test(NAME osk-test COMMAND osk-test)
add_dependencies(seamless-tests osk-test)

# Low host memory with Windows refusing commits (src/win32_memory.c).
if (WIN32)
    add_executable(win32-memory-test EXCLUDE_FROM_ALL ../tests/test_win32_memory.c ../src/win32_memory.c ../src/runtime_logdrain.c
        ../src/runtime_ipmask.c)
    target_include_directories(win32-memory-test PRIVATE ../src)
    target_compile_options(win32-memory-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
    set_target_properties(win32-memory-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME win32-memory-test COMMAND win32-memory-test)
    add_dependencies(seamless-tests win32-memory-test)
endif()

# The menu key the player picks (shim/input/menu_key.*, bbport.ini menu_key): which keys are refused, Insert as
# the fallback, saved names, and the key events that open and close the menu. Built with the bindings it asks.
add_executable(menu-key-test EXCLUDE_FROM_ALL ../tests/test_menu_key.cpp shim/input/menu_key.cpp shim/input/bindings.cpp)
target_include_directories(menu-key-test PRIVATE shim)
target_link_libraries(menu-key-test PRIVATE PkgConfig::SDL3)
target_compile_options(menu-key-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(menu-key-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME menu-key-test COMMAND menu-key-test)
add_dependencies(seamless-tests menu-key-test)

# Controller input and remapping (src/runtime_pad.c, pad.<input>= in bbport.ini) through SDL's
# virtual controller: every launcher button and input known, every PS4 button remapped at once.
# build.sh --test builds the same file; this one runs on Windows too.
add_executable(pad-test EXCLUDE_FROM_ALL ../tests/test_pad.c)
target_include_directories(pad-test PRIVATE .. ../src)
target_link_libraries(pad-test PRIVATE PkgConfig::SDL3 Threads::Threads)
target_compile_options(pad-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(pad-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME pad-test COMMAND pad-test)
add_dependencies(seamless-tests pad-test)

# Input handed back when the settings menu or the map closes (gpu/shim/input/overlay_hold.h, header only, from
# Lantern a4b92fcc6): only the buttons held at the close wait, for 500 ms at most; a mouse release over the overlay
# counts. The _MUTANTS build runs the suite unmutated, then against broken copies of each rule.
add_executable(overlay-hold-test EXCLUDE_FROM_ALL ../tests/test_overlay_hold.cpp)
target_include_directories(overlay-hold-test PRIVATE ..)
target_compile_options(overlay-hold-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_compile_definitions(overlay-hold-test PRIVATE LANTERN_OVERLAY_HOLD_MUTANTS)
add_test(NAME overlay-hold-test COMMAND overlay-hold-test)
add_dependencies(seamless-tests overlay-hold-test)
# Dodge / Backstep / Sprint on keys and controller buttons of their own, made from Circle
# (shim/input/pad_actions_rules.h; Lantern 0.9.41 / 0.9.43 host_bindings_dodge).
add_executable(pad-actions-rules-test EXCLUDE_FROM_ALL ../tests/test_pad_actions_rules.cpp)
target_include_directories(pad-actions-rules-test PRIVATE shim)
target_compile_options(pad-actions-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME pad-actions-rules-test COMMAND pad-actions-rules-test)
add_dependencies(seamless-tests pad-actions-rules-test)

# Quick item and personal effect keys: one request per press, Square's tap, the game's menu test
# (shim/input/item_keys_rules.h).
add_executable(item-keys-rules-test EXCLUDE_FROM_ALL ../tests/test_item_keys_rules.cpp)
target_include_directories(item-keys-rules-test PRIVATE shim)
target_compile_options(item-keys-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME item-keys-rules-test COMMAND item-keys-rules-test)
add_dependencies(seamless-tests item-keys-rules-test)

# visy builds everything with WIN32_LEAN_AND_MEAN: without it <windows.h> brings in winsock, whose
# h_addr macro breaks shim/net/party_route.cpp (Router::Client::h_addr, 0.7.1). The test targets
# compiling it get the define here.
get_property(_seamless_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_target IN LISTS _seamless_targets)
    get_target_property(_sources ${_target} SOURCES)
    if(NOT _target STREQUAL "bbgpu" AND "${_sources}" MATCHES "party_route\.cpp")
        target_compile_definitions(${_target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    endif()
endforeach()

# The in-game map page's rules (area per game map, zoom): gpu/shim/map/map_page_rules.h.
add_executable(map-page-test EXCLUDE_FROM_ALL ../tests/test_map_page.cpp)
target_include_directories(map-page-test PRIVATE shim)
target_compile_options(map-page-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME map-page-test COMMAND map-page-test)
add_dependencies(seamless-tests map-page-test)

# Direct lamp travel's and the map's travel rules: gpu/shim/party/lamp_travel_rules.h.
add_executable(lamp-travel-test EXCLUDE_FROM_ALL ../tests/test_lamp_travel.cpp)
target_include_directories(lamp-travel-test PRIVATE shim)
target_compile_options(lamp-travel-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME lamp-travel-test COMMAND lamp-travel-test)
add_dependencies(seamless-tests lamp-travel-test)

# The texture collector's marks, levels and per-frame quota (texture_cache/gc_policy.h; visy 90a18103).
add_executable(gc-policy-test EXCLUDE_FROM_ALL ../tests/test_gc_policy.cpp)
target_include_directories(gc-policy-test PRIVATE ..)
target_compile_options(gc-policy-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME gc-policy-test COMMAND gc-policy-test)
add_dependencies(seamless-tests gc-policy-test)

# A texture view's range clamped to the image it resolved to (texture_cache/view_clamp.h; Supermedo d259c2f59).
add_executable(view-clamp-test EXCLUDE_FROM_ALL ../tests/test_view_clamp.cpp)
target_include_directories(view-clamp-test PRIVATE ..)
target_compile_options(view-clamp-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME view-clamp-test COMMAND view-clamp-test)
add_dependencies(seamless-tests view-clamp-test)

# How much of the staging rings is made at startup (renderer_vulkan/staging_prewarm.h; Supermedo 4c59e6304).
add_executable(staging-prewarm-test EXCLUDE_FROM_ALL ../tests/test_staging_prewarm.cpp)
target_include_directories(staging-prewarm-test PRIVATE ..)
target_compile_options(staging-prewarm-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME staging-prewarm-test COMMAND staging-prewarm-test)
add_dependencies(seamless-tests staging-prewarm-test)

# Which texture uploads go ahead of the frame's commands (renderer_vulkan/front_upload_rule.h,
# BB_FRONT_UPLOADS; after Supermedo 4c59e6304).
add_executable(front-upload-rule-test EXCLUDE_FROM_ALL ../tests/test_front_upload_rule.cpp)
target_include_directories(front-upload-rule-test PRIVATE ..)
target_compile_options(front-upload-rule-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME front-upload-rule-test COMMAND front-upload-rule-test)
add_dependencies(seamless-tests front-upload-rule-test)

# When an arena block may change its backing without emptying the GPU (buffer_cache/bind_pace_rules.h,
# BB_BIND_PACE).
add_executable(bind-pace-rules-test EXCLUDE_FROM_ALL ../tests/test_bind_pace_rules.cpp)
target_include_directories(bind-pace-rules-test PRIVATE ..)
target_compile_options(bind-pace-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME bind-pace-rules-test COMMAND bind-pace-rules-test)
add_dependencies(seamless-tests bind-pace-rules-test)

# Which cards demote idle VRAM copies with room in VRAM (buffer_cache/vram_idle_rule.h; visy 0.8.2).
add_executable(vram-idle-rule-test EXCLUDE_FROM_ALL ../tests/test_vram_idle_rule.cpp)
target_include_directories(vram-idle-rule-test PRIVATE ..)
target_compile_options(vram-idle-rule-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME vram-idle-rule-test COMMAND vram-idle-rule-test)
add_dependencies(seamless-tests vram-idle-rule-test)

# The texture collector's eviction verdicts (texture_cache/gc_evict_rules.h).
add_executable(gc-evict-rules-test EXCLUDE_FROM_ALL ../tests/test_gc_evict_rules.cpp)
target_include_directories(gc-evict-rules-test PRIVATE ..)
target_compile_options(gc-evict-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME gc-evict-rules-test COMMAND gc-evict-rules-test)
add_dependencies(seamless-tests gc-evict-rules-test)

# Render targets of a layout the game has left (texture_cache/gc_superseded.h).
add_executable(gc-superseded-test EXCLUDE_FROM_ALL ../tests/test_gc_superseded.cpp)
target_include_directories(gc-superseded-test PRIVATE ..)
target_compile_options(gc-superseded-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME gc-superseded-test COMMAND gc-superseded-test)
add_dependencies(seamless-tests gc-superseded-test)

# The WAIT_REG_MEM can-never-pass rule (video_core/amdgpu/wait_reg_mem_logic.h; visy 5d7918142).
add_executable(wait-reg-mem-test EXCLUDE_FROM_ALL ../tests/test_wait_reg_mem.cpp)
target_include_directories(wait-reg-mem-test PRIVATE ..)
target_compile_options(wait-reg-mem-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME wait-reg-mem-test COMMAND wait-reg-mem-test)
add_dependencies(seamless-tests wait-reg-mem-test)

# Offensive-name filter (visy 0.7.8, party/name_filter.cpp): shared vectors with scripts/namefilter.py.
add_executable(name-filter-test EXCLUDE_FROM_ALL ../tests/test_name_filter.cpp shim/party/name_filter.cpp)
target_compile_options(name-filter-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(name-filter-test PRIVATE shim)
set_target_properties(name-filter-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME name-filter-test COMMAND name-filter-test ${CMAKE_CURRENT_SOURCE_DIR}/../tests/name_filter_vectors.txt)
add_dependencies(seamless-tests name-filter-test)

# FPS counter lines and box (shim/engine/vram_line.h, clock_line.h, fps_box.h; Lantern 0.9.44 beta 1) and the frame
# limit options (shim/engine/fps_options.h: custom limit 30..1000, background rate choices).
add_executable(vram-line-test EXCLUDE_FROM_ALL ../tests/test_vram_line.cpp)
target_include_directories(vram-line-test PRIVATE ..)
target_compile_options(vram-line-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME vram-line-test COMMAND vram-line-test)
add_dependencies(seamless-tests vram-line-test)

add_executable(clock-line-test EXCLUDE_FROM_ALL ../tests/test_clock_line.cpp)
target_include_directories(clock-line-test PRIVATE ..)
target_compile_options(clock-line-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME clock-line-test COMMAND clock-line-test)
add_dependencies(seamless-tests clock-line-test)

add_executable(fps-box-test EXCLUDE_FROM_ALL ../tests/test_fps_box.cpp)
target_include_directories(fps-box-test PRIVATE ..)
target_compile_options(fps-box-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME fps-box-test COMMAND fps-box-test)
add_dependencies(seamless-tests fps-box-test)

add_executable(fps-options-test EXCLUDE_FROM_ALL ../tests/test_fps_options.cpp)
target_include_directories(fps-options-test PRIVATE ..)
target_compile_options(fps-options-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME fps-options-test COMMAND fps-options-test)
add_dependencies(seamless-tests fps-options-test)

# Smooth menus' blend (shim/bbport_smooth_menus_rules.h) on a made-up Scaleform render context.
add_executable(smooth-menus-test EXCLUDE_FROM_ALL ../tests/test_smooth_menus.cpp)
target_include_directories(smooth-menus-test PRIVATE shim)
target_compile_options(smooth-menus-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME smooth-menus-test COMMAND smooth-menus-test)
add_dependencies(seamless-tests smooth-menus-test)
# Speed classes of remote characters (shim/engine/remote_speed.cpp, included by the test). ninja -C out/gpu remote-speed-test
add_executable(remote-speed-test EXCLUDE_FROM_ALL ../tests/test_remote_speed.cpp shim/engine/engine_hooks.cpp)
target_include_directories(remote-speed-test PRIVATE .. shim shim/engine)
target_compile_options(remote-speed-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME remote-speed-test COMMAND remote-speed-test)
add_dependencies(seamless-tests remote-speed-test)

# Live FPS clock rules (shim/engine/live_clock_rules.h; target in CMakeLists.txt).
add_test(NAME live-clock-test COMMAND live-clock-test)
add_dependencies(seamless-tests live-clock-test)

# Light zone blends (shim/engine/zone_blend_rules.h; BB_ZONE_BLEND): whole numbers against the game's arithmetic.
add_executable(zone-blend-test EXCLUDE_FROM_ALL ../tests/test_zone_blend.cpp)
target_compile_options(zone-blend-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(zone-blend-test PRIVATE shim/engine)
set_target_properties(zone-blend-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME zone-blend-test COMMAND zone-blend-test)
add_dependencies(seamless-tests zone-blend-test)
# HUD bars at any frame rate (shim/engine/hud_bars_rules.h; BB_HUD_BARS).
add_executable(hud-bars-test EXCLUDE_FROM_ALL ../tests/test_hud_bars.cpp)
target_compile_options(hud-bars-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(hud-bars-test PRIVATE shim/engine)
set_target_properties(hud-bars-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME hud-bars-test COMMAND hud-bars-test)
add_dependencies(seamless-tests hud-bars-test)
# Effect emitters at the 30 FPS pace (shim/engine/effect_pace_rules.h; BB_SFX_PACE).
add_executable(effect-pace-test EXCLUDE_FROM_ALL ../tests/test_effect_pace.cpp)
target_compile_options(effect-pace-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(effect-pace-test PRIVATE shim/engine)
set_target_properties(effect-pace-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME effect-pace-test COMMAND effect-pace-test)
add_dependencies(seamless-tests effect-pace-test)
# Eye adaptation's time a frame (shim/engine/eye_adapt_rules.h, BB_EYE_ADAPT).
add_executable(eye-adapt-test EXCLUDE_FROM_ALL ../tests/test_eye_adapt.cpp)
target_compile_options(eye-adapt-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(eye-adapt-test PRIVATE shim/engine)
add_test(NAME eye-adapt-test COMMAND eye-adapt-test)
add_dependencies(seamless-tests eye-adapt-test)

# Loading screen pace rules (shim/engine/loading_rules.h; BB_LOADING_FPS, idea from Lantern a4b92fcc6).
add_executable(loading-rules-test EXCLUDE_FROM_ALL ../tests/test_loading_rules.cpp)
target_compile_options(loading-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(loading-rules-test PRIVATE shim/engine)
set_target_properties(loading-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME loading-rules-test COMMAND loading-rules-test)
add_dependencies(seamless-tests loading-rules-test)

# bbport.ini reading and writing (shim/bbport_settings.cpp; target in CMakeLists.txt): HDR, Native+,
# frame generation, pad_fresh. It was built here but never registered, so a failure went unseen.
add_test(NAME settings-test COMMAND settings-test)
add_dependencies(seamless-tests settings-test)

# Renderer and engine tests whose targets are in CMakeLists.txt. Until 0.2.9 nothing built or ran them,
# and six had stopped building or passing unseen. The GPU ones make a Vulkan device (label gpu:
# `ctest -LE gpu` leaves them out on a machine without one).
set(bb_engine_tests pipeline-cache-blob-test image-overlap-test pipeline-archive-test motion-history-test
    occlusion-test pipeline-compile-test ui-composition-test srt-walker-test
    upscaler-support-test engine-hooks-test frame-rate-test menu-assets-test ngplus-script-test option-rows-test
    engine-menu-memory-test rebirth-cost-test pc-input-test widescreen-test option-lighting-test motion-target-test)
# They share the GPU, so they run one at a time; motion-shader-test takes ~10 min. scene-resolution,
# taa-shader and camera-motion open Vulkan device 0 and crash when it is gone (a laptop's dGPU off).
# The high-quality motion blur against the game's own on a GPU (Lantern test_motion_blur.cpp).
add_executable(motion-blur-shader-test EXCLUDE_FROM_ALL ../tests/test_motion_blur.cpp)
target_include_directories(motion-blur-shader-test PRIVATE ${SHADER_INCLUDE})
target_compile_options(motion-blur-shader-test PRIVATE -UNDEBUG -Wall -Werror)
target_link_libraries(motion-blur-shader-test PRIVATE Vulkan::Vulkan)
add_dependencies(motion-blur-shader-test host_shaders)
# Every optional lighting pass builds its pipelines on a real device with the validation layer
# listening (effect-pipelines-test); each lighting part adds its rows to the file.
add_executable(effect-pipelines-test EXCLUDE_FROM_ALL ../tests/test_effect_pipelines.cpp)
target_include_directories(effect-pipelines-test PRIVATE ${SHADER_INCLUDE})
target_compile_options(effect-pipelines-test PRIVATE -UNDEBUG -Wall -Werror)
target_link_libraries(effect-pipelines-test PRIVATE Vulkan::Vulkan)
add_dependencies(effect-pipelines-test host_shaders)
# Sun shadow resolve with contact shadows and soft sun shadows (contact_shadow.comp), on the GPU.
add_executable(directional-shadow-test EXCLUDE_FROM_ALL ../tests/test_directional_shadows.cpp)
target_include_directories(directional-shadow-test PRIVATE ${SHADER_INCLUDE})
target_compile_options(directional-shadow-test PRIVATE -UNDEBUG -Wall -Werror)
target_link_libraries(directional-shadow-test PRIVATE Vulkan::Vulkan)
add_dependencies(directional-shadow-test host_shaders)
# Volumetric sunlight and lamp fog (upstream 0.9.43): the lamp fog's light memory (pure), and on a
# GPU the sun colour pass and the lamp fog's two falloffs against a 20000-step reference.
add_executable(lamp-fog-lights-test EXCLUDE_FROM_ALL ../tests/test_lamp_fog_lights.cpp)
target_compile_options(lamp-fog-lights-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(lamp-fog-lights-test PRIVATE ..)
add_test(NAME lamp-fog-lights-test COMMAND lamp-fog-lights-test)
add_dependencies(seamless-tests lamp-fog-lights-test)
foreach(effect_test
        "rt-shadow-test;test_rt_shadows.cpp"
        "point-volumetric-test;test_point_volumetric.cpp"
        "volumetric-tint-test;test_volumetric_tint.cpp")
    list(GET effect_test 0 effect_test_name)
    list(GET effect_test 1 effect_test_source)
    add_executable(${effect_test_name} EXCLUDE_FROM_ALL ../tests/${effect_test_source})
    target_include_directories(${effect_test_name} PRIVATE ${SHADER_INCLUDE})
    target_compile_options(${effect_test_name} PRIVATE -UNDEBUG -Wall -Werror)
    target_link_libraries(${effect_test_name} PRIVATE Vulkan::Vulkan)
    add_dependencies(${effect_test_name} host_shaders)
endforeach()
# visy 0.8.3 (his test of the barrier fix ours has had since 4fc6937c): SharedMemoryBarrierPass, a branch on a
# size-1 workgroup dimension is not divergent. No GPU. ninja -C out/gpu lds-barrier-test
add_executable(lds-barrier-test EXCLUDE_FROM_ALL ../tests/test_lds_barrier.cpp ../tests/test_gpu_runtime_stubs.cpp)
target_include_directories(lds-barrier-test PRIVATE shim shadps4 third_party/gcn/include)
target_link_libraries(lds-barrier-test PRIVATE bbgpu)
if (WIN32)
    target_link_libraries(lds-barrier-test PRIVATE winmm ws2_32 psapi onecore)
endif()
add_test(NAME lds-barrier-test COMMAND lds-barrier-test)
add_dependencies(seamless-tests lds-barrier-test)
# Which stored shader a draw may take (StageSpecialization), and pipeline keys renumbered when a catalog joins a
# cache. No GPU. ninja -C out/gpu shader-records-test
add_executable(shader-records-test EXCLUDE_FROM_ALL ../tests/test_shader_records.cpp ../tests/test_gpu_runtime_stubs.cpp)
target_include_directories(shader-records-test PRIVATE shim shadps4 third_party/gcn/include)
target_link_libraries(shader-records-test PRIVATE bbgpu)
if (WIN32)
    target_link_libraries(shader-records-test PRIVATE winmm ws2_32 psapi onecore)
endif()
add_test(NAME shader-records-test COMMAND shader-records-test)
add_dependencies(seamless-tests shader-records-test)

set(bb_gpu_tests scene-resolution-test taa-shader-test particle-mask-shader-test camera-motion-test indirect-clamp-test
    hdr-native-shader-test motion-shader-test motion-blur-shader-test effect-pipelines-test
    directional-shadow-test point-volumetric-test volumetric-tint-test rt-shadow-test gtao-test)
foreach(target IN LISTS bb_engine_tests bb_gpu_tests)
    add_test(NAME ${target} COMMAND ${target})
    add_dependencies(seamless-tests ${target})
endforeach()
set_tests_properties(${bb_gpu_tests} PROPERTIES LABELS gpu RUN_SERIAL TRUE)

# Texture quality rules (shim/engine/texture_quality_rules.h; visy c55cd33d).
add_executable(texture-quality-test EXCLUDE_FROM_ALL ../tests/test_texture_quality.cpp)
target_compile_options(texture-quality-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(texture-quality-test PRIVATE shim)
set_target_properties(texture-quality-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME texture-quality-test COMMAND texture-quality-test)
add_dependencies(seamless-tests texture-quality-test)

add_executable(scene-proxy-release-test EXCLUDE_FROM_ALL ../tests/test_scene_proxy_release.cpp)
target_compile_options(scene-proxy-release-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(scene-proxy-release-test PRIVATE shadps4)
set_target_properties(scene-proxy-release-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME scene-proxy-release-test COMMAND scene-proxy-release-test)
add_dependencies(seamless-tests scene-proxy-release-test)
# visy 0.8.0: NpSignaling alive check (shim/net/np_sig_alive.h), H5 look sync rules (shim/party/look_sync_rules.h),
# six-seat patch set (shim/party/party_sixp.h).
foreach(t np-sig-alive look-sync party-sixp)
    string(REPLACE "-" "_" src ${t})
    add_executable(${t}-test EXCLUDE_FROM_ALL ../tests/test_${src}.cpp)
    target_compile_options(${t}-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
    target_include_directories(${t}-test PRIVATE shim)
    set_target_properties(${t}-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME ${t}-test COMMAND ${t}-test)
    add_dependencies(seamless-tests ${t}-test)
endforeach()
# visy 0.8.0: the crash guards' rules (shim/bbport_scaleform_logic.h, bbport_fmod_logic.h; sites in bbport_crash_guards.cpp).
add_executable(crash-guards-test EXCLUDE_FROM_ALL ../tests/test_crash_guards.cpp ../tests/test_stability_guards.cpp)
target_compile_options(crash-guards-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(crash-guards-test PRIVATE shim)
set_target_properties(crash-guards-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# The crash guards' code patches, installed into a made-up image and run (shim/bbport_crash_guards.cpp).
add_executable(crash-guard-sites-test EXCLUDE_FROM_ALL ../tests/test_crash_guard_sites.cpp shim/bbport_crash_guards.cpp)
target_compile_options(crash-guard-sites-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(crash-guard-sites-test PRIVATE shim)
set_target_properties(crash-guard-sites-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME crash-guard-sites-test COMMAND crash-guard-sites-test)
set_tests_properties(crash-guard-sites-test PROPERTIES TIMEOUT 60)
add_dependencies(seamless-tests crash-guard-sites-test)
# Navigation face tables keep an outgrown block for some frames (shim/bbport_nav_faces.cpp); with BB_TEST_EBOOT also on
# the game's own code.
add_executable(nav-faces-test EXCLUDE_FROM_ALL ../tests/test_nav_faces.cpp shim/bbport_nav_faces.cpp shim/party/coop_hooks.cpp)
target_compile_options(nav-faces-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(nav-faces-test PRIVATE shim)
set_target_properties(nav-faces-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME nav-faces-test COMMAND nav-faces-test)
set_tests_properties(nav-faces-test PROPERTIES TIMEOUT 60)
add_dependencies(seamless-tests nav-faces-test)
# The sun's far shadow cascades at a set rate (BB_CSM_RATE; shim/engine/csm_cadence_rules.h, shim/bbport_csm_clear.h).
add_executable(csm-cadence-test EXCLUDE_FROM_ALL ../tests/test_csm_cadence.cpp shim/engine/engine_hooks.cpp)
target_compile_options(csm-cadence-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(csm-cadence-test PRIVATE shim shim/engine)
add_test(NAME csm-cadence-test COMMAND csm-cadence-test)
add_dependencies(seamless-tests csm-cadence-test)

add_test(NAME crash-guards-test COMMAND crash-guards-test)
add_dependencies(seamless-tests crash-guards-test)

# Shader cache read-ahead thread count (shadps4/video_core/cache_read_ahead_rules.h).
add_executable(cache-read-ahead-test EXCLUDE_FROM_ALL ../tests/test_cache_read_ahead.cpp)
target_compile_options(cache-read-ahead-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(cache-read-ahead-test PRIVATE shadps4)
add_test(NAME cache-read-ahead-test COMMAND cache-read-ahead-test)
add_dependencies(seamless-tests cache-read-ahead-test)

# Shadow map sizes (engine/graphics.cpp; Lantern 4889a8a8b test, without the cascade overlap).
add_executable(native-local-shadows-test EXCLUDE_FROM_ALL ../tests/test_native_local_shadows.cpp
    shim/engine/graphics.cpp shim/engine/engine_hooks.cpp shim/bbport_settings.cpp shim/bbport_menu_i18n.cpp)
target_include_directories(native-local-shadows-test PRIVATE shim)
target_compile_options(native-local-shadows-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME native-local-shadows-test COMMAND native-local-shadows-test)
add_dependencies(seamless-tests native-local-shadows-test)

# visy 0.8.1 (merged 11 Nov): the pure rules and small parts it adds, each a native test.
#   ipmask: log address mask (src/runtime_ipmask.c, in bb-probe through build.sh's src/runtime*.c)
#   havok-event-guard: the crash handler's recovery from a freed animation's event (src/havok_event_guard.h, probe.c)
#   stall-probe, seam-rules, nw-direct: diagnostics, seamless join, the direct path over the Nightwatch VPN
#   live-refresh: the swapchain re-create when Live FPS stays low after a load (shim/bbport_live_refresh_logic.h)
#   fast-inflate: the engine's z_stream contract on zlib-ng against zlib (shim/bbport_fast_inflate.h)
add_executable(ipmask-test EXCLUDE_FROM_ALL ../tests/test_ipmask.c ../src/runtime_ipmask.c)
target_include_directories(ipmask-test PRIVATE ../src)
add_executable(havok-event-guard-test EXCLUDE_FROM_ALL ../tests/test_havok_event_guard.c)
target_include_directories(havok-event-guard-test PRIVATE .. ../src)
# null-call-report: the callers of a call through a null function pointer in a crash report (src/null_call_report.h, probe.c)
add_executable(null-call-report-test EXCLUDE_FROM_ALL ../tests/test_null_call_report.c)
target_include_directories(null-call-report-test PRIVATE ../src)
add_executable(stall-probe-test EXCLUDE_FROM_ALL ../tests/test_stall_probe.cpp)
target_include_directories(stall-probe-test PRIVATE shim)
add_executable(seam-rules-test EXCLUDE_FROM_ALL ../tests/test_seam_rules.cpp)
target_include_directories(seam-rules-test PRIVATE shim)
add_executable(nw-direct-test EXCLUDE_FROM_ALL ../tests/test_nw_direct.cpp)
target_include_directories(nw-direct-test PRIVATE shim)
add_executable(live-refresh-test EXCLUDE_FROM_ALL ../tests/test_live_refresh.cpp)
target_include_directories(live-refresh-test PRIVATE shim)
add_executable(fast-inflate-test EXCLUDE_FROM_ALL ../tests/test_fast_inflate.cpp)
target_include_directories(fast-inflate-test PRIVATE shim)
target_link_libraries(fast-inflate-test PRIVATE zlibng::zlibng ZLIB::ZLIB)
add_executable(zstd-inflate-test EXCLUDE_FROM_ALL ../tests/test_zstd_inflate.cpp)
target_include_directories(zstd-inflate-test PRIVATE shim)
target_link_libraries(zstd-inflate-test PRIVATE zlibng::zlibng zstd::zstd ZLIB::ZLIB)
foreach(target ipmask-test havok-event-guard-test null-call-report-test stall-probe-test seam-rules-test nw-direct-test
        live-refresh-test fast-inflate-test zstd-inflate-test)
    target_compile_options(${target} PRIVATE -UNDEBUG -Wall -Wextra -Werror)
    set_target_properties(${target} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    if(NOT target STREQUAL "ipmask-test")
        add_test(NAME ${target} COMMAND ${target})
    endif()
    add_dependencies(seamless-tests ${target})
endforeach()
add_test(NAME ipmask-test COMMAND ipmask-test ${CMAKE_CURRENT_SOURCE_DIR}/../tests/ipmask_vectors.txt)
# visy 0.8.2: rules of the deadinside28 0fc2921c ports (shim/bbport_gpu_logic.h: the shadow cube face a clear hits).
add_executable(gpu-logic-test EXCLUDE_FROM_ALL ../tests/test_gpu_logic.cpp)
target_compile_options(gpu-logic-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(gpu-logic-test PRIVATE shim)
set_target_properties(gpu-logic-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME gpu-logic-test COMMAND gpu-logic-test)
add_dependencies(seamless-tests gpu-logic-test)
# Lantern v0.9.43: nested GPU command-task frames freed exactly once (shim/bbport_coro_frame.h).
add_executable(coro-frame-test EXCLUDE_FROM_ALL ../tests/test_coro_frame.cpp)
target_compile_options(coro-frame-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(coro-frame-test PRIVATE shim)
set_target_properties(coro-frame-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME coro-frame-test COMMAND coro-frame-test)
add_dependencies(seamless-tests coro-frame-test)
# Lantern v0.9.43: a failed GPU queue submit stops with its result named (shim/bbport_submit_result.h).
add_executable(submit-result-test EXCLUDE_FROM_ALL ../tests/test_submit_result.cpp)
target_compile_options(submit-result-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(submit-result-test PRIVATE shim)
set_target_properties(submit-result-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME submit-result-test COMMAND submit-result-test)
add_dependencies(seamless-tests submit-result-test)
# visy 0.8.2 (Jgamrot 1e6fb99): lseek + read on one thread, pread on others, same descriptor: the offset lock
# in runtime_file.c keeps the reads right (BB_FILE_OFFSET_LOCK=0 fails it).
add_executable(file-offsets-test EXCLUDE_FROM_ALL ../tests/test_file_offsets.c ../src/win32_compat.c ../src/runtime_savecommit.c)
target_include_directories(file-offsets-test PRIVATE ../src ..)
target_compile_options(file-offsets-test PRIVATE -UNDEBUG -w)
target_compile_definitions(file-offsets-test PRIVATE _WIN32_WINNT=0x0A00)
target_link_libraries(file-offsets-test PRIVATE winpthread ws2_32)
add_test(NAME file-offsets-test COMMAND file-offsets-test)
add_dependencies(seamless-tests file-offsets-test)
# Clinic NW-9c4f91d: an empty game file, or one read past its end, is named once (runtime_file.c note_damaged).
add_executable(damaged-files-test EXCLUDE_FROM_ALL ../tests/test_damaged_files.c ../src/win32_compat.c ../src/runtime_savecommit.c)
target_include_directories(damaged-files-test PRIVATE ../src ..)
target_compile_options(damaged-files-test PRIVATE -UNDEBUG -w)
target_compile_definitions(damaged-files-test PRIVATE _WIN32_WINNT=0x0A00)
target_link_libraries(damaged-files-test PRIVATE winpthread ws2_32)
add_test(NAME damaged-files-test COMMAND damaged-files-test)
add_dependencies(seamless-tests damaged-files-test)

# Converted game files (shim/bbport_zstd_files.cpp): a damaged converted copy gives the original.
add_executable(zstd-files-test EXCLUDE_FROM_ALL ../tests/test_zstd_files.cpp shim/bbport_zstd_files.cpp)
target_include_directories(zstd-files-test PRIVATE shim)
target_compile_options(zstd-files-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(zstd-files-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME zstd-files-test COMMAND zstd-files-test)
add_dependencies(seamless-tests zstd-files-test)

# A packed file found damaged while its chunks still come (shim/bbport_damaged_stream.h), on a model of the game's loader.
add_executable(damaged-stream-test EXCLUDE_FROM_ALL ../tests/test_damaged_stream.cpp)
target_include_directories(damaged-stream-test PRIVATE shim)
target_compile_options(damaged-stream-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(damaged-stream-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME damaged-stream-test COMMAND damaged-stream-test)
add_dependencies(seamless-tests damaged-stream-test)

# The display refresh watch (gpu/shim/lantern_vblank_watch.h): a burst of irregular wakes must not switch the
# vblank lock off for the whole session. LANTERN_VBLANK_WATCH_MUTANTS runs the suite against deliberately broken
# copies of each rule (mutant 8 = the rule before 0.3.3) and fails if one survives.
add_executable(vblank-watch-test EXCLUDE_FROM_ALL ../tests/test_vblank_watch.cpp)
target_include_directories(vblank-watch-test PRIVATE ..)
target_compile_options(vblank-watch-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(vblank-watch-test PRIVATE LANTERN_VBLANK_WATCH_MUTANTS)
add_test(NAME vblank-watch-test COMMAND vblank-watch-test)
add_dependencies(seamless-tests vblank-watch-test)
# Frame generation's limit and pacing (Lantern a4b92fcc6; gpu/shim/lantern_frame_gen_cap.h, lantern_frame_gen_pacing.h):
# the uncapped preset's limit as before, the fixed-rate cap never under the Live clock's longest step, the vblank lock
# kept with FSR 3.1, the real frame's slot after the generated one's vblank, the share of generated frames shown.
add_executable(frame-gen-pacing-test EXCLUDE_FROM_ALL ../tests/test_frame_gen_pacing.cpp)
target_include_directories(frame-gen-pacing-test PRIVATE ..)
target_compile_options(frame-gen-pacing-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(frame-gen-pacing-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME frame-gen-pacing-test COMMAND frame-gen-pacing-test)
add_dependencies(seamless-tests frame-gen-pacing-test)

# DLSS presets and upscaler history resets (gpu/shim/dlss_rules.h, header only): auto per quality mode and GPU
# generation, saved E/F run as auto, load arrivals cut the history. The _MUTANTS build runs the suite unmutated,
# then against broken copies of each rule, and fails if one survives.
add_executable(dlss-rules-test EXCLUDE_FROM_ALL ../tests/test_dlss_rules.cpp)
target_include_directories(dlss-rules-test PRIVATE ..)
target_compile_options(dlss-rules-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(dlss-rules-test PRIVATE LANTERN_DLSS_RULES_MUTANTS)
add_test(NAME dlss-rules-test COMMAND dlss-rules-test)
add_dependencies(seamless-tests dlss-rules-test)

# Lighting retry rule (gpu/shim/lighting_retry_rules.h, header only): a transient failure of point / contact shadows
# skips the frame and retries; gives up after kLimit in a row. ninja -C out/gpu lighting-retry-rules-test
add_executable(lighting-retry-rules-test EXCLUDE_FROM_ALL ../tests/test_lighting_retry_rules.cpp)
target_include_directories(lighting-retry-rules-test PRIVATE ..)
target_compile_options(lighting-retry-rules-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME lighting-retry-rules-test COMMAND lighting-retry-rules-test)
add_dependencies(seamless-tests lighting-retry-rules-test)
# HDR output on and off without a restart (gpu/shim/hdr_live_rules.h, header only; after Lantern a4b92fcc6):
# live through a swapchain recreate, a restart with a frame generation swapchain or Native+ at start.
add_executable(hdr-live-rules-test EXCLUDE_FROM_ALL ../tests/test_hdr_live_rules.cpp)
target_include_directories(hdr-live-rules-test PRIVATE ..)
target_compile_options(hdr-live-rules-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME hdr-live-rules-test COMMAND hdr-live-rules-test)
add_dependencies(seamless-tests hdr-live-rules-test)

# Deeper parallax SPIR-V patch (renderer_vulkan/vk_pom_patch.h, header only): declines every module that is not
# exactly the one it was written for and leaves it as it was; on a synthetic module with the shapes it patches.
add_executable(pom-patch-test EXCLUDE_FROM_ALL ../tests/test_pom_patch.cpp)
target_include_directories(pom-patch-test PRIVATE shadps4)
target_compile_options(pom-patch-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME pom-patch-test COMMAND pom-patch-test)
add_dependencies(seamless-tests pom-patch-test)

# Frames the upscaler did not resolve (renderer_vulkan/upscaler_skips.h, header only): after a few, scene LOD bias
# 0 and no jitter until it runs again; the frame-stats line and the after-load line. Mutants as above.
add_executable(upscaler-skips-test EXCLUDE_FROM_ALL ../tests/test_upscaler_skips.cpp)
target_include_directories(upscaler-skips-test PRIVATE ..)
target_compile_options(upscaler-skips-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(upscaler-skips-test PRIVATE LANTERN_UPSCALER_SKIPS_MUTANTS)
add_test(NAME upscaler-skips-test COMMAND upscaler-skips-test)
add_dependencies(seamless-tests upscaler-skips-test)

# The upscaler's jitter in the matrices of the game's reflection pass (renderer_vulkan/ssr_jitter.h, header only).
add_executable(ssr-jitter-test EXCLUDE_FROM_ALL ../tests/test_ssr_jitter.cpp)
target_include_directories(ssr-jitter-test PRIVATE ..)
target_compile_options(ssr-jitter-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME ssr-jitter-test COMMAND ssr-jitter-test)
add_dependencies(seamless-tests ssr-jitter-test)

# The particle mask's rules (renderer_vulkan/particle_mask.h, header only).
add_executable(particle-mask-test EXCLUDE_FROM_ALL ../tests/test_particle_mask.cpp)
target_include_directories(particle-mask-test PRIVATE shadps4)
target_compile_options(particle-mask-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME particle-mask-test COMMAND particle-mask-test)
add_dependencies(seamless-tests particle-mask-test)

# AMD FSR Frame Generation (renderer_vulkan/vk_fsr_framegen_rules.h, header only; Lantern a4b92fcc6): the queue plan
# for its queues, the frame ids, the debounce before it starts and the frames it is off for (menus, HDR, no inputs).
add_executable(fsr-framegen-rules-test EXCLUDE_FROM_ALL ../tests/test_fsr_framegen_rules.cpp)
target_include_directories(fsr-framegen-rules-test PRIVATE ..)
target_compile_options(fsr-framegen-rules-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME fsr-framegen-rules-test COMMAND fsr-framegen-rules-test)
add_dependencies(seamless-tests fsr-framegen-rules-test)

# The game's graphics heaps (start/game_heaps.h, header only): GX range, sun shadow atlas room, enlarged heaps; the
# game's own sun shadow writes the words the start wrote before. GAME_HEAPS_TRIALS runs the suite against wrong lines.
add_executable(game-heaps-test EXCLUDE_FROM_ALL ../tests/test_game_heaps.cpp)
target_include_directories(game-heaps-test PRIVATE ..)
target_compile_options(game-heaps-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(game-heaps-test PRIVATE GAME_HEAPS_TRIALS)
add_test(NAME game-heaps-test COMMAND game-heaps-test)
add_dependencies(seamless-tests game-heaps-test)

# Fog amount (gpu/shim/engine/fog_scale.h, header only): a scaled copy is uploaded, the game's table keeps its values.
# Mutants as above.
add_executable(fog-scale-test EXCLUDE_FROM_ALL ../tests/test_fog_scale.cpp)
target_include_directories(fog-scale-test PRIVATE ..)
target_compile_options(fog-scale-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(fog-scale-test PRIVATE BB_FOG_SCALE_MUTANTS)
add_test(NAME fog-scale-test COMMAND fog-scale-test)
add_dependencies(seamless-tests fog-scale-test)

# Saved shader record memo (gpu/shim/engine/saved_meta_memo.h, BB_META_MEMO; Lantern a4b92fcc6): answers only
# from a whole read-ahead, keeps saves and removals, counts the reads in play. Mutants as above.
add_executable(saved-meta-memo-test EXCLUDE_FROM_ALL ../tests/test_saved_meta_memo.cpp)
target_include_directories(saved-meta-memo-test PRIVATE ..)
target_compile_options(saved-meta-memo-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(saved-meta-memo-test PRIVATE BB_SAVED_META_MEMO_MUTANTS)
add_test(NAME saved-meta-memo-test COMMAND saved-meta-memo-test)
add_dependencies(seamless-tests saved-meta-memo-test)

# Occlusion query batching (renderer_vulkan/occlusion_batch.h, BB_OCCLUSION_BATCH; BBFSS 1451700): merged
# reads give every block today's sum.
add_executable(occlusion-batch-test EXCLUDE_FROM_ALL ../tests/test_occlusion_batch.cpp)
target_include_directories(occlusion-batch-test PRIVATE ..)
target_compile_options(occlusion-batch-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME occlusion-batch-test COMMAND occlusion-batch-test)
add_dependencies(seamless-tests occlusion-batch-test)

# UI art filtered linearly off the 1:1 stage (renderer_vulkan/ui_smooth.h, header only). Mutants as above.
add_executable(ui-smooth-test EXCLUDE_FROM_ALL ../tests/test_ui_smooth.cpp)
target_include_directories(ui-smooth-test PRIVATE ..)
target_compile_options(ui-smooth-test PRIVATE -UNDEBUG -Wall -Wextra)
target_compile_definitions(ui-smooth-test PRIVATE BB_UI_SMOOTH_MUTANTS)
add_test(NAME ui-smooth-test COMMAND ui-smooth-test)
add_dependencies(seamless-tests ui-smooth-test)

# Ray traced lighting's scene rules (rt_scene_rules.h; upstream v0.9.43): budgets, eviction, refits,
# the persistent scene. The mutant build breaks each rule in turn and passes only if all are caught.
add_executable(rt-scene-rules-test EXCLUDE_FROM_ALL ../tests/test_rt_scene_rules.cpp)
add_executable(rt-scene-rules-mutant-test EXCLUDE_FROM_ALL ../tests/test_rt_scene_rules.cpp)
target_compile_definitions(rt-scene-rules-mutant-test PRIVATE LANTERN_RT_RULES_MUTANTS)
foreach(t rt-scene-rules-test rt-scene-rules-mutant-test)
    target_compile_options(${t} PRIVATE -UNDEBUG -O1 -Wall -Wextra -Werror)
    target_include_directories(${t} PRIVATE ..)
    set_target_properties(${t} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME ${t} COMMAND ${t})
    add_dependencies(seamless-tests ${t})
endforeach()

# Lamp rules shared by point light shadows and lamp fog (rt_lamp_rules.h). The mutant build breaks each
# rule in turn and passes only if the suite catches every one.
add_executable(rt-lamps-test EXCLUDE_FROM_ALL ../tests/test_rt_lamps.cpp)
add_executable(rt-lamps-mutant-test EXCLUDE_FROM_ALL ../tests/test_rt_lamps.cpp)
target_compile_definitions(rt-lamps-mutant-test PRIVATE LANTERN_RT_LAMPS_MUTANTS)
foreach(t rt-lamps-test rt-lamps-mutant-test)
    target_compile_options(${t} PRIVATE -UNDEBUG -O1 -Wall -Wextra -Werror)
    target_include_directories(${t} PRIVATE ..)
    set_target_properties(${t} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME ${t} COMMAND ${t})
    add_dependencies(seamless-tests ${t})
endforeach()

# Cached shader permutations taken in at the start (permutation_fill_rules.h, after Supermedo
# 4c59e6304). ninja -C out/gpu permutation-fill-test
add_executable(permutation-fill-test EXCLUDE_FROM_ALL ../tests/test_permutation_fill.cpp)
target_compile_options(permutation-fill-test PRIVATE -UNDEBUG -O1 -Wall -Wextra -Werror)
target_include_directories(permutation-fill-test PRIVATE ..)
set_target_properties(permutation-fill-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME permutation-fill-test COMMAND permutation-fill-test)
add_dependencies(seamless-tests permutation-fill-test)
# The game's light list reader for ray traced lamps (gpu/shim/engine/light_feed.h, Lantern a4b92fcc6):
# list range, entry decode, the published window, movers and the nearest lights over the feed's capacity.
add_executable(light-feed-test EXCLUDE_FROM_ALL ../tests/test_light_feed.cpp)
add_executable(light-feed-mutant-test EXCLUDE_FROM_ALL ../tests/test_light_feed.cpp)
target_compile_definitions(light-feed-mutant-test PRIVATE LANTERN_LIGHT_FEED_MUTANTS)
foreach(t light-feed-test light-feed-mutant-test)
    target_compile_options(${t} PRIVATE -UNDEBUG -O1 -Wall -Wextra -Werror)
    target_include_directories(${t} PRIVATE ..)
    set_target_properties(${t} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME ${t} COMMAND ${t})
    add_dependencies(seamless-tests ${t})
endforeach()

# Judder with a steady FPS counter (NW-b9564e8): the frame finish watch (gpu/shim/frame_done_watch.cpp)
# behind the Pacing line's frames as shown.
add_executable(gpu-pacing-test EXCLUDE_FROM_ALL ../tests/test_gpu_pacing.cpp shim/frame_done_watch.cpp)
target_include_directories(gpu-pacing-test PRIVATE ..)
target_compile_options(gpu-pacing-test PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME gpu-pacing-test COMMAND gpu-pacing-test)
add_dependencies(seamless-tests gpu-pacing-test)

# The play time above 30 FPS (gpu/shim/engine/play_time_rules.h, header only): the parts of a millisecond the game
# drops each frame are carried. ninja -C out/gpu play-time-test
add_executable(play-time-test EXCLUDE_FROM_ALL ../tests/test_play_time.cpp)
target_include_directories(play-time-test PRIVATE ..)
target_compile_options(play-time-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(play-time-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME play-time-test COMMAND play-time-test)
add_dependencies(seamless-tests play-time-test)

# The light grid's tile for a scene size (start/light_grid.h, header only): sizes to tiles, BB_LIGHT_GRID.
# ninja -C out/gpu light-grid-test
add_executable(light-grid-test EXCLUDE_FROM_ALL ../tests/test_light_grid.cpp)
target_include_directories(light-grid-test PRIVATE ..)
target_compile_options(light-grid-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(light-grid-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME light-grid-test COMMAND light-grid-test)
add_dependencies(seamless-tests light-grid-test)

# The shader count for the launcher's splash (start/shader_progress.h, header only): lines, counts, how often.
# ninja -C out/gpu shader-progress-test
add_executable(shader-progress-test EXCLUDE_FROM_ALL ../tests/test_shader_progress.cpp)
target_include_directories(shader-progress-test PRIVATE ..)
target_compile_options(shader-progress-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(shader-progress-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME shader-progress-test COMMAND shader-progress-test)
add_dependencies(seamless-tests shader-progress-test)

# The game's depth buffer word copy as one image copy (shadps4/video_core/texture_cache/depth_copy_rules.h, header
# only): when both images are laid out alike. ninja -C out/gpu depth-copy-rules-test
add_executable(depth-copy-rules-test EXCLUDE_FROM_ALL ../tests/test_depth_copy_rules.cpp)
target_include_directories(depth-copy-rules-test PRIVATE shadps4)
target_compile_options(depth-copy-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(depth-copy-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME depth-copy-rules-test COMMAND depth-copy-rules-test)
add_dependencies(seamless-tests depth-copy-rules-test)

# Background import of the game's memory chunks leaves the rest to first use when free RAM is short (shim/bbport_preload_rules.h).
add_executable(preload-rules-test EXCLUDE_FROM_ALL ../tests/test_preload_rules.cpp)
target_compile_options(preload-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(preload-rules-test PRIVATE shim)
set_target_properties(preload-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME preload-rules-test COMMAND preload-rules-test)
add_dependencies(seamless-tests preload-rules-test)

# BB_MAIN_CORE: the fast core for the game's main thread (shim/bbport_main_core_rules.h, header only).
# ninja -C out/gpu main-core-rules-test
add_executable(main-core-rules-test EXCLUDE_FROM_ALL ../tests/test_main_core_rules.cpp)
target_include_directories(main-core-rules-test PRIVATE shim)
target_compile_options(main-core-rules-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
set_target_properties(main-core-rules-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME main-core-rules-test COMMAND main-core-rules-test)
add_dependencies(seamless-tests main-core-rules-test)

# The mod overlay on a OneDrive-style cloud-files game folder: a placeholder is copied (downloaded) when the provider runs
# and stops Start with a clear message when it does not (start/mods.cpp Link, NW-84654ec). Windows only.
# ninja -C out/gpu cloud-overlay-test
if(WIN32)
    file(GLOB CLOUD_OVERLAY_START_SOURCES CONFIGURE_DEPENDS ../start/*.cpp)
    list(FILTER CLOUD_OVERLAY_START_SOURCES EXCLUDE REGEX "/main\\.cpp$")
    add_executable(cloud-overlay-test EXCLUDE_FROM_ALL ../tests/test_cloud_overlay.cpp ${CLOUD_OVERLAY_START_SOURCES})
    target_compile_options(cloud-overlay-test PRIVATE -UNDEBUG -Wall -Wextra -Wno-deprecated-declarations
        -Wno-missing-field-initializers -Wno-unused-const-variable)
    target_compile_definitions(cloud-overlay-test PRIVATE NW_VERSION="0.0" UNICODE _UNICODE)
    target_include_directories(cloud-overlay-test PRIVATE ..)
    target_link_libraries(cloud-overlay-test PRIVATE z expat bcrypt gdi32)
    set_target_properties(cloud-overlay-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME cloud-overlay-test COMMAND cloud-overlay-test)
    add_dependencies(seamless-tests cloud-overlay-test)
endif()

# The shim's BB_* off-switch rules (shim/bbport_env.h). ninja -C out/gpu bbport-env-test
add_executable(bbport-env-test EXCLUDE_FROM_ALL ../tests/test_bbport_env.cpp)
target_compile_options(bbport-env-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(bbport-env-test PRIVATE shim)
set_target_properties(bbport-env-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME bbport-env-test COMMAND bbport-env-test)
add_dependencies(seamless-tests bbport-env-test)

# The block pool guard's rules (shim/bbport_pool_guard_rules.h). ninja -C out/gpu pool-guard-test
add_executable(pool-guard-test EXCLUDE_FROM_ALL ../tests/test_pool_guard.cpp)
target_compile_options(pool-guard-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(pool-guard-test PRIVATE shim)
set_target_properties(pool-guard-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME pool-guard-test COMMAND pool-guard-test)
set_tests_properties(pool-guard-test PROPERTIES TIMEOUT 60)
add_dependencies(seamless-tests pool-guard-test)

# The world warper's rules (shim/party/world_warper_rules.h).
add_executable(world-warper-test EXCLUDE_FROM_ALL ../tests/test_world_warper.cpp)
target_compile_options(world-warper-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(world-warper-test PRIVATE shim)
set_target_properties(world-warper-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME world-warper-test COMMAND world-warper-test)
add_dependencies(seamless-tests world-warper-test)

# The restart cover's rules (restart_cover.h: bb-start's cover, the covered game's hidden window).
# ninja -C out/gpu restart-cover-test
add_executable(restart-cover-test EXCLUDE_FROM_ALL ../tests/test_restart_cover.cpp)
target_compile_options(restart-cover-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(restart-cover-test PRIVATE .)
set_target_properties(restart-cover-test PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME restart-cover-test COMMAND restart-cover-test)
add_dependencies(seamless-tests restart-cover-test)

add_test(NAME replace-file-test COMMAND replace-file-test)
add_dependencies(seamless-tests replace-file-test)

# Keep this check last. A test that is defined but not in the suite is never run: cloud-overlay-test (built by no
# suite, ctest "Not Run"), game-menu-pages-test and world-warper-test (sources without a target) went unseen that
# way. Configure fails when an executable named *-test is not built by seamless-tests or has no ctest test, or when
# a tests/test_*.c / test_*.cpp source is built by no target of this directory, unless listed below.
set(_seamless_no_ctest
    logdrain-test     # run by tests/test_logdrain.py (the python layer), not by ctest
    savecommit-test)  # run by tests/test_savecommit.py
set(_seamless_by_hand
    tone-curve-shader-test)  # needs ramp folders written by bb-shader-lab --ramp-modules: neither built nor run here
set(_seamless_unbuilt_sources
    test_content.c test_file_mods.c test_runtime.c test_sema.c)  # build.sh --test builds and runs these
get_property(_seamless_all DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
get_property(_seamless_members TARGET seamless-tests PROPERTY MANUALLY_ADDED_DEPENDENCIES)
get_property(_seamless_ctests DIRECTORY PROPERTY TESTS)
set(_seamless_missing)
set(_seamless_built_sources)
foreach(_target IN LISTS _seamless_all)
    get_target_property(_type ${_target} TYPE)
    if(NOT _type STREQUAL "EXECUTABLE")
        continue()
    endif()
    get_target_property(_sources ${_target} SOURCES)
    foreach(_source IN LISTS _sources)
        get_filename_component(_name "${_source}" NAME)
        list(APPEND _seamless_built_sources "${_name}")
    endforeach()
    if(NOT _target MATCHES "-test$" OR _target IN_LIST _seamless_by_hand)
        continue()
    endif()
    if(NOT _target IN_LIST _seamless_members)
        list(APPEND _seamless_missing "${_target}: not built by seamless-tests (add_dependencies(seamless-tests ${_target}))")
    endif()
    if(NOT _target IN_LIST _seamless_ctests AND NOT _target IN_LIST _seamless_no_ctest)
        list(APPEND _seamless_missing "${_target}: no ctest test (add_test(NAME ${_target} COMMAND ${_target}))")
    endif()
endforeach()
file(GLOB _seamless_test_sources CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/../tests/test_*.c ${CMAKE_CURRENT_SOURCE_DIR}/../tests/test_*.cpp)
foreach(_source IN LISTS _seamless_test_sources)
    get_filename_component(_name "${_source}" NAME)
    if(NOT _name IN_LIST _seamless_built_sources AND NOT _name IN_LIST _seamless_unbuilt_sources)
        list(APPEND _seamless_missing "tests/${_name}: built by no target (add one, or list it in _seamless_unbuilt_sources)")
    endif()
endforeach()
if(_seamless_missing)
    list(JOIN _seamless_missing "\n  " _seamless_missing)
    message(FATAL_ERROR "Tests outside the seamless-tests suite (cmake/SeamlessTests.cmake, end):\n  ${_seamless_missing}")
endif()
