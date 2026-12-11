// Nightwatch online features: the friends list the launcher gives the game (user\party_friends.json), for the in-game
// "Party: friends, requests" page (bbport_game_menu_pages.cpp); an Invite goes back in user\party_requests.json.
//   {"v":1,"friends":[{"id":"<32 hex key id>","name":"...","state":"online|hosting|in_party|offline","line":"...",
//                      "can_invite":true}]}
#pragma once

#include <string>
#include <vector>

namespace party::online {

struct Friend {
    std::string id;     // 32 lowercase hex (the friend's key id)
    std::string name;   // cleaned by the launcher; cleaned again here (CleanName)
    std::string state;  // online / hosting / in_party / offline
    std::string line;   // the status line ("Old Town - 2/4 - NG+1"), at most 80 bytes
    bool can_invite = false;
};

/// Parses the file's text; malformed entries are skipped, at most kMaxFriends kept. False: not this format at all.
constexpr std::size_t kMaxFriends = 50;
bool ParseFriends(const std::string& text, std::vector<Friend>* out);

/// The current list (re-read from BB_GPU_USER_DIR\party_friends.json at most every 2 s, when it changed). Any thread.
std::vector<Friend> Friends();

/// Asks the launcher to invite this friend (an "invite" item in party_requests.json). False for an unknown id.
bool InviteFriend(const std::string& id);

}  // namespace party::online
