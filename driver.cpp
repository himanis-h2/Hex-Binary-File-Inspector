// driver.cpp - automated GUI test for the hexbin.exe Ctrl+I inspector toggle bug.
//
// Launches hexbin.exe, injects real keystrokes with SendInput, and checks
// whether the Data Inspector panel (an EDIT child window) toggles correctly.
//
// Usage: driver.exe [path-to-hexbin.exe]
// Exit code 0 = toggle works (visible after 1st Ctrl+I, hidden after 2nd).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdarg>

static void SendCtrlPlus(BYTE vkey) {
    INPUT in[4] = {};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_CONTROL;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vkey;
    in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = vkey; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = VK_CONTROL; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

static void SendEscape() {
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_ESCAPE;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_ESCAPE; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

static HWND FindInspector(HWND parent) {
    // The inspector is the only EDIT-class child of the main window.
    return FindWindowExW(parent, nullptr, L"EDIT", nullptr);
}

// Force `h` to become the foreground/active window even from a background
// process, using the classic AttachThreadInput trick.
static void ForceForeground(HWND h) {
    if (!h) return;
    HWND fg = GetForegroundWindow();
    DWORD fgTid = 0;
    if (fg) fgTid = GetWindowThreadProcessId(fg, nullptr);
    DWORD myTid = GetCurrentThreadId();
    BOOL attached = FALSE;
    if (fgTid && fgTid != myTid) attached = AttachThreadInput(myTid, fgTid, TRUE);
    SetForegroundWindow(h);
    BringWindowToTop(h);
    SetFocus(h);
    if (attached) AttachThreadInput(myTid, fgTid, FALSE);
}

static bool WaitVisible(HWND h, int timeout_ms) {
    for (int t = 0; t < timeout_ms; t += 50) {
        if (h && IsWindowVisible(h)) return true;
        Sleep(50);
    }
    return false;
}

static bool WaitHidden(HWND h, int timeout_ms) {
    for (int t = 0; t < timeout_ms; t += 50) {
        if (!h || !IsWindowVisible(h)) return true;
        Sleep(50);
    }
    return false;
}

// Dismiss any modal dialog (#32770) with Escape, retrying until it is gone.
// A single Escape can be lost if it arrives before the dialog takes focus.
static bool DismissDialog() {
    Sleep(250); // let the dialog initialize and take focus
    for (int round = 0; round < 4; ++round) {
        SendEscape();
        for (int t = 0; t < 40; ++t) {
            if (!FindWindowW(L"#32770", nullptr)) return true;
            Sleep(50);
        }
    }
    return FindWindowW(L"#32770", nullptr) == nullptr;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    FILE* log = nullptr;
    fopen_s(&log, "driver_log.txt", "w");
    auto LOG = [&](const char* fmt, ...) {
        va_list ap; va_start(ap, fmt);
        vfprintf(stdout, fmt, ap);
        va_end(ap);
        if (log) { va_start(ap, fmt); vfprintf(log, fmt, ap); va_end(ap); fflush(log); }
        fflush(stdout);
    };
    printf("driver starting\n");
    wchar_t exeBuf[32768];
    const wchar_t* exe;
    if (argc > 1) {
        // Copy the path argument into a mutable wide buffer.
        MultiByteToWideChar(CP_ACP, 0, argv[1], -1, exeBuf, 32768);
        exe = exeBuf;
    } else {
        // Use a stack copy rather than a const .rdata literal: passing a
        // literal buffer to CreateProcessW from this harness AVs in
        // KERNELBASE on this machine (environment quirk).
        wcscpy_s(exeBuf, 32768, L"hexbin.exe");
        exe = exeBuf;
    }
    printf("exe path resolved\n");

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, const_cast<wchar_t*>(exe), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        printf("CreateProcess failed (%lu)\n", GetLastError());
        return 2;
    }
    printf("process created, pid=%lu\n", pi.dwProcessId);

    HWND main = nullptr;
    for (int t = 0; t < 50 && !main; ++t) { main = FindWindowW(L"HexbinMain", nullptr); if (!main) Sleep(100); }
    printf("findwindow done, main=%p\n", (void*)main);
    if (!main) { printf("FAIL: main window not found\n"); TerminateProcess(pi.hProcess, 0); return 2; }
    Sleep(600);
    printf("foregrounding\n");

    // Make sure the app owns the foreground so SendInput reaches it.
    ForceForeground(main);
    Sleep(600);
    printf("foreground now: %p (main=%p)\n", (void*)GetForegroundWindow(), (void*)main);
    printf("sending first Ctrl+I\n");

    HWND insp = FindInspector(main);
    printf("inspector hwnd=%p initially visible=%d\n", (void*)insp, insp ? IsWindowVisible(insp) : -1);

    int fails = 0;

    // --- Test 1: Ctrl+I opens the panel.
    SendCtrlPlus('I');
    bool opened = WaitVisible(insp, 2000);
    printf("after 1st Ctrl+I: inspector visible = %d  [%s]\n", opened, opened ? "OK" : "FAIL");
    if (!opened) fails++;
    Sleep(300);

    // --- Test 2: Ctrl+I closes the panel again (the reported bug).
    SendCtrlPlus('I');
    bool closed = WaitHidden(insp, 2000);
    printf("after 2nd Ctrl+I: inspector visible = %d  [%s]\n", !closed, closed ? "OK" : "FAIL");
    if (!closed) fails++;
    Sleep(300);

    // --- Test 3: third Ctrl+I opens it again (round-trip stability).
    SendCtrlPlus('I');
    bool opened3 = WaitVisible(insp, 2000);
    printf("after 3rd Ctrl+I: inspector visible = %d  [%s]\n", opened3, opened3 ? "OK" : "FAIL");
    if (!opened3) fails++;
    Sleep(300);

    // --- Test 4: close it, then verify Ctrl+O still brings up a dialog while
    //     focus could be on the inspector, and Escape dismisses the prompt.
    SendCtrlPlus('I');
    WaitHidden(insp, 2000);

    // Open the panel once more so focus lands on the EDIT child, then use
    // Ctrl+H (jump prompt) from there - another accelerator that must work.
    SendCtrlPlus('I');
    WaitVisible(insp, 2000);
    SendCtrlPlus('H');
    bool dlg = false;
    for (int t = 0; t < 40 && !dlg; ++t) {
        dlg = (FindWindowW(L"#32770", nullptr) != nullptr);
        if (!dlg) Sleep(50);
    }
    printf("Ctrl+H from inspector focus: prompt dialog present = %d  [%s]\n", dlg, dlg ? "OK" : "FAIL");
    if (!dlg) fails++;
    if (!DismissDialog()) { printf("Ctrl+H dialog could not be dismissed\n"); fails++; }

    // Ctrl+F (ASCII search prompt) must also work while the inspector EDIT
    // holds focus.
    SendCtrlPlus('F');
    dlg = false;
    for (int t = 0; t < 40 && !dlg; ++t) {
        dlg = (FindWindowW(L"#32770", nullptr) != nullptr);
        if (!dlg) Sleep(50);
    }
    printf("Ctrl+F from inspector focus: prompt dialog present = %d  [%s]\n", dlg, dlg ? "OK" : "FAIL");
    if (!dlg) fails++;
    if (!DismissDialog()) { printf("Ctrl+F dialog could not be dismissed\n"); fails++; }

    // Ctrl+O (open file dialog) must also work while the inspector EDIT
    // holds focus.
    SendCtrlPlus('O');
    dlg = false;
    for (int t = 0; t < 40 && !dlg; ++t) {
        dlg = (FindWindowW(L"#32770", nullptr) != nullptr);
        if (!dlg) Sleep(50);
    }
    printf("Ctrl+O from inspector focus: file dialog present   = %d  [%s]\n", dlg, dlg ? "OK" : "FAIL");
    if (!dlg) fails++;
    if (!DismissDialog()) { printf("Ctrl+O dialog could not be dismissed\n"); fails++; }

    // Final round-trip: Ctrl+I must still close the panel after all of the above.
    SendCtrlPlus('I');
    bool finalClosed = WaitHidden(insp, 2000);
    printf("final Ctrl+I closes panel                = %d  [%s]\n", finalClosed, finalClosed ? "OK" : "FAIL");
    if (!finalClosed) fails++;

    // Clean up: leave the app in the closed-inspector state, then kill it.
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);

    printf(fails ? "\nDRIVER RESULT: FAIL (%d)\n" : "\nDRIVER RESULT: PASS\n", fails);
    return fails ? 1 : 0;
}