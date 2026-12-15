/* SPDX-License-Identifier: GPL-3.0-or-later
 * The restart cover (user, 11 Dec 2026): every restart but a crash shows a plain black window at the game window's place
 * until the character is playable (or, when the new game lands on its title, until its window has a frame). The game's
 * window dies with its process, so a process that survives the game owns the cover:
 *   - bb-start (start/restart_cover.cpp) for a restart from the game's own menus (exit code 75: host / join / rejoin,
 *     "Apply and restart"): the old game asks for the cover just before it ends (src/probe.c runtime_relaunch) and
 *     waits until it stands, so the desktop never shows;
 *   - the launcher (Views/RestartCover.cs) for a restart it makes itself (a friend's Join, an accepted invite, come
 *     along, a match of the host's start-up rules): it stops the game and starts a new one.
 * One owner per restart: the launcher's restarts stop the game (no exit 75), bb-start covers only exit 75.
 *
 * The new game keeps its window hidden while the cover stands (shim/bbport_restart_cover.cpp) and shows it when it is
 * ready (bb_reveal_now); the owner sees the window come and closes the cover (bb_cover_decide). The owner names its
 * cover in BB_RESTART_COVER (a token); a manual-reset event BB_COVER_GONE_PREFIX + token exists while the cover stands
 * and is set when it ends for any reason: the game shows its window at once then, and also when the event is gone (the
 * owner ended or died), so a window is never left hidden with nothing over its place.
 *
 * Pure rules (no Windows): C and C++ (bb-start, the shim, src/probe.c), tests/test_restart_cover.cpp
 * (restart-cover-test). The launcher's RestartCoverRule.cs keeps the same names and limits. */
#ifndef BB_RESTART_COVER_H
#define BB_RESTART_COVER_H

#include <string.h>

/* bb-start's process id (decimal), for the old game's ask (set by bb-start's restart loop). */
#define BB_COVER_HOST_ENV "BB_COVER_HOST"
/* The cover over this start: its token ("<owner pid>.<n>", digits and one dot); unset: no cover. */
#define BB_RESTART_COVER_ENV "BB_RESTART_COVER"
/* Named events (Local\ namespace): the old game asks bb-start for its cover (auto-reset) and waits for "up". */
#define BB_COVER_ASK_PREFIX "Local\\NightwatchCoverAsk."
#define BB_COVER_UP_PREFIX "Local\\NightwatchCoverUp."
/* + the token: set when the cover ends. */
#define BB_COVER_GONE_PREFIX "Local\\NightwatchCoverGone."

/* The old game waits at most this long for its cover before it ends anyway. */
#define BB_COVER_ASK_WAIT_MS 1500
/* The owner: the next game never started (a refused start, a failed prepare). */
#define BB_COVER_START_WAIT_S 60.0
/* The owner: from the new game's start; the game shows itself by BB_REVEAL_LIMIT_S after its window came. */
#define BB_COVER_SHOW_WAIT_S 120.0
/* The game: a hidden window shows after this long whatever it waits for (a join that waits at the title for an answer). */
#define BB_REVEAL_LIMIT_S 90.0

/* 1 when `token` is a cover token: 1 to 40 characters of digits and dots, digits at both ends. */
static inline int bb_cover_token_ok(const char *token) {
    size_t n, i;
    if (!token) return 0;
    n = strlen(token);
    if (n == 0 || n > 40 || token[0] == '.' || token[n - 1] == '.') return 0;
    for (i = 0; i < n; ++i)
        if (!(token[i] == '.' || (token[i] >= '0' && token[i] <= '9'))) return 0;
    return 1;
}

/* 1 when `pid` (BB_COVER_HOST) is a process id: 1 to 10 digits. */
static inline int bb_cover_pid_ok(const char *pid) {
    size_t n, i;
    if (!pid) return 0;
    n = strlen(pid);
    if (n == 0 || n > 10) return 0;
    for (i = 0; i < n; ++i)
        if (pid[i] < '0' || pid[i] > '9') return 0;
    return 1;
}

enum { BB_COVER_KEEP = 0, BB_COVER_DONE = 1, BB_COVER_GIVE_UP = 2 };

/* What the cover's owner sees on a tick. */
struct bb_cover_seen {
    double since_shown_s;  /* since the cover came up */
    double since_start_s;  /* since the new game started; negative while it has not */
    int new_running;       /* the new game runs */
    int new_window_shown;  /* the new game's window is visible (it showed itself: ready, or it needs the player) */
    int player_input;      /* a click or a key on the cover */
    int other_in_front;    /* another program's window took the foreground from the cover (a question, the player) */
    int end_asked;         /* the owner's own end: the restart stopped (a crash, a refused relaunch, the owner quits) */
};

/* Keep the cover, Done (the new game is shown: hand it the foreground) or GiveUp (every doubt ends it: nothing the
 * player must answer stays hidden behind it). */
static inline int bb_cover_decide(const struct bb_cover_seen *s) {
    if (s->end_asked || s->player_input || s->other_in_front) return BB_COVER_GIVE_UP;
    if (s->since_start_s < 0) return s->since_shown_s > BB_COVER_START_WAIT_S ? BB_COVER_GIVE_UP : BB_COVER_KEEP;
    if (!s->new_running) return BB_COVER_GIVE_UP; /* it started and ended: the log or a dialog says why */
    if (s->new_window_shown) return BB_COVER_DONE;
    return s->since_start_s > BB_COVER_SHOW_WAIT_S ? BB_COVER_GIVE_UP : BB_COVER_KEEP;
}

/* What the covered new game sees while its window is hidden. */
struct bb_reveal_seen {
    int cover_gone;          /* the owner's event is set or gone */
    double since_window_s;   /* since the window was made */
    unsigned long long frames; /* game frames presented so far */
    int until_world;         /* the start continues the character by itself (bb_reveal_until_world) */
    int in_world;            /* the local character is in the world (the party board) */
    int scene;               /* the game draws its 3D scene (BbFrameState::SceneActive) */
    int loading;             /* the game's loading flag, or its loading card still fading out */
    int needs_player;        /* something the player must see: a text prompt, a party error, an alert */
};

/* 1 when the hidden window shows now. */
static inline int bb_reveal_now(const struct bb_reveal_seen *s) {
    if (s->cover_gone || s->needs_player || s->since_window_s > BB_REVEAL_LIMIT_S) return 1;
    if (s->frames == 0) return 0;
    if (!s->until_world) return 1; /* the title: the first frame is the player's */
    return !s->loading && (s->in_world || s->scene);
}

/* The start continues the character by itself: party mode on (BB_PARTY, gpu/party_env.h's rule, passed in as
 * `party_on`) and BB_PARTY_AUTOCONTINUE=1. Otherwise it lands on the title. */
static inline int bb_reveal_until_world(int party_on, const char *autocontinue) {
    return party_on && autocontinue && autocontinue[0] == '1' && autocontinue[1] == '\0';
}

#endif
