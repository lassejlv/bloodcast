#include "canvas.h"
#include <algorithm>
#include <map>
#include <memory>
#include <shellapi.h>
#include <windowsx.h>

// Menu bar commands live in the notification area on Windows. Icons there have no text, so a title becomes the
// tooltip and the first line of the menu.
enum { WM_TRAY = WM_APP + 3, WM_LINE };

struct Bar {
    std::wstring name;
    std::string shown;
    Json view;
    UINT id = 0;
    HICON icon = nullptr;
    HMENU menu = nullptr;
    std::vector<std::wstring> keys;
    std::vector<HBITMAP> images;
};

static HWND window;
static std::map<std::wstring, std::unique_ptr<Bar>> bars;
static UINT nextIcon = 1, taskbar;
static std::vector<std::wstring> host;
static bool hostLight, again;
static Bar *open;
static HANDLE liveInput;
static unsigned liveRun;

static void report(const std::wstring &text) { panel_emit_text(50, text.c_str()); }

extern "C" void bc_bar_host(const uint8_t *argv, size_t len, uint32_t light) {
    host.clear();
    std::wstring text = widen((const char *)argv, len);
    for (size_t at = 0; at <= text.size();) {
        size_t end = std::min(text.find(L'\n', at), text.size());
        host.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    hostLight = light != 0;
}

static std::wstring escaped(const std::wstring &text) {
    std::wstring out;
    for (wchar_t c : text) { if (c == L'&') out += L'&'; out += c == L'\t' || c == L'\n' ? L' ' : c; }
    return out;
}

static std::wstring lineOf(const Json &entry) {
    std::wstring line = escaped(entry[L"title"].text), keys = shortcutText(entry[L"shortcut"]);
    if (entry[L"subtitle"]) line += L"  " + escaped(entry[L"subtitle"].text);
    if (!keys.empty()) line += L"\t" + keys;
    return line;
}

static void fill(Bar &bar, HMENU menu, const Json &entries) {
    for (auto &entry : entries.items) {
        const Json &kind = entry[L"kind"];
        if (kind.is(L"separator")) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); continue; }
        if (kind.is(L"header")) { AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, escaped(entry[L"title"].text).c_str()); continue; }
        std::wstring line = lineOf(entry);
        bar.keys.push_back(entry[L"key"].text);
        UINT id = (UINT)bar.keys.size();
        if (kind.is(L"menu")) {
            HMENU inner = CreatePopupMenu();
            fill(bar, inner, entry[L"items"]);
            AppendMenuW(menu, MF_POPUP | MF_STRING | (entry[L"items"].size() ? 0 : MF_GRAYED), (UINT_PTR)inner, line.c_str());
            bar.keys[id - 1].clear();
        } else {
            // Holding Shift while the menu opens shows the alternates, which a Mac shows while Option is held.
            const Json &other = entry[L"alternate"];
            bool alternate = other && GetKeyState(VK_SHIFT) < 0;
            const Json &used = alternate ? other : entry;
            if (alternate) { bar.keys[id - 1] = other[L"key"].text; line = lineOf(other); }
            AppendMenuW(menu, MF_STRING | (used[L"key"] ? 0 : MF_GRAYED), id, line.c_str());
        }
        Source source = sourceFrom(entry[L"image"]);
        HBITMAP image = source ? bitmapOf(source, GetSystemMetrics(SM_CXSMICON), colorOf(GetSysColor(COLOR_MENUTEXT))) : nullptr;
        if (!image) continue;
        MENUITEMINFOW info = {sizeof info, MIIM_BITMAP};
        info.hbmpItem = image;
        SetMenuItemInfoW(menu, GetMenuItemCount(menu) - 1, TRUE, &info);
        bar.images.push_back(image);
    }
}

static void clearMenu(Bar &bar) {
    if (bar.menu) DestroyMenu(bar.menu);
    for (HBITMAP image : bar.images) DeleteObject(image);
    bar.menu = nullptr;
    bar.images.clear();
    bar.keys.clear();
}

static void buildMenu(Bar &bar) {
    clearMenu(bar);
    bar.menu = CreatePopupMenu();
    const std::wstring &title = bar.view[L"title"].text;
    if (!title.empty()) {
        AppendMenuW(bar.menu, MF_STRING | MF_DISABLED, 0, escaped(title).c_str());
        AppendMenuW(bar.menu, MF_SEPARATOR, 0, nullptr);
    }
    fill(bar, bar.menu, bar.view[L"items"]);
}

static void place(Bar &bar) {
    NOTIFYICONDATAW data = {sizeof data};
    data.hWnd = window;
    data.uID = bar.id ? bar.id : nextIcon;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = WM_TRAY;
    std::wstring title = bar.view[L"title"].text, about = bar.view[L"tooltip"].text;
    std::wstring tip = title.empty() ? about : about.empty() ? title : title + L"\n" + about;
    if (tip.empty()) tip = bar.name;
    wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
    // The taskbar follows the system's theme, not the launcher's.
    DWORD light = 0, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    Rgba plain = light ? Rgba{0.1f, 0.1f, 0.1f, 1} : Rgba{1, 1, 1, 1};
    Source source = sourceFrom(bar.view[L"image"]);
    if (!source) {
        source.kind = Source::Text;
        source.value = title.substr(0, title.size() < 3 ? title.size() : 2);
        if (source.value.empty()) { source.kind = Source::Symbol; source.value = L"Bolt"; }
    }
    HICON icon = iconOf(source, GetSystemMetrics(SM_CXSMICON), plain), old = bar.icon;
    data.hIcon = bar.icon = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
    if (bar.id) Shell_NotifyIconW(NIM_MODIFY, &data);
    else if (Shell_NotifyIconW(NIM_ADD, &data)) {
        bar.id = nextIcon++;
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
    }
    if (old) DestroyIcon(old);
}

static void remove(Bar &bar) {
    NOTIFYICONDATAW data = {sizeof data};
    data.hWnd = window;
    data.uID = bar.id;
    if (bar.id) Shell_NotifyIconW(NIM_DELETE, &data);
    if (bar.icon) DestroyIcon(bar.icon);
    clearMenu(bar);
}

static bool receive(Bar &bar, const std::string &data) {
    if (bar.shown == data) return false;
    Json view = JsonReader(data.data(), data.size()).read();
    if (view.kind != Json::Object) return false;
    bar.shown = data;
    bar.view = view;
    place(bar);
    return true;
}

// Reads what a command says while its menu is open. The app can't, because the menu keeps its loop busy.
struct Pipe { HANDLE output; HWND window; unsigned run; };
struct Said { unsigned run; std::string line; };

static DWORD WINAPI listen(void *context) {
    std::unique_ptr<Pipe> pipe((Pipe *)context);
    std::string pending;
    char chunk[8192];
    DWORD n;
    while (ReadFile(pipe->output, chunk, sizeof chunk, &n, nullptr) && n && pending.size() < (32 << 20)) {
        pending.append(chunk, n);
        for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) {
            Said *said = new Said{pipe->run, pending.substr(0, end)};
            if (!PostMessageW(pipe->window, WM_LINE, 0, (LPARAM)said)) delete said;
        }
    }
    CloseHandle(pipe->output);
    return 0;
}

static std::wstring argument(const std::wstring &text) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : text) {
        if (c == L'\\') { slashes++; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    return out.append(slashes * 2, L'\\') + L"\"";
}

static void startLive(const Bar &bar) {
    if (host.size() < 4) return;
    SECURITY_ATTRIBUTES shared = {sizeof shared, nullptr, TRUE};
    HANDLE theirInput, ourInput, theirOutput, ourOutput;
    if (!CreatePipe(&theirInput, &ourInput, &shared, 0)) return;
    if (!CreatePipe(&ourOutput, &theirOutput, &shared, 0)) { CloseHandle(theirInput); CloseHandle(ourInput); return; }
    SetHandleInformation(ourInput, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ourOutput, HANDLE_FLAG_INHERIT, 0);
    std::wstring command;
    for (auto &part : host) command += (command.empty() ? L"" : L" ") + argument(part);
    // Only these two handles go along, or the command would keep other pipes of the app open.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> space(size);
    STARTUPINFOEXW startup = {};
    startup.StartupInfo = {sizeof startup};
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = theirInput;
    startup.StartupInfo.hStdOutput = theirOutput;
    startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)space.data();
    HANDLE handles[] = {theirInput, theirOutput};
    PROCESS_INFORMATION process = {};
    BOOL ok = InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size) &&
              UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr) &&
              CreateProcessW(nullptr, &command[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process);
    CloseHandle(theirInput);
    CloseHandle(theirOutput);
    if (!ok) { CloseHandle(ourInput); CloseHandle(ourOutput); return; }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    std::string request = narrow(L"{\"op\":\"live\",\"id\":" + quoted(bar.name) + L",\"light\":" + (hostLight ? L"true" : L"false") + L"}\n");
    DWORD written;
    WriteFile(ourInput, request.data(), (DWORD)request.size(), &written, nullptr);
    liveInput = ourInput;
    HANDLE thread = CreateThread(nullptr, 0, listen, new Pipe{ourOutput, window, ++liveRun}, 0, nullptr);
    if (thread) CloseHandle(thread);
}

static void showMenu(Bar &bar, POINT at) {
    if (open) return;
    if (!bar.view[L"items"].size()) { report(L"refresh\t" + bar.name); return; }
    std::wstring name = bar.name;
    open = &bar;
    startLive(bar);
    SetForegroundWindow(window);
    UINT choice = 0;
    do {
        again = false;
        buildMenu(bar);
        choice = TrackPopupMenu(bar.menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, at.x, at.y, 0, window, nullptr);
    } while (again && !choice);
    PostMessageW(window, WM_NULL, 0, 0);
    bool kept = liveInput != nullptr;
    if (liveInput) CloseHandle(liveInput);
    liveInput = nullptr;
    liveRun++;
    std::wstring key = choice && choice <= bar.keys.size() ? bar.keys[choice - 1] : L"";
    open = nullptr;
    clearMenu(bar);
    if (!key.empty()) report(L"pick\t" + name + L"\t" + (GetKeyState(VK_CONTROL) < 0 ? L"right" : L"left") + L"\t" + key);
    else if (!kept) report(L"refresh\t" + name);
}

static bool sameRows(const Json &a, const Json &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (!(a.at(i)[L"kind"] == b.at(i)[L"kind"]) || !sameRows(a.at(i)[L"items"], b.at(i)[L"items"])) return false;
    return true;
}

static void retitle(Bar &bar, HMENU menu, const Json &entries, int at) {
    for (auto &entry : entries.items) {
        const Json &kind = entry[L"kind"];
        int row = at++;
        if (kind.is(L"separator")) continue;
        std::wstring line = kind.is(L"header") ? escaped(entry[L"title"].text) : lineOf(entry);
        MENUITEMINFOW info = {sizeof info, MIIM_ID | MIIM_SUBMENU};
        if (!GetMenuItemInfoW(menu, row, TRUE, &info)) return;
        if (info.wID && info.wID <= bar.keys.size() && !info.hSubMenu) bar.keys[info.wID - 1] = entry[L"key"].text;
        if (info.hSubMenu) retitle(bar, info.hSubMenu, entry[L"items"], 0);
        info.fMask = MIIM_STRING;
        info.dwTypeData = &line[0];
        SetMenuItemInfoW(menu, row, TRUE, &info);
    }
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_LINE) {
        std::unique_ptr<Said> said((Said *)l);
        if (!open || said->run != liveRun) return 0;
        Json reply = JsonReader(said->line.data(), said->line.size()).read();
        if (!reply[L"topic"].is(L"bar") || !reply[L"view"]) return 0;
        Json before = open->view;
        if (!receive(*open, narrow(reply[L"view"].text))) return 0;
        // The same rows with new text keep the highlight. Other rows need the menu to open again.
        if (sameRows(before[L"items"], open->view[L"items"]) && !!before[L"title"] == !!open->view[L"title"]) {
            const std::wstring &title = open->view[L"title"].text;
            if (!title.empty()) ModifyMenuW(open->menu, 0, MF_BYPOSITION | MF_STRING | MF_DISABLED, 0, escaped(title).c_str());
            retitle(*open, open->menu, open->view[L"items"], title.empty() ? 0 : 2);
            HWND menu = FindWindowW(L"#32768", nullptr);
            if (menu) InvalidateRect(menu, nullptr, TRUE);
        } else {
            again = true;
            EndMenu();
        }
        return 0;
    }
    if (msg == WM_TRAY) {
        UINT event = LOWORD(l), id = HIWORD(l);
        if (event != WM_CONTEXTMENU && event != NIN_SELECT && event != NIN_KEYSELECT) return 0;
        for (auto &pair : bars) if (pair.second->id == id) {
            showMenu(*pair.second, {GET_X_LPARAM(w), GET_Y_LPARAM(w)});
            break;
        }
        return 0;
    }
    // Explorer forgets all icons when it restarts.
    if (msg == taskbar && taskbar) {
        for (auto &pair : bars) { pair.second->id = 0; place(*pair.second); }
        return 0;
    }
    if (msg == WM_PICTURE) return SendMessageW(canvas_window(), msg, w, l);
    return DefWindowProcW(hwnd, msg, w, l);
}

extern "C" void bc_bar(const uint8_t *id, size_t len, const uint8_t *view, size_t view_len) {
    if (!window) {
        WNDCLASSW type = {};
        type.lpfnWndProc = proc;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"BloodcastTray";
        RegisterClassW(&type);
        taskbar = RegisterWindowMessageW(L"TaskbarCreated");
        window = CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"Bloodcast", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, type.hInstance, nullptr);
        if (!window) return;
    }
    std::wstring name = widen((const char *)id, len);
    auto found = bars.find(name);
    if (!view_len) {
        if (found == bars.end() || found->second.get() == open) return;
        remove(*found->second);
        bars.erase(found);
        return;
    }
    std::unique_ptr<Bar> &bar = bars[name];
    if (!bar) { bar.reset(new Bar); bar->name = name; }
    receive(*bar, std::string((const char *)view, view_len));
}

void tray_refresh(void) {
    for (auto &pair : bars) if (sourceFrom(pair.second->view[L"image"]).kind == Source::Address) place(*pair.second);
}

void tray_close(void) {
    for (auto &pair : bars) remove(*pair.second);
    bars.clear();
    if (window) DestroyWindow(window);
    window = nullptr;
    UnregisterClassW(L"BloodcastTray", GetModuleHandleW(nullptr));
}
