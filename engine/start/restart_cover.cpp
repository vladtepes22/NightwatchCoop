// SPDX-License-Identifier: GPL-3.0-or-later
#include "restart_cover.h"
#include "common.h"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

#include "../gpu/restart_cover.h"

namespace start::cover {
namespace {

using Clock = std::chrono::steady_clock;

struct State {
    std::mutex mu;
    // the games bb-start started: the latest one's process id, start and whether it still runs
    std::uint64_t starts = 0;
    DWORD pid = 0;
    Clock::time_point started{};
    bool running = false;
    // the cover: up, its token (BB_RESTART_COVER), the start count when the old game asked, the owner's own end
    bool up = false;
    std::string token;
    std::uint64_t asked_at = 0;
    bool end_asked = false;
};
State g_state;

HANDLE g_ask = nullptr, g_up = nullptr;
const wchar_t kClass[] = L"NightwatchRestartCover";

std::wstring Wide(const std::string& text) { return std::wstring(text.begin(), text.end()); }  // ASCII names only

struct Found {
    DWORD pid;
    HWND window;
    long long area;
};

BOOL CALLBACK FindTop(HWND window, LPARAM param) {
    auto* found = reinterpret_cast<Found*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != found->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
    RECT r{};
    if (!GetWindowRect(window, &r)) return TRUE;
    const long long area = (long long)(r.right - r.left) * (r.bottom - r.top);
    if (area > found->area) {
        found->window = window;
        found->area = area;
    }
    return TRUE;
}

/// The game's main window: its largest visible top-level window without an owner; nullptr: none (yet, or hidden).
HWND GameWindow(DWORD pid) {
    if (!pid) return nullptr;
    Found found{pid, nullptr, 0};
    EnumWindows(FindTop, reinterpret_cast<LPARAM>(&found));
    return found.window;
}

DWORD WindowProcess(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

double Seconds(Clock::time_point since) { return std::chrono::duration<double>(Clock::now() - since).count(); }

// The cover now standing (one at a time; the cover thread alone touches these).
struct Cover {
    HWND window = nullptr;
    HANDLE gone = nullptr;   // BB_COVER_GONE_PREFIX + token: set when the cover ends
    Clock::time_point shown{};
    DWORD old_pid = 0;       // the game whose window it covers
    bool input = false;      // a click or a key on it
    bool had_front = false;  // it held the foreground once (only then does another window in front end it)
};
Cover g_cover;

void Finish(int verdict) {
    DWORD pid = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        g_state.up = false;
        g_state.end_asked = false;
        if (g_state.starts > g_state.asked_at) pid = g_state.pid;
    }
    if (g_cover.gone) SetEvent(g_cover.gone);  // a game still hidden under it shows now
    HWND game = pid ? GameWindow(pid) : nullptr;
    if (pid) AllowSetForegroundWindow(pid);
    // the keyboard goes to the game, unless something else took the foreground meanwhile (a question, the player)
    if (game && GetForegroundWindow() == g_cover.window) SetForegroundWindow(game);
    Log("Restart cover: %s after %.1f s", verdict == BB_COVER_DONE ? "the new game shows, cover closed" : "given up, cover closed",
        Seconds(g_cover.shown));
    HWND window = g_cover.window;
    g_cover.window = nullptr;
    if (window) DestroyWindow(window);
    if (g_cover.gone) CloseHandle(g_cover.gone);
    g_cover.gone = nullptr;
}

void Tick() {
    bb_cover_seen seen{};
    DWORD new_pid = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        seen.since_start_s = -1;
        if (g_state.starts > g_state.asked_at) {
            seen.since_start_s = Seconds(g_state.started);
            seen.new_running = g_state.running;
            new_pid = g_state.pid;
        }
        seen.end_asked = g_state.end_asked;
    }
    seen.since_shown_s = Seconds(g_cover.shown);
    seen.new_window_shown = new_pid && GameWindow(new_pid) != nullptr;
    seen.player_input = g_cover.input;
    const HWND front = GetForegroundWindow();
    if (front == g_cover.window) g_cover.had_front = true;
    else if (front && g_cover.had_front) {
        const DWORD owner = WindowProcess(front);
        seen.other_in_front = owner != GetCurrentProcessId() && owner != g_cover.old_pid && owner != new_pid;
    }
    const int verdict = bb_cover_decide(&seen);
    if (verdict != BB_COVER_KEEP) Finish(verdict);
}

LRESULT CALLBACK CoverProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_TIMER:
        if (g_cover.window == window) Tick();
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        g_cover.input = true;  // ends it at the next tick
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            SetCursor(nullptr);  // plain black: no pointer either
            return TRUE;
        }
        break;
    case WM_CLOSE:
        g_cover.input = true;  // Alt+F4 ends it as a key does (the next tick closes it)
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, w, l);
}

/// The old game asked again while a cover stands (the new game relaunched before it showed): the same cover goes on.
void AskedAgain() {
    std::lock_guard<std::mutex> lock(g_state.mu);
    g_state.asked_at = g_state.starts;
    g_cover.old_pid = g_state.pid;
    g_cover.shown = Clock::now();  // the next start gets its whole BB_COVER_START_WAIT_S
    SetEvent(g_up);
}

/// The old game asked: cover its window's place, tell it the cover stands, and run the cover until it ends.
void RunCover() {
    DWORD pid = 0;
    std::uint64_t starts = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        pid = g_state.running ? g_state.pid : 0;
        starts = g_state.starts;
    }
    const HWND game = GameWindow(pid);
    RECT r{};
    if (!game || IsIconic(game) || !GetWindowRect(game, &r) || r.right - r.left < 200 || r.bottom - r.top < 150) {
        Log("Restart cover: no game window to cover");
        SetEvent(g_up);  // the game ends as before
        return;
    }
    static unsigned serial = 0;
    const std::string token = std::to_string(GetCurrentProcessId()) + "." + std::to_string(++serial);
    g_cover = Cover{};
    g_cover.gone = CreateEventW(nullptr, TRUE, FALSE, Wide(BB_COVER_GONE_PREFIX + token).c_str());
    g_cover.old_pid = pid;
    g_cover.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"Nightwatch Co-op", WS_POPUP, r.left, r.top,
                                     r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_cover.window || !g_cover.gone) {
        Log("Restart cover: no cover window (%lu)", GetLastError());
        if (g_cover.window) DestroyWindow(g_cover.window);
        if (g_cover.gone) CloseHandle(g_cover.gone);
        g_cover = Cover{};
        SetEvent(g_up);
        return;
    }
    ShowWindow(g_cover.window, SW_SHOWNORMAL);
    UpdateWindow(g_cover.window);
    SetForegroundWindow(g_cover.window);  // the old game allowed it (runtime_relaunch)
    g_cover.shown = Clock::now();
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        g_state.up = true;
        g_state.token = token;
        g_state.asked_at = starts;
        g_state.end_asked = false;
    }
    Log("Restart cover: covering %ldx%ld at %ld,%ld", long(r.right - r.left), long(r.bottom - r.top), long(r.left), long(r.top));
    SetEvent(g_up);
    SetTimer(g_cover.window, 1, 200, nullptr);
    for (;;) {
        const DWORD wait = MsgWaitForMultipleObjects(1, &g_ask, FALSE, INFINITE, QS_ALLINPUT);
        if (wait == WAIT_OBJECT_0) {
            AskedAgain();
            continue;
        }
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

DWORD WINAPI CoverThread(void*) {
    // the game window's place in device pixels on any monitor
    using SetContext = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (const HMODULE user = GetModuleHandleW(L"user32.dll"))
        if (const auto set = reinterpret_cast<SetContext>(reinterpret_cast<void*>(GetProcAddress(user, "SetThreadDpiAwarenessContext"))))
            set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW type{sizeof type};
    type.lpfnWndProc = CoverProc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    type.lpszClassName = kClass;
    if (!RegisterClassExW(&type)) {
        Log("Restart cover: off (no window class, %lu)", GetLastError());
        return 0;
    }
    for (;;) {
        if (WaitForSingleObject(g_ask, INFINITE) != WAIT_OBJECT_0) return 0;
        RunCover();
    }
}

} // namespace

void Begin() {
    if (g_ask || Env("BB_HEADLESS", "") == "1") return;
    const std::string pid = std::to_string(GetCurrentProcessId());
    g_ask = CreateEventW(nullptr, FALSE, FALSE, Wide(BB_COVER_ASK_PREFIX + pid).c_str());
    g_up = CreateEventW(nullptr, FALSE, FALSE, Wide(BB_COVER_UP_PREFIX + pid).c_str());
    HANDLE thread = g_ask && g_up ? CreateThread(nullptr, 0, CoverThread, nullptr, 0, nullptr) : nullptr;
    if (!thread) {
        Log("Restart cover: off (%lu)", GetLastError());
        return;
    }
    CloseHandle(thread);
    SetEnv(BB_COVER_HOST_ENV, pid);
}

void GameStarted(unsigned long pid) {
    bool up = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        ++g_state.starts;
        g_state.pid = pid;
        g_state.started = Clock::now();
        g_state.running = true;
        up = g_state.up;
    }
    // a late "up" for an old game that stopped waiting must not answer this game's ask
    if (g_up) ResetEvent(g_up);
    // under the cover: the new game may take the foreground when it shows its window
    if (up) AllowSetForegroundWindow(pid);
}

void GameEnded() {
    std::lock_guard<std::mutex> lock(g_state.mu);
    g_state.running = false;
}

void NextStart(bool relaunch) {
    std::string token;
    {
        std::lock_guard<std::mutex> lock(g_state.mu);
        if (relaunch && g_state.up) token = g_state.token;
        else if (g_state.up) g_state.end_asked = true;
    }
    if (token.empty()) UnsetEnv(BB_RESTART_COVER_ENV);
    else SetEnv(BB_RESTART_COVER_ENV, token);
}

} // namespace start::cover
