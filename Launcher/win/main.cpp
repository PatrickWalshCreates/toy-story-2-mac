/* SPDX-License-Identifier: GPL-3.0-or-later
 * The launcher on Windows 10 and 11: the page in ui/ shown by Windows' own web view (WebView2), and what it asks for. It
 * looks and works like the Mac's (Library.swift, main.swift). From the launchers of NFS Classics PC and Deer Avenger 3D, see NOTICE.
 * Beside the program: kit\, port\, ui\, build_game.py, build_win.py, WebView2Loader.dll.
 * --build <iso>, --play: for test.sh, do that at once. --crashed: the game reopens the launcher so (runtime/start.c). */
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include "webview2.h"

typedef std::wstring W;
static const wchar_t *const kName = L"Buzz Lightyear to the Rescue", *const kClass = L"BuzzToTheRescueLauncher";
enum { WM_RUN = WM_APP + 1, WM_AGAIN, TIMER_LEAVE = 1, WIDTH = 720, HEIGHT = 610 };

static HWND g_window;
static WvController *g_controller;
static WvView *g_view;
static W g_here, g_root;                        /* the program's folder; %LOCALAPPDATA%\Toy Story 2 Buzz Lightyear */
static HANDLE g_job;                            /* the running build: everything it starts, null none */
static bool g_cancelled, g_playing;
static W g_problem, g_start;                    /* shown on the page; what the command line asked for */

/* ---------------------------------------------------------------- text, files */
static W wide(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    W w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static W quoted(const W &s) {                   /* a JSON string */
    W o = L"\"";
    for (wchar_t c : s) {
        if (c == L'"' || c == L'\\') { o += L'\\'; o += c; }
        else if (c < 32) { wchar_t b[8]; swprintf(b, 8, L"\\u%04x", c); o += b; }
        else o += c;
    }
    return o + L"\"";
}
static std::string slurp(const W &path) {
    std::string s;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return s;
    char b[8192];
    DWORD n;
    while (ReadFile(f, b, sizeof b, &n, nullptr) && n) s.append(b, n);
    CloseHandle(f);
    return s;
}
static bool exists(const W &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
static W env(const wchar_t *name) {
    wchar_t b[32768];
    DWORD n = GetEnvironmentVariableW(name, b, 32768);
    return W(b, n < 32768 ? n : 0);
}
/* one flat JSON object: its strings, numbers and words, each as text; what is nested is passed over */
static std::map<W, W> parse(const W &s) {
    std::map<W, W> out;
    size_t i = 0;
    int depth = 0;
    W key;
    bool value = false;
    while (i < s.size()) {
        wchar_t c = s[i];
        if (c == L'"') {
            W t;
            for (i++; i < s.size() && s[i] != L'"'; i++) {
                if (s[i] != L'\\') { t += s[i]; continue; }
                if (++i >= s.size()) break;
                switch (s[i]) {
                case L'n': t += L'\n'; break;
                case L't': t += L'\t'; break;
                case L'r': t += L'\r'; break;
                case L'b': case L'f': break;
                case L'u': t += (wchar_t)wcstoul(s.substr(i + 1, 4).c_str(), nullptr, 16); i += 4; break;
                default: t += s[i];
                }
            }
            i++;
            if (depth == 1) { if (value) { out.emplace(key, t); value = false; } else key = t; }
        } else if (c == L'{' || c == L'[') { depth++; i++; }
        else if (c == L'}' || c == L']') { depth--; i++; if (depth == 1) value = false; }
        else if (c == L':') { if (depth == 1) value = true; i++; }
        else if (c == L',' || iswspace(c)) i++;
        else {
            size_t j = i;
            while (j < s.size() && !wcschr(L",}] \t\r\n", s[j])) j++;
            if (depth == 1 && value) { out.emplace(key, s.substr(i, j - i)); value = false; }
            i = j;
        }
    }
    return out;
}

/* ---------------------------------------------------------------- where things are */
static W data(const wchar_t *p) { return g_root + L"\\" + p; }
static W program() { return data(L"Game\\Toy Story 2.exe"); }
static W setting(const wchar_t *key, const wchar_t *otherwise) {
    wchar_t b[128];
    GetPrivateProfileStringW(L"launcher", key, otherwise, b, 128, data(L"launcher.ini").c_str());
    return b;
}
static void set(const wchar_t *key, const W &v) { WritePrivateProfileStringW(L"launcher", key, v.c_str(), data(L"launcher.ini").c_str()); }

/* logs\launcher.log: how the window came up, for when it did not */
static void note(const char *what, HRESULT hr = S_OK) {
    HANDLE f = CreateFileW(data(L"logs\\launcher.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[300];
    DWORD n = (DWORD)snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d %s: %08lx\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, what,
                              (unsigned long)hr);
    WriteFile(f, b, std::min(n, (DWORD)sizeof b - 1), &n, nullptr);
    CloseHandle(f);
}

/* ---------------------------------------------------------------- to the page */
static void send(const W &json) { if (g_view) g_view->PostWebMessageAsJson(json.c_str()); }
/* this player's game, if it is open */
static DWORD running() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = {};
    e.dwSize = sizeof e;
    DWORD found = 0;
    for (BOOL ok = Process32FirstW(s, &e); ok && !found; ok = Process32NextW(s, &e)) {
        if (lstrcmpiW(e.szExeFile, L"Toy Story 2.exe")) continue;
        wchar_t path[32768];
        DWORD n = 32768;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (p && QueryFullProcessImageNameW(p, 0, path, &n) && !lstrcmpiW(path, program().c_str())) found = e.th32ProcessID;
        if (p) CloseHandle(p);
    }
    CloseHandle(s);
    return found;
}
static std::string trimmed(std::string s) {
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    return s;
}
static void state() {
    bool ready = exists(program());
    W now = parse(wide(slurp(g_here + L"\\port\\discs.json")))[L"build"];
    bool old = ready && wide(trimmed(slurp(data(L"Game\\build.txt")))) != now;
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    bool picture = GetFileAttributesExW(data(L"toy2.bmp").c_str(), GetFileExInfoStandard, &a);
    W url;
    if (picture) {
        url = L"file:///";
        for (wchar_t c : data(L"toy2.bmp")) url += c == L'\\' ? W(L"/") : c == L' ' ? W(L"%20") : c == L'%' ? W(L"%25") : c == L'#' ? W(L"%23") : W(1, c);
        url += L"?" + std::to_wstring(a.ftLastWriteTime.dwLowDateTime);
    }
    RECT room = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &room, 0);
    UINT dpi = GetDpiForWindow(g_window);
    send(L"{\"type\":\"state\",\"phase\":" + quoted(g_job ? L"building" : g_playing ? L"playing" : ready ? L"ready" : L"needsDisc") +
         L",\"outdated\":" + (old ? L"true" : L"false") + L",\"picture\":" + quoted(url) + L",\"problem\":" + quoted(g_problem) +
         L",\"screen\":" + quoted(setting(L"screen", L"1280x720")) + L",\"sound\":" + quoted(setting(L"sound", L"1")) +
         L",\"width\":" + std::to_wstring(MulDiv(room.right - room.left, 96, (int)dpi)) + L",\"height\":" + std::to_wstring(MulDiv(room.bottom - room.top, 96, (int)dpi)) + L"}");
}
static void problem(const W &text) {
    g_problem = text;
    if (!text.empty()) note(("problem: " + std::string(text.begin(), text.end())).substr(0, 200).c_str());
    state();
}

/* ---------------------------------------------------------------- building */
static void later(std::function<void()> f) { PostMessageW(g_window, WM_RUN, 0, (LPARAM) new std::function<void()>(std::move(f))); }
static W arg(const W &a) {                      /* one argument, quoted as the C library reads it */
    W o = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { slashes++; continue; }
        o.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        o += c;
    }
    o.append(2 * slashes, L'\\');
    return o + L"\"";
}
static void remove_folder(const W &path) {
    if (!exists(path)) return;
    W p = path + W(1, 0);                       /* the list ends with an empty name */
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = p.c_str();
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}
static void line(const W &l) {
    if (!l.compare(0, 2, L"P ")) {
        size_t sp = l.find(L' ', 2);
        if (sp != W::npos) send(L"{\"type\":\"progress\",\"percent\":" + std::to_wstring(_wtoi(l.c_str() + 2)) + L",\"step\":" + quoted(l.substr(sp + 1)) + L"}");
    } else if (!l.compare(0, 2, L"T ")) state();
    else if (!l.compare(0, 2, L"E ")) g_problem = l.substr(2);
}
static void built(DWORD status, const std::string &log) {
    if (!g_job) return;
    TerminateJobObject(g_job, 1);
    CloseHandle(g_job);
    g_job = nullptr;
    HANDLE f = CreateFileW(data(L"logs\\build.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, log.data(), (DWORD)log.size(), &n, nullptr); CloseHandle(f); }
    if (status) remove_folder(data(L"Build"));  /* the installed game is only replaced by a finished build */
    if (g_cancelled) g_problem.clear();
    else if (status && g_problem.empty()) g_problem = L"The build stopped unexpectedly.";
    note(g_cancelled ? "cancelled" : status ? "build failed" : "ready", (HRESULT)status);
    problem(g_problem);
    if (GetForegroundWindow() != g_window) FlashWindow(g_window, TRUE);
}
static void build(const W &disc) {
    if (g_job || g_playing) return;
    if (running()) { problem(L"Quit the game first, then update it."); return; }
    g_problem.clear();
    g_cancelled = false;
    W py = g_here + L"\\kit\\python\\python.exe", cmd = arg(py) + L" -X utf8 -u " + arg(g_here + L"\\build_win.py");
    for (const W &a : { g_here, disc, data(L"Build"), data(L"Game"), data(L"toy2.bmp") }) cmd += L" " + arg(a);
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE in, out;
    if (!CreatePipe(&in, &out, &sa, 0)) return;
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(py.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, g_here.c_str(), &si, &pi);
    CloseHandle(out);
    CloseHandle(nul);
    if (!ok) { CloseHandle(in); problem(L"The launcher's own files are not complete. Install it again."); return; }
    g_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;      /* the launcher ends: its build too */
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    note("building");
    state();
    std::thread([=] {
        std::string all, part;
        char b[4096];
        DWORD n, status = 1;
        while (ReadFile(in, b, sizeof b, &n, nullptr) && n) {
            all.append(b, n);
            part.append(b, n);
            for (size_t end; (end = part.find('\n')) != std::string::npos; part.erase(0, end + 1)) {
                W l = wide(trimmed(part.substr(0, end)));
                later([=] { line(l); });
            }
        }
        CloseHandle(in);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &status);
        CloseHandle(pi.hProcess);
        later([=] { built(status, all); });
    }).detach();
}
static void cancel() {
    if (!g_job) return;
    g_cancelled = true;
    TerminateJobObject(g_job, 1);
}
static void pick() {
    if (g_job || g_playing) return;
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void **)&d))) return;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    COMDLG_FILTERSPEC types[] = { { L"Disc images", L"*.iso;*.cdr;*.bin" }, { L"All files", L"*.*" } };
    d->SetFileTypes(2, types);
    d->SetTitle(L"Choose an ISO image of your Toy Story 2 disc");
    d->SetOkButtonLabel(L"Build Game");
    W path;
    IShellItem *item = nullptr;
    wchar_t *p = nullptr;
    if (SUCCEEDED(d->Show(g_window)) && SUCCEEDED(d->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) path = p;
    CoTaskMemFree(p);
    if (item) item->Release();
    d->Release();
    if (!path.empty()) build(path);
}

/* ---------------------------------------------------------------- playing */
static void explain_crash() {
    std::string log = slurp(data(L"Toy Story 2\\logs\\game.log"));
    CopyFileW(data(L"Toy Story 2\\logs\\game.log").c_str(), data(L"logs\\last-crash.log").c_str(), FALSE);      /* the next start replaces it */
    W text = L"The game stopped unexpectedly. Anything since your last save may be lost.";
    size_t at = log.rfind("fatal: ");
    if (at != std::string::npos) text += L"\n" + wide(trimmed(log.substr(at + 7, std::min(log.find('\n', at) - at - 7, (size_t)200))));
    problem(text);
}
static void leave() { note("closed"); PostMessageW(g_window, WM_CLOSE, 0, 0); }
static void play() {
    if (g_job || g_playing) return;
    if (!exists(program())) { state(); return; }
    g_problem.clear();
    if (DWORD open = running()) {               /* back to the game that is open */
        for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid == open && IsWindowVisible(w)) { ShowWindow(w, IsIconic(w) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(w); break; }
        }
        leave();
        return;
    }
    W screen = setting(L"screen", L"1280x720");
    bool full = screen == L"full";
    SetEnvironmentVariableW(L"NFSPC_FULLSCREEN", full ? L"1" : L"0");
    SetEnvironmentVariableW(L"NFSPC_WINDOW_SIZE", full ? L"1280x720" : screen.c_str());
    SetEnvironmentVariableW(L"NFSPC_MUTE", setting(L"sound", L"1") == L"1" ? L"0" : L"1");
    SetEnvironmentVariableW(L"TOY2_GAME", L"toy2");
    wchar_t self[32768];
    GetModuleFileNameW(nullptr, self, 32768);
    SetEnvironmentVariableW(L"TOY2_LAUNCHER", self);      /* reopened with --crashed */
    W cmd = arg(program());
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(program().c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, data(L"Game").c_str(), &si, &pi)) {
        wchar_t *text = nullptr;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, GetLastError(), 0, (LPWSTR)&text, 0, nullptr);
        problem(W(L"The game couldn\u2019t start: ") + (text ? text : L"unknown error"));
        LocalFree(text);
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    g_playing = true;
    note("playing");
    state();
    /* From here on the game looks after itself. The wait is for one that can't even start. */
    SetTimer(g_window, TIMER_LEAVE, 3000, nullptr);
    HANDLE p = pi.hProcess;
    std::thread([p] {
        DWORD status = 0;
        WaitForSingleObject(p, INFINITE);
        GetExitCodeProcess(p, &status);
        CloseHandle(p);
        later([status] {
            KillTimer(g_window, TIMER_LEAVE);
            g_playing = false;
            if (status <= 1) { leave(); return; }           /* the game itself ends with 1 */
            SetForegroundWindow(g_window);
            explain_crash();
        });
    }).detach();
}
static void remove_game() {
    if (MessageBoxW(g_window, L"Move the built game to the Recycle Bin?\n\nYour saves are kept. You can build the game again from your disc image.", kName,
                    MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;
    if (running()) { problem(L"Quit the game first, then remove it."); return; }
    W p = data(L"Game") + W(1, 0);
    SHFILEOPSTRUCTW op = {};
    op.hwnd = g_window;
    op.wFunc = FO_DELETE;
    op.pFrom = p.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION;
    SHFileOperationW(&op);
    problem(L"");
}
static void show(const wchar_t *folder) {
    SHCreateDirectoryExW(nullptr, data(folder).c_str(), nullptr);
    ShellExecuteW(g_window, L"open", data(folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

/* ---------------------------------------------------------------- files dropped on the window
 * The web view is other programs' windows inside this one: it is told to take no files, and this target is put on it. */
struct DropTarget final : IDropTarget {
    static W file(IDataObject *o) {
        FORMATETC f = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM m;
        W path;
        if (FAILED(o->GetData(&f, &m))) return path;
        HDROP d = (HDROP)m.hGlobal;
        path.resize(DragQueryFileW(d, 0, nullptr, 0) + 1);
        path.resize(DragQueryFileW(d, 0, &path[0], (UINT)path.size()));
        ReleaseStgMedium(&m);
        return path;
    }
    bool ours = false;
    static void over(bool on) { send(W(L"{\"type\":\"over\",\"on\":") + (on ? L"true}" : L"false}")); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id != IID_IUnknown && id != IID_IDropTarget) { *out = nullptr; return E_NOINTERFACE; }
        *out = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }                         /* one, for the whole run */
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *o, DWORD, POINTL, DWORD *effect) override {
        ours = !g_job && !g_playing && !file(o).empty();
        *effect = ours ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (ours) over(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD *effect) override { *effect = ours ? DROPEFFECT_COPY : DROPEFFECT_NONE; return S_OK; }
    HRESULT STDMETHODCALLTYPE DragLeave() override { if (ours) over(false); return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject *o, DWORD, POINTL, DWORD *effect) override {
        *effect = ours ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (!ours) return S_OK;
        over(false);
        W path = file(o);
        if (!path.empty()) later([path] { build(path); });
        return S_OK;
    }
};
static DropTarget g_drop;
static BOOL CALLBACK take_drops(HWND w, LPARAM) {
    RevokeDragDrop(w);
    RegisterDragDrop(w, &g_drop);
    return TRUE;
}

/* ---------------------------------------------------------------- from the page */
static void message(const W &json) {
    std::map<W, W> m = parse(json);
    W cmd = m[L"cmd"];
    if (cmd == L"ready") {
        note("page ready");
        take_drops(g_window, 0);
        EnumChildWindows(g_window, take_drops, 0);
        state();
        W start = g_start;
        g_start.clear();
        if (start == L"--crashed") explain_crash();
        else if (start == L"--play") later(play);
        else if (!start.empty()) later([start] { build(start); });
    }
    else if (cmd == L"set") for (const wchar_t *k : { L"screen", L"sound" }) { if (m.count(k)) set(k, m[k]); }
    else if (cmd == L"pick") later(pick);       /* a dialog must not run inside the page's call */
    else if (cmd == L"cancel") cancel();
    else if (cmd == L"play") later(play);
    else if (cmd == L"saves") show(L"Toy Story 2");
    else if (cmd == L"logs") show(L"logs");
    else if (cmd == L"remove") later(remove_game);
    else if (cmd == L"dismiss") problem(L"");
}

/* ---------------------------------------------------------------- the window */
static void fit() {
    if (!g_controller) return;
    RECT r;
    GetClientRect(g_window, &r);
    g_controller->put_Bounds(r);
}
static const DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
static SIZE outer(UINT dpi) {                   /* the page's 720 x 610 points, with the window's frame */
    RECT r = { 0, 0, MulDiv(WIDTH, (int)dpi, 96), MulDiv(HEIGHT, (int)dpi, 96) };
    AdjustWindowRectExForDpi(&r, kStyle, FALSE, 0, dpi);
    return { r.right - r.left, r.bottom - r.top };
}
static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_RUN: { auto *f = (std::function<void()> *)lp; (*f)(); delete f; return 0; }
    case WM_AGAIN: if (IsIconic(w)) ShowWindow(w, SW_RESTORE); SetForegroundWindow(w); return 0;
    case WM_TIMER: if (wp == TIMER_LEAVE) { KillTimer(w, TIMER_LEAVE); if (g_playing) leave(); } return 0;
    case WM_SIZE:
        if (g_controller) g_controller->put_IsVisible(wp != SIZE_MINIMIZED);
        fit();
        return 0;
    case WM_MOVE: if (g_controller) g_controller->NotifyParentWindowPositionChanged(); return 0;
    case WM_SETFOCUS: if (g_controller) g_controller->MoveFocus(0); return 0;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(w, &r);
        static HBRUSH night = CreateSolidBrush(RGB(8, 15, 38));
        FillRect((HDC)wp, &r, night);
        return 1;
    }
    case WM_CLOSE:
        if (g_job && MessageBoxW(w, L"The game is still being built. Closing the launcher stops it; you can start it again later.\n\nClose it?", kName,
                                 MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
        if (g_job) {
            CloseHandle(g_job);
            g_job = nullptr;
            Sleep(300);                         /* its programs let go of their files */
            remove_folder(data(L"Build"));
        }
        if (g_controller) g_controller->Close();
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void no_web_view() {
    if (MessageBoxW(g_window, L"The launcher needs Microsoft Edge WebView2, a part of Windows that is missing on this PC. It's free, from Microsoft.\n\n"
                              L"Open the download page? Choose \"Evergreen Bootstrapper\", then start the launcher again.",
                    kName, MB_OKCANCEL | MB_ICONINFORMATION) == IDOK)
        ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/#download", nullptr, nullptr, SW_SHOWNORMAL);
    DestroyWindow(g_window);
}
static W page_url() {                           /* file:///C:/.../ui/index.html, escaped */
    W out = L"file:///";
    for (wchar_t c : g_here + L"\\ui\\index.html") {
        if (c == L'\\') out += L'/';
        else if (c == L' ') out += L"%20";
        else if (c == L'%') out += L"%25";
        else if (c == L'#') out += L"%23";
        else if (c == L'?') out += L"%3F";
        else out += c;
    }
    return out;
}
static HRESULT made(HRESULT hr, WvController *c) {
    note("web view", hr);
    if (!c) { later(no_web_view); return S_OK; }
    c->AddRef();
    g_controller = c;
    c->get_CoreWebView2(&g_view);
    WvController4 *c4 = nullptr;
    if (SUCCEEDED(c->QueryInterface(kController4, (void **)&c4)) && c4) {
        c4->put_DefaultBackgroundColor({ 255, 8, 15, 38 });
        c4->put_AllowExternalDrop(FALSE);
        c4->Release();
    }
    WvSettings *s = nullptr;
    if (SUCCEEDED(g_view->get_Settings(&s)) && s) {
        s->put_IsStatusBarEnabled(FALSE);
        s->put_AreDevToolsEnabled(FALSE);
        s->put_AreDefaultContextMenusEnabled(FALSE);
        s->put_IsZoomControlEnabled(FALSE);
        s->Release();
    }
    WvToken t;
    g_view->add_WebMessageReceived(wv_handler(kOnMessage, [](void *, void *a) -> HRESULT {
        wchar_t *json = nullptr;
        if (SUCCEEDED(((WvMessageArgs *)a)->get_WebMessageAsJson(&json)) && json) message(json);
        CoTaskMemFree(json);
        return S_OK;
    }), &t);
    g_view->add_NavigationStarting(wv_handler(kOnNavigation, [](void *, void *a) -> HRESULT {      /* only the launcher's own page */
        wchar_t *uri = nullptr;
        ((WvNavigationArgs *)a)->get_Uri(&uri);
        if (!uri || _wcsnicmp(uri, L"file:///", 8)) ((WvNavigationArgs *)a)->put_Cancel(TRUE);
        CoTaskMemFree(uri);
        return S_OK;
    }), &t);
    fit();
    note("navigate", g_view->Navigate(page_url().c_str()));
    c->MoveFocus(0);
    return S_OK;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    int count = 0;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (count > 1) g_start = !lstrcmpW(args[1], L"--build") && count > 2 ? args[2] : args[1];
    if (!exists(g_start) && g_start != L"--crashed" && g_start != L"--play") g_start.clear();
    CreateMutexW(nullptr, FALSE, L"Local\\BuzzToTheRescueLauncher");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {           /* one that is open learns of a crash by itself */
        HWND other = FindWindowW(kClass, nullptr);
        if (other) { AllowSetForegroundWindow(ASFW_ANY); PostMessageW(other, WM_AGAIN, 0, 0); }
        return 0;
    }
    OleInitialize(nullptr);
    wchar_t path[32768];
    GetModuleFileNameW(nullptr, path, 32768);
    g_here = path;
    g_here.resize(g_here.rfind(L'\\'));
    g_root = env(L"LOCALAPPDATA") + L"\\Toy Story 2 Buzz Lightyear";
    SHCreateDirectoryExW(nullptr, data(L"logs").c_str(), nullptr);
    if (g_start != L"--crashed") DeleteFileW(data(L"logs\\launcher.log").c_str());
    if (!running()) remove_folder(data(L"Build"));          /* left by a PC that went off */

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    RECT area = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    SIZE size = outer(GetDpiForSystem());
    g_window = CreateWindowExW(0, kClass, kName, kStyle, area.left + (area.right - area.left - size.cx) / 2,
                               area.top + (area.bottom - area.top - size.cy) / 2, size.cx, size.cy, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    COLORREF bar = RGB(8, 15, 38);
    typedef HRESULT (WINAPI *Attribute)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (Attribute a = dwm ? (Attribute)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr) {
        a(g_window, 20, &dark, sizeof dark);         /* a dark title bar; its color on Windows 11 */
        a(g_window, 35, &bar, sizeof bar);
    }
    ShowWindow(g_window, show);
    UpdateWindow(g_window);
    if (g_start == L"--crashed") SetForegroundWindow(g_window);

    HMODULE loader = LoadLibraryW((g_here + L"\\WebView2Loader.dll").c_str());
    WvCreate create = loader ? (WvCreate)(void *)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    HRESULT hr = create ? create(nullptr, data(L"WebView2").c_str(), nullptr, wv_handler(kOnEnvironment, [](void *hr, void *e) -> HRESULT {
        note("environment", (HRESULT)(LONG_PTR)hr);
        if (!e) { later(no_web_view); return S_OK; }
        return ((WvEnvironment *)e)->CreateCoreWebView2Controller(g_window, wv_handler(kOnController, [](void *hr, void *c) -> HRESULT { return made((HRESULT)(LONG_PTR)hr, (WvController *)c); }));
    })) : E_FAIL;
    note(loader ? "started" : "no WebView2Loader.dll", hr);
    if (FAILED(hr)) later(no_web_view);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
