// The title screen while a party member's FROM sign-in runs (party_director.cpp TitleSigninHold, TitleRequestTimeout):
// pure rules for the native test party-title-rules-test.
#pragma once

namespace coop::title {

/// What TitleSigninHold sees each frame.
struct SigninView {
    bool on = true;          // BB_PARTY_SIGNIN_HOLD
    bool in_party = false;   // a party role (host or guest)
    bool world_up = false, loading = false;
    bool gave_up = false;    // the hold ran 30 s once: never again in this run
    int ss_info = 0, ss_info_started = 0, notice = 0, failures = 0, pending = 0;
    double since_last = -1;  // seconds since the last FROM request ended (-1 none)
    bool dialog_up = false;       // a game dialog is up (the login error after a failed request, any YES / NO)
    bool link_wait_over = false;  // a guest's wait for the party link ran out (its requests fail now)
};

/// Cross is held back while the sign-in runs, so a Continue pressed meanwhile does not load the world offline (CL-4b4614).
/// Never while a dialog is up: the dialog needs the player's Cross at once (a test report: the login dialog came up
/// while a guest's request still waited for the party link and no button answered for ~15 s); nor once a guest's wait
/// for the link ran out: its requests fail, nothing is left to protect.
inline bool SigninHold(const SigninView& v) {
    if (!v.on || !v.in_party || v.world_up || v.loading || v.gave_up) return false;
    if (v.dialog_up || v.link_wait_over) return false;
    return (v.ss_info > 0 || v.ss_info_started > 0) && v.notice == 0 && v.failures == 0 &&
           (v.pending > 0 || (v.since_last >= 0 && v.since_last < 5.0));
}

/// The game ends a FROM client request after its own 15 s (the request timer at 0x5590698). A guest's requests wait
/// longer than that for the party link (BB_PARTY_LOGIN_WAIT, 30 s by default; up to 10 minutes for a moved guest), so on
/// the title a guest's timer is kTitleRequestS: the request ends when the transport answers it (the wait's own end, or
/// the reply's timeout once the link is up), and the game's login dialog comes up only then. Back to the game's value
/// once the world is up.
constexpr float kGameRequestS = 15.0f, kTitleRequestS = 900.0f;
inline bool RaiseRequestTimer(bool on, bool guest, bool world_up) { return on && guest && !world_up; }

}  // namespace coop::title
