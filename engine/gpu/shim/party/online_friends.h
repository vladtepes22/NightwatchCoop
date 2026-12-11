// Nightwatch online features: the friends list the launcher gives the game (user\party_friends.json), for the in-game
// "Party: friends, requests" page (bbport_game_menu_pages.cpp); an Invite goes back in user\party_requests.json.
//   {"v":1,"friends":[{"id":"<32 hex key id>","name":"...","state":"online|hosting|in_party|offline","line":"...",
//                      "can_invite":true[,"restart":true][,"why":"..."]}]}
// The launcher decides Invite (user, 11 Dec 2026: a guest's Invite works too, into its host's party; in nobody's party
// the game restarts as a host first): "can_invite" says whether the row's Invite works, "restart" that pressing it
// restarts this game as a host, "why" why it is off (FriendHelp turns it into the page's text).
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
    bool restart = false;  // Invite restarts this game as a host first (it is in nobody's party)
    std::string why;       // why Invite is off: pasted / route / host_only / reconnecting / no_coop / no_code; "" none
};

/// Parses the file's text; malformed entries are skipped, at most kMaxFriends kept. False: not this format at all.
/// An unknown "why" word is dropped ("").
constexpr std::size_t kMaxFriends = 50;
bool ParseFriends(const std::string& text, std::vector<Friend>* out);

/// The row's Invite works: the launcher says so and the friend is online.
inline bool Invitable(const Friend& f) { return f.can_invite && f.state != "offline"; }

/// The row's help line in English (ru = false) or Russian: the status line, then what a double press does (invite; with
/// "restart" host first), or why Invite is off for an online friend; the page cuts it to its help length.
std::string FriendHelp(const Friend& f, bool ru);

/// The current list (re-read from BB_GPU_USER_DIR\party_friends.json at most every 2 s, when it changed). Any thread.
std::vector<Friend> Friends();

/// Asks the launcher to invite this friend (an "invite" item in party_requests.json). False for an unknown id.
bool InviteFriend(const std::string& id);

}  // namespace party::online
