#include "pictures.h"
#include <algorithm>
#include <appmodel.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <powrprof.h>
#include <robuffer.h>
#include <roapi.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uiautomation.h>
#include <windows.foundation.h>
#include <windows.graphics.imaging.h>
#include <windows.management.deployment.h>
#include <windows.media.ocr.h>
#include <windows.security.cryptography.h>
#include <winioctl.h>
#include <wrl/wrappers/corewrappers.h>

using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;
namespace wf = ABI::Windows::Foundation;
namespace deploy = ABI::Windows::Management::Deployment;
namespace imagery = ABI::Windows::Graphics::Imaging;
namespace media = ABI::Windows::Media::Ocr;

enum { Done, Failed, Unavailable };
// The class keeps the app's old name, so a new copy finds an old one that still runs.
static const wchar_t shellClass[] = L"BloodcastShell", packaged[] = L"shell:AppsFolder\\";
static HWND shell;

// Applications

struct Uninstaller {
    HKEY root;
    REGSAM view;
    std::wstring key, name, command, quiet, folder, icon;
};

static std::wstring registryText(HKEY key, const wchar_t *name) {
    wchar_t text[2048];
    DWORD size = sizeof text;
    return RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text, &size) ? L"" : text;
}

static std::vector<Uninstaller> uninstallers() {
    std::vector<Uninstaller> found;
    const wchar_t *path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    const struct { HKEY root; REGSAM view; } places[] = {{HKEY_CURRENT_USER, 0}, {HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY}, {HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY}};
    for (auto &place : places) {
        HKEY list;
        if (RegOpenKeyExW(place.root, path, 0, KEY_READ | place.view, &list)) continue;
        wchar_t name[256];
        for (DWORD i = 0, n = ARRAYSIZE(name); !RegEnumKeyExW(list, i, name, &n, nullptr, nullptr, nullptr, nullptr); i++, n = ARRAYSIZE(name)) {
            HKEY key;
            if (RegOpenKeyExW(list, name, 0, KEY_READ, &key)) continue;
            DWORD system = 0, size = sizeof system;
            RegGetValueW(key, nullptr, L"SystemComponent", RRF_RT_REG_DWORD, nullptr, &system, &size);
            Uninstaller entry = {place.root, place.view, std::wstring(path) + L"\\" + name, registryText(key, L"DisplayName"),
                                 registryText(key, L"UninstallString"), L"", registryText(key, L"InstallLocation"), registryText(key, L"DisplayIcon")};
            RegCloseKey(key);
            if (system || entry.name.empty() || entry.command.empty()) continue;
            while (!entry.folder.empty() && (entry.folder.back() == L'\\' || entry.folder.back() == L'"')) entry.folder.pop_back();
            if (!entry.folder.empty() && entry.folder[0] == L'"') entry.folder.erase(0, 1);
            size_t comma = entry.icon.rfind(L',');
            if (comma != std::wstring::npos) entry.icon.resize(comma);
            entry.icon.erase(std::remove(entry.icon.begin(), entry.icon.end(), L'"'), entry.icon.end());
            found.push_back(entry);
        }
        RegCloseKey(list);
    }
    return found;
}

static std::wstring linkTarget(const std::wstring &path) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    wchar_t target[1024] = L"";
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) && SUCCEEDED(link.As(&file)) &&
        SUCCEEDED(file->Load(native_file(path).c_str(), STGM_READ))) link->GetPath(target, ARRAYSIZE(target), nullptr, 0);
    return target;
}

static bool within(const std::wstring &path, const std::wstring &folder) {
    return folder.size() > 3 && path.size() > folder.size() && path[folder.size()] == L'\\' && !_wcsnicmp(path.c_str(), folder.c_str(), folder.size());
}

// Finds what removes the app behind a Start menu link.
static const Uninstaller *remover(const std::vector<Uninstaller> &list, const std::wstring &link) {
    std::wstring file = native_file(link);
    std::wstring target = linkTarget(file), title = file.substr(file.find_last_of(L'\\') + 1);
    if (title.size() > 4) title.resize(title.size() - 4);
    wchar_t windows[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    if (target.empty() || within(target, windows)) return nullptr;
    for (auto &entry : list) if (!_wcsicmp(entry.name.c_str(), title.c_str())) return &entry;
    for (auto &entry : list) if (within(target, entry.folder) || !_wcsicmp(entry.icon.c_str(), target.c_str())) return &entry;
    for (auto &entry : list) if (!_wcsnicmp(entry.name.c_str(), title.c_str(), title.size()) && entry.name[title.size()] == L' ') return &entry;
    return nullptr;
}

// Lists apps from the Microsoft Store, which have no Start menu links.
static std::wstring storeApps() {
    std::wstring out = L"[";
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> list;
    ComPtr<IShellItem> item;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))) ||
        FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&list)))) return L"[]";
    while (list->Next(1, item.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        wchar_t *id = nullptr, *title = nullptr;
        item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id);
        item->GetDisplayName(SIGDN_NORMALDISPLAY, &title);
        const wchar_t *mark = id ? wcschr(id, L'!') : nullptr;
        if (mark && title && *title) {
            // Windows itself comes with apps that can't be removed.
            ComPtr<IShellItem2> details;
            std::wstring family(id, mark - id);
            bool own = !_wcsnicmp(family.c_str(), L"windows.", 8) || !_wcsnicmp(family.c_str(), L"Microsoft.Windows.", 18) || !_wcsnicmp(family.c_str(), L"MicrosoftWindows.", 17);
            out += (out.size() > 1 ? L"," : L"") + (L"{\"id\":" + quoted(packaged + std::wstring(id))) + L",\"title\":" + quoted(title) + (own ? L",\"removable\":false}" : L",\"removable\":true}");
        }
        CoTaskMemFree(id);
        CoTaskMemFree(title);
    }
    return out + L"]";
}

template <typename T> static bool wait(const ComPtr<T> &work, DWORD limit) {
    ComPtr<IAsyncInfo> info;
    AsyncStatus status = AsyncStatus::Started;
    if (!work || FAILED(work.As(&info))) return false;
    for (ULONGLONG end = GetTickCount64() + limit; SUCCEEDED(info->get_Status(&status)) && status == AsyncStatus::Started && GetTickCount64() < end;) Sleep(5);
    return status == AsyncStatus::Completed;
}

static uint32_t removePackage(const std::wstring &family) {
    ComPtr<IInspectable> object;
    ComPtr<deploy::IPackageManager> manager;
    UINT32 count = 0, length = 0;
    if (GetPackagesByPackageFamily(family.c_str(), &count, nullptr, &length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !count) return Failed;
    std::vector<PWSTR> names(count);
    std::vector<wchar_t> text(length);
    if (GetPackagesByPackageFamily(family.c_str(), &count, names.data(), &length, text.data()) ||
        FAILED(RoActivateInstance(HStringReference(RuntimeClass_Windows_Management_Deployment_PackageManager).Get(), &object)) || FAILED(object.As(&manager))) return Failed;
    for (PWSTR name : names) {
        ComPtr<__FIAsyncOperationWithProgress_2_Windows__CManagement__CDeployment__CDeploymentResult_Windows__CManagement__CDeployment__CDeploymentProgress> work;
        HString id;
        id.Set(name);
        if (FAILED(manager->RemovePackageAsync(id.Get(), &work)) || !wait(work, 100000)) return Failed;
    }
    return Done;
}

static bool exists(const Uninstaller &entry) {
    HKEY key;
    if (RegOpenKeyExW(entry.root, entry.key.c_str(), 0, KEY_READ | entry.view, &key)) return false;
    RegCloseKey(key);
    return true;
}

static HANDLE start(std::wstring command) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION process = {};
    if (CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        return process.hProcess;
    }
    if (GetLastError() != ERROR_ELEVATION_REQUIRED && command[0] == L'"') return nullptr;
    // Paths with spaces are often left unquoted, and most uninstallers ask for administrator rights.
    size_t split = command[0] == L'"' ? command.find(L'"', 1) : std::wstring::npos;
    std::wstring program, rest;
    if (split != std::wstring::npos) { program = command.substr(1, split - 1); rest = command.substr(split + 1); }
    else for (size_t at = command.find(L' ');; at = command.find(L' ', at + 1)) {
        std::wstring head = command.substr(0, at);
        if (PathFileExistsW(head.c_str()) || at == std::wstring::npos) { program = head; rest = at == std::wstring::npos ? L"" : command.substr(at); break; }
    }
    SHELLEXECUTEINFOW run = {sizeof run, SEE_MASK_NOCLOSEPROCESS};
    run.lpFile = program.c_str();
    run.lpParameters = rest.c_str();
    run.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&run) ? run.hProcess : nullptr;
}

static uint32_t uninstall(const std::wstring &id) {
    size_t prefix = wcslen(packaged);
    if (!id.compare(0, prefix, packaged)) return removePackage(id.substr(prefix, id.find(L'!') - prefix));
    auto list = uninstallers();
    const Uninstaller *entry = remover(list, id);
    if (!entry) return Failed;
    std::wstring command = entry->command;
    size_t install = StrStrIW(command.c_str(), L"msiexec") ? command.find(L"/I{") : std::wstring::npos;
    if (install != std::wstring::npos) command[install + 1] = L'X';
    HANDLE process = start(command);
    if (!process) return GetLastError() == ERROR_CANCELLED ? Unavailable : Failed;
    WaitForSingleObject(process, 110000);
    CloseHandle(process);
    // Some uninstallers go on in a second process after the first one ends.
    for (int i = 0; i < 20 && exists(*entry); i++) Sleep(250);
    return exists(*entry) ? Unavailable : Done;
}

// Text recognition

static uint32_t recognize(const uint8_t *data, size_t len, std::wstring *out) {
    ComPtr<media::IOcrEngineStatics> engines;
    ComPtr<media::IOcrEngine> engine;
    UINT32 limit = 0;
    if (FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Media_Ocr_OcrEngine).Get(), IID_PPV_ARGS(&engines))) ||
        FAILED(engines->TryCreateFromUserProfileLanguages(&engine)) || !engine) return Unavailable;
    engines->get_MaxImageDimension(&limit);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaled;
    ComPtr<IWICBitmapSource> pixels;
    UINT width, height;
    if (!imaging() || FAILED(imaging()->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory((BYTE *)data, (DWORD)len)) ||
        FAILED(imaging()->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height) return Failed;
    // Small text reads better enlarged, and there is a largest size.
    double ratio = std::min({2.0, (double)limit / width, (double)limit / height, std::max(1.0, 2400.0 / std::max(width, height))});
    UINT w = std::max(1u, (UINT)(width * ratio)), h = std::max(1u, (UINT)(height * ratio));
    if (FAILED(imaging()->CreateBitmapScaler(&scaled)) || FAILED(scaled->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant)) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, scaled.Get(), &pixels))) return Failed;
    std::vector<BYTE> bytes((size_t)w * h * 4);
    if (FAILED(pixels->CopyPixels(nullptr, w * 4, (UINT)bytes.size(), bytes.data()))) return Failed;
    // Transparent parts count as white paper.
    for (size_t i = 0; i < bytes.size(); i += 4) {
        for (int c = 0; c < 3; c++) bytes[i + c] = (BYTE)(255 - (255 - bytes[i + c]) * bytes[i + 3] / 255);
        bytes[i + 3] = 255;
    }
    ComPtr<ABI::Windows::Security::Cryptography::ICryptographicBufferStatics> buffers;
    ComPtr<ABI::Windows::Storage::Streams::IBuffer> buffer;
    ComPtr<imagery::ISoftwareBitmapStatics> bitmaps;
    ComPtr<imagery::ISoftwareBitmap> bitmap;
    ComPtr<__FIAsyncOperation_1_Windows__CMedia__COcr__COcrResult> work;
    ComPtr<media::IOcrResult> result;
    ComPtr<__FIVectorView_1_Windows__CMedia__COcr__COcrLine> lines;
    if (FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Security_Cryptography_CryptographicBuffer).Get(), IID_PPV_ARGS(&buffers))) ||
        FAILED(buffers->CreateFromByteArray((UINT32)bytes.size(), bytes.data(), &buffer)) ||
        FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Graphics_Imaging_SoftwareBitmap).Get(), IID_PPV_ARGS(&bitmaps))) ||
        FAILED(bitmaps->CreateCopyFromBuffer(buffer.Get(), imagery::BitmapPixelFormat_Bgra8, (INT32)w, (INT32)h, &bitmap)) ||
        FAILED(engine->RecognizeAsync(bitmap.Get(), &work)) || !wait(work, 20000) || FAILED(work->GetResults(&result)) ||
        FAILED(result->get_Lines(&lines))) return Failed;
    UINT32 count = 0;
    lines->get_Size(&count);
    for (UINT32 i = 0; i < count; i++) {
        ComPtr<media::IOcrLine> line;
        HString text;
        if (FAILED(lines->GetAt(i, &line)) || FAILED(line->get_Text(text.GetAddressOf()))) continue;
        *out += (out->empty() ? L"" : L"\n") + std::wstring(text.GetRawBuffer(nullptr));
    }
    return Done;
}

// System commands

static bool changeVolume(const std::string &name) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
        FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void **)volume.GetAddressOf()))) return false;
    if (name == "mute") {
        BOOL muted = FALSE;
        return SUCCEEDED(volume->GetMute(&muted)) && SUCCEEDED(volume->SetMute(!muted, nullptr));
    }
    float level = 0;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&level))) return false;
    level += name == "volume-up" ? 0.06f : -0.06f;
    return SUCCEEDED(volume->SetMasterVolumeLevelScalar(std::max(0.0f, std::min(1.0f, level)), nullptr));
}

static bool switchAppearance() {
    const wchar_t *path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    DWORD apps = 1, size = sizeof apps;
    RegGetValueW(HKEY_CURRENT_USER, path, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &apps, &size);
    apps = !apps;
    bool ok = !RegSetKeyValueW(HKEY_CURRENT_USER, path, L"AppsUseLightTheme", REG_DWORD, &apps, sizeof apps) &&
              !RegSetKeyValueW(HKEY_CURRENT_USER, path, L"SystemUsesLightTheme", REG_DWORD, &apps, sizeof apps);
    DWORD_PTR ignored;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 200, &ignored);
    return ok;
}

static bool startSaver() {
    BOOL on = FALSE;
    wchar_t file[MAX_PATH] = L"";
    DWORD size = sizeof file;
    SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, &on, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"SCRNSAVE.EXE", RRF_RT_REG_SZ, nullptr, file, &size) || !*file) {
        // Without one chosen, the blank screen saver that comes with Windows still works.
        GetSystemDirectoryW(file, MAX_PATH);
        PathAppendW(file, L"scrnsave.scr");
    }
    return (INT_PTR)ShellExecuteW(nullptr, L"open", file, L"/s", nullptr, SW_SHOWNORMAL) > 32;
}

static bool sleepNow() {
    HANDLE token;
    TOKEN_PRIVILEGES rights = {1};
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &rights.Privileges[0].Luid);
        rights.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &rights, 0, nullptr, nullptr);
        CloseHandle(token);
    }
    return SetSuspendState(FALSE, FALSE, FALSE) != 0;
}

static bool emptyTrash() {
    SHQUERYRBINFO info = {sizeof info};
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) && !info.i64NumItems) return true;
    return SUCCEEDED(SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND));
}

// Asks Windows to stop the USB device behind a disk, like Safely Remove Hardware does.
static bool stopDevice(DWORD number) {
    bool stopped = false;
    GUID disks = GUID_DEVINTERFACE_DISK;
    HDEVINFO list = SetupDiGetClassDevsW(&disks, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return false;
    SP_DEVICE_INTERFACE_DATA face = {sizeof face};
    for (DWORD i = 0; !stopped && SetupDiEnumDeviceInterfaces(list, nullptr, &disks, i, &face); i++) {
        BYTE space[2048];
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)space;
        SP_DEVINFO_DATA device = {sizeof device};
        detail->cbSize = sizeof *detail;
        if (!SetupDiGetDeviceInterfaceDetailW(list, &face, detail, sizeof space, nullptr, &device)) continue;
        HANDLE disk = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        STORAGE_DEVICE_NUMBER found = {};
        DWORD bytes;
        bool same = disk != INVALID_HANDLE_VALUE && DeviceIoControl(disk, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &found, sizeof found, &bytes, nullptr) && found.DeviceNumber == number;
        if (disk != INVALID_HANDLE_VALUE) CloseHandle(disk);
        DEVINST parent;
        if (!same || CM_Get_Parent(&parent, device.DevInst, 0)) continue;
        PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
        wchar_t reason[MAX_PATH];
        stopped = CM_Request_Device_EjectW(parent, &veto, reason, MAX_PATH, 0) == CR_SUCCESS && veto == PNP_VetoTypeUnknown;
    }
    SetupDiDestroyDeviceInfoList(list);
    return stopped;
}

static bool ejectDisks() {
    bool ok = true;
    DWORD drives = GetLogicalDrives();
    for (wchar_t letter = L'A'; letter <= L'Z'; letter++) {
        if (!(drives & (1u << (letter - L'A')))) continue;
        wchar_t root[] = {letter, L':', L'\\', 0}, path[] = {L'\\', L'\\', L'.', L'\\', letter, L':', 0};
        UINT type = GetDriveTypeW(root);
        if (type != DRIVE_REMOVABLE && type != DRIVE_CDROM && type != DRIVE_FIXED) continue;
        HANDLE volume = CreateFileW(path, type == DRIVE_FIXED ? 0 : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (volume == INVALID_HANDLE_VALUE) continue;
        STORAGE_PROPERTY_QUERY query = {StorageDeviceProperty, PropertyStandardQuery};
        BYTE space[1024] = {};
        STORAGE_DEVICE_DESCRIPTOR *about = (STORAGE_DEVICE_DESCRIPTOR *)space;
        STORAGE_DEVICE_NUMBER number = {};
        DWORD bytes;
        bool usb = DeviceIoControl(volume, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, space, sizeof space, &bytes, nullptr) && about->BusType == BusTypeUsb;
        bool numbered = DeviceIoControl(volume, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number, sizeof number, &bytes, nullptr) != 0;
        // An empty reader or drive has nothing to eject.
        bool loaded = type == DRIVE_FIXED || DeviceIoControl(volume, IOCTL_STORAGE_CHECK_VERIFY, nullptr, 0, nullptr, 0, &bytes, nullptr);
        if (loaded && type == DRIVE_CDROM) ok &= DeviceIoControl(volume, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0, nullptr, 0, &bytes, nullptr) != 0;
        CloseHandle(volume);
        if (loaded && usb && numbered && type != DRIVE_CDROM) ok &= stopDevice(number.DeviceNumber);
    }
    return ok;
}

static bool systemCommand(const std::string &name) {
    if (name == "mute" || name == "volume-up" || name == "volume-down") return changeVolume(name);
    if (name == "appearance") return switchAppearance();
    if (name == "saver") return startSaver();
    if (name == "sleep") return sleepNow();
    if (name == "empty-trash") return emptyTrash();
    if (name == "eject") return ejectDisks();
    if (name == "trash") return (INT_PTR)ShellExecuteW(nullptr, nullptr, L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL) > 32;
    if (name == "displays") {
        // Letting go of Return would wake them again.
        Sleep(400);
        return PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2) != 0;
    }
    return false;
}

extern "C" void bc_extensions(const uint8_t *data, size_t len) {
    Json list = JsonReader(data, len).read();
    panel_clear_managed();
    if (list.kind == Json::Array) {
        for (auto &entry : list.items) {
            std::wstring title = entry[L"title"].text;
            panel_add_managed(entry[L"id"].text.c_str(), title.c_str(), entry[L"on"] ? TRUE : FALSE);
            for (auto &command : entry[L"commands"].items) {
                std::wstring name = L"    " + command[L"title"].text;
                if (command[L"note"].text.size()) name += L"  ·  " + command[L"note"].text;
                panel_add_managed(command[L"id"].text.c_str(), name.c_str(), command[L"on"] && entry[L"on"] ? TRUE : FALSE);
            }
        }
    }
    panel_extensions();
}

// Work that runs in a process of its own, as `cuebar --helper <name>`.
// Returns how it went in the low byte and the length of what it wrote above.
extern "C" uint32_t bc_helper(const uint8_t *name, size_t nlen, const uint8_t *input, size_t len, uint8_t *output, size_t cap) {
    std::string task((const char *)name, nlen);
    std::wstring out;
    uint32_t status = Failed;
    // The app itself lists Store apps too, and its thread is set up differently.
    HRESULT com = RoInitialize(task == "store-apps" || task == "removable" ? RO_INIT_SINGLETHREADED : RO_INIT_MULTITHREADED);
    if (task == "store-apps") { out = storeApps(); status = Done; }
    else if (task == "removable") {
        auto list = uninstallers();
        std::wstring links = widen((const char *)input, len);
        for (size_t at = 0; at < links.size();) {
            size_t end = std::min(links.find(L'\n', at), links.size());
            out += remover(list, native_file(links.substr(at, end - at))) ? L'1' : L'0';
            at = end + 1;
        }
        status = Done;
    } else if (task == "uninstall") status = uninstall(native_file(widen((const char *)input, len)));
    else if (task == "ocr") status = recognize(input, len, &out);
    else if (!task.compare(0, 7, "system:")) status = systemCommand(task.substr(7)) ? Done : Failed;
    else if (task == "answer") {
        COPYDATASTRUCT data = {1, (DWORD)len, (void *)input};
        HWND window = FindWindowExW(HWND_MESSAGE, nullptr, shellClass, nullptr);
        DWORD_PTR ignored;
        status = window && len < 65536 && SendMessageTimeoutW(window, WM_COPYDATA, 0, (LPARAM)&data, SMTO_ABORTIFHUNG, 3000, &ignored) ? Done : Failed;
    }
    std::string text = narrow(out);
    if (text.size() > cap || text.size() > 0xFFFFFF) { text.clear(); status = Failed; }
    memcpy(output, text.data(), text.size());
    if (SUCCEEDED(com)) RoUninitialize();
    return status | (uint32_t)(text.size() << 8);
}

// Selected text

static void press(WORD key, bool up) {
    INPUT input = {INPUT_KEYBOARD};
    input.ki.wVk = key;
    input.ki.wScan = (WORD)MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &input, sizeof input);
}

static std::wstring focusedSelection() {
    std::wstring text;
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomation2> patient;
    ComPtr<IUIAutomationElement> focus;
    ComPtr<IUIAutomationTextPattern> pattern;
    ComPtr<IUIAutomationTextRangeArray> ranges;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) return text;
    if (SUCCEEDED(automation.As(&patient))) { patient->put_ConnectionTimeout(400); patient->put_TransactionTimeout(400); }
    int count = 0;
    if (FAILED(automation->GetFocusedElement(&focus)) || !focus || FAILED(focus->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) || !pattern ||
        FAILED(pattern->GetSelection(&ranges)) || !ranges || FAILED(ranges->get_Length(&count))) return text;
    for (int i = 0; i < count; i++) {
        ComPtr<IUIAutomationTextRange> range;
        BSTR part = nullptr;
        if (SUCCEEDED(ranges->GetElement(i, &range)) && SUCCEEDED(range->GetText(1048576, &part)) && part) text += part;
        SysFreeString(part);
    }
    return text;
}

struct Kept { UINT format; std::vector<BYTE> data; };

static std::vector<Kept> keepClipboard() {
    std::vector<Kept> kept;
    if (!panel_clipboard()) return kept;
    for (UINT format = 0; (format = EnumClipboardFormats(format));) {
        // These hold drawing handles. Windows makes them again from the bitmap data next to them.
        if (format == CF_BITMAP || format == CF_PALETTE || format == CF_METAFILEPICT || format == CF_ENHMETAFILE || format == CF_OWNERDISPLAY ||
            (format >= CF_DSPTEXT && format <= CF_DSPENHMETAFILE) || (format >= CF_PRIVATEFIRST && format <= CF_GDIOBJLAST)) continue;
        HANDLE data = GetClipboardData(format);
        const BYTE *bytes = data ? (const BYTE *)GlobalLock(data) : nullptr;
        if (!bytes) continue;
        kept.push_back({format, std::vector<BYTE>(bytes, bytes + GlobalSize(data))});
        GlobalUnlock(data);
    }
    CloseClipboard();
    return kept;
}

static void restoreClipboard(const std::vector<Kept> &kept) {
    if (!panel_clipboard()) return;
    EmptyClipboard();
    for (auto &item : kept) {
        HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, std::max<size_t>(1, item.data.size()));
        void *bytes = data ? GlobalLock(data) : nullptr;
        if (!bytes) continue;
        memcpy(bytes, item.data.data(), item.data.size());
        GlobalUnlock(data);
        if (!SetClipboardData(item.format, data)) GlobalFree(data);
    }
    CloseClipboard();
}

// Many apps don't report a selection, so copy it and put the clipboard back.
static std::wstring copiedSelection() {
    std::wstring text;
    std::vector<Kept> kept = keepClipboard();
    DWORD before = GetClipboardSequenceNumber();
    // A shortcut that started this can still be held down.
    for (WORD key : {VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN, VK_CONTROL}) if (GetAsyncKeyState(key) < 0) press(key, true);
    press(VK_CONTROL, false);
    press('C', false);
    press('C', true);
    press(VK_CONTROL, true);
    for (int i = 0; i < 40 && GetClipboardSequenceNumber() == before; i++) Sleep(10);
    if (GetClipboardSequenceNumber() == before) return text;
    Sleep(20);
    if (panel_clipboard()) {
        HANDLE data = IsClipboardFormatAvailable(CF_HDROP) ? nullptr : GetClipboardData(CF_UNICODETEXT);
        const wchar_t *chars = data ? (const wchar_t *)GlobalLock(data) : nullptr;
        if (chars) {
            text.assign(chars, wcsnlen(chars, GlobalSize(data) / sizeof *chars));
            GlobalUnlock(data);
        }
        CloseClipboard();
    }
    restoreClipboard(kept);
    panel_clipboard_seen();
    return text;
}

extern "C" uint32_t bc_selection(uint8_t *out, size_t cap) {
    HWND target = panel_target(), front = GetForegroundWindow();
    if (!target || !IsWindow(target) || IsHungAppWindow(target)) return 0;
    // Only the window in front has a focused element, so step aside for a moment.
    panel_hold(TRUE);
    if (front != target) {
        SetForegroundWindow(target);
        for (int i = 0; i < 30 && GetForegroundWindow() != target; i++) Sleep(10);
    }
    std::wstring text;
    if (GetForegroundWindow() == target) {
        text = focusedSelection();
        if (text.empty()) text = copiedSelection();
    }
    if (front != target && front) SetForegroundWindow(front);
    panel_hold(FALSE);
    Look look = panel_look();
    if (look.window && IsWindowVisible(look.window)) {
        SetForegroundWindow(look.window);
        if (look.query) SetFocus(look.query);
    }
    std::string bytes = narrow(text);
    if (bytes.empty() || bytes.size() > cap) return 0;
    memcpy(out, bytes.data(), bytes.size());
    return (uint32_t)bytes.size();
}

// Signing in. The browser hands the answer to whoever owns the address type, so Cuebar owns it only until then.

static std::wstring scheme;
// The marks keep the app's old name, to clean up after a copy from before the rename that crashed.
static const wchar_t classes[] = L"Software\\Classes\\", ours[] = L"BloodcastSignIn", saved[] = L".before-bloodcast";

static void releaseScheme(const std::wstring &name) {
    std::wstring path = classes + name;
    DWORD type;
    if (RegGetValueW(HKEY_CURRENT_USER, path.c_str(), ours, RRF_RT_ANY, &type, nullptr, nullptr)) return;
    RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    RegRenameKey(HKEY_CURRENT_USER, (path + saved).c_str(), name.c_str());
}

static bool claimScheme(const std::wstring &name) {
    std::wstring path = classes + name;
    wchar_t program[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, program, MAX_PATH)) return false;
    releaseScheme(name);
    RegRenameKey(HKEY_CURRENT_USER, path.c_str(), (name + saved).c_str());
    std::wstring command = L"\"" + std::wstring(program) + L"\" --answer \"%1\"";
    return !RegSetKeyValueW(HKEY_CURRENT_USER, path.c_str(), ours, REG_SZ, L"", 2) &&
           !RegSetKeyValueW(HKEY_CURRENT_USER, path.c_str(), nullptr, REG_SZ, L"URL:Cuebar", 22) &&
           !RegSetKeyValueW(HKEY_CURRENT_USER, path.c_str(), L"URL Protocol", REG_SZ, L"", 2) &&
           !RegSetKeyValueW(HKEY_CURRENT_USER, (path + L"\\shell\\open\\command").c_str(), nullptr, REG_SZ, command.c_str(), (DWORD)(command.size() + 1) * 2);
}

static void finishSignIn(const std::wstring *answer) {
    KillTimer(shell, 1);
    if (scheme.empty()) return;
    releaseScheme(scheme);
    scheme.clear();
    if (answer) panel_emit_text(49, answer->c_str());
}

extern "C" void bc_sign_in(const uint8_t *url, size_t len, const uint8_t *name, size_t nlen) {
    finishSignIn(nullptr);
    if (!len) return;
    std::wstring page = widen((const char *)url, len), kind = widen((const char *)name, nlen);
    if (page.compare(0, 8, L"https://") || (kind != L"raycast" && kind != L"com.raycast") || !claimScheme(kind)) { panel_emit_text(49, L""); return; }
    scheme = kind;
    std::wstring failed;
    if ((INT_PTR)ShellExecuteW(nullptr, nullptr, page.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) finishSignIn(&failed);
    else SetTimer(shell, 1, 300000, nullptr);
}

// Time zones, from the ICU library that comes with Windows.

typedef int32_t Status;
static struct {
    void *(*open)(const wchar_t *, int32_t, const char *, int32_t, Status *);
    void (*close)(void *);
    void (*set)(void *, double, Status *);
    int32_t (*get)(const void *, int32_t, Status *);
    int32_t (*known)(const wchar_t *, int32_t, wchar_t *, int32_t, int8_t *, Status *);
    int32_t (*name)(const void *, int32_t, const char *, wchar_t *, int32_t, Status *);
} icu;

static void *calendar(const uint8_t *name, size_t len, int64_t time) {
    static HMODULE library;
    if (!library) {
        library = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return nullptr;
        *(void **)&icu.open = (void *)GetProcAddress(library, "ucal_open");
        *(void **)&icu.close = (void *)GetProcAddress(library, "ucal_close");
        *(void **)&icu.set = (void *)GetProcAddress(library, "ucal_setMillis");
        *(void **)&icu.get = (void *)GetProcAddress(library, "ucal_get");
        *(void **)&icu.known = (void *)GetProcAddress(library, "ucal_getCanonicalTimeZoneID");
        *(void **)&icu.name = (void *)GetProcAddress(library, "ucal_getTimeZoneDisplayName");
    }
    if (!icu.open || !icu.close || !icu.set || !icu.get || !icu.known || !icu.name) return nullptr;
    std::wstring zone = widen((const char *)name, len);
    wchar_t canonical[128];
    int8_t system = 0;
    Status status = 0;
    if (len) icu.known(zone.c_str(), (int32_t)zone.size(), canonical, ARRAYSIZE(canonical), &system, &status);
    if (status > 0 || (len && !system)) return nullptr;
    void *found = icu.open(len ? zone.c_str() : nullptr, len ? (int32_t)zone.size() : 0, "en_US", 1, &status);
    if (status <= 0) icu.set(found, time * 1000.0, &status);
    if (status <= 0) return found;
    if (found) icu.close(found);
    return nullptr;
}

extern "C" uint32_t bc_zone(const uint8_t *name, size_t len, int64_t time) {
    void *found = calendar(name, len, time);
    if (!found) return 0;
    Status status = 0;
    int32_t offset = (icu.get(found, 15, &status) + icu.get(found, 16, &status)) / 1000;
    icu.close(found);
    return status > 0 ? 0 : (uint32_t)(offset + 100000);
}

extern "C" uint32_t bc_zone_short(const uint8_t *name, size_t len, int64_t time, uint8_t *data, size_t cap) {
    void *found = calendar(name, len, time);
    if (!found) return 0;
    Status status = 0;
    int32_t type = icu.get(found, 16, &status) ? 3 : 1;
    std::wstring best;
    for (const char *locale : {"en_US", "en_150", "en_AU", "en_IN", "en_ZA"}) {
        wchar_t shown[64];
        status = 0;
        int32_t n = icu.name(found, type, locale, shown, ARRAYSIZE(shown), &status);
        if (status > 0 || n <= 0) continue;
        std::wstring text(shown, n);
        if (best.empty()) best = text;
        if (best == L"GMT") break;
        if (text.compare(0, 3, L"GMT") || text.size() == 3) { best = text; break; }
    }
    icu.close(found);
    std::string bytes = narrow(best);
    if (bytes.empty() || bytes.size() > cap) return 0;
    memcpy(data, bytes.data(), bytes.size());
    return (uint32_t)bytes.size();
}

// The newest emoji the installed font can draw. Later ones would show as empty boxes.
extern "C" uint32_t bc_emoji_version(void) {
    const struct { UINT32 code; uint32_t version; } samples[] = {
        {0x1FAEA, 170}, {0x1FAE9, 160}, {0x1FAE8, 150}, {0x1FAE0, 140}, {0x1F972, 130}, {0x1F971, 120}, {0x1F970, 110}, {0x1F929, 50},
    };
    ComPtr<IDWriteFontCollection> fonts;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteFont> font;
    UINT32 index;
    BOOL found = FALSE;
    if (!writing() || FAILED(writing()->GetSystemFontCollection(&fonts)) || FAILED(fonts->FindFamilyName(L"Segoe UI Emoji", &index, &found)) || !found ||
        FAILED(fonts->GetFontFamily(index, &family)) ||
        FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font))) return 120;
    for (auto &sample : samples) if (SUCCEEDED(font->HasCharacter(sample.code, &found)) && found) return sample.version;
    return 40;
}

// Changes to the Start menu

enum { WM_APPS = WM_APP + 2, WM_AGAIN = WM_APP + 4 };
struct Watch { HANDLE change = INVALID_HANDLE_VALUE, wait = nullptr; };
static Watch watches[2];

static void CALLBACK changed(void *context, BOOLEAN timeout) {
    (void)timeout;
    PostMessageW(shell, WM_APPS, 0, 0);
    FindNextChangeNotification(((Watch *)context)->change);
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_APPS) {
        MSG more;
        while (PeekMessageW(&more, hwnd, WM_APPS, WM_APPS, PM_REMOVE)) {}
        panel_emit(40);
        return 0;
    }
    // Opening the app again shows the launcher that already runs.
    if (msg == WM_AGAIN) { if (!IsWindowVisible(panel_look().window)) panel_emit(9); return 0; }
    if (msg == WM_TIMER) { std::wstring none; finishSignIn(&none); return 0; }
    if (msg == WM_COPYDATA) {
        COPYDATASTRUCT *data = (COPYDATASTRUCT *)l;
        std::wstring answer = widen((const char *)data->lpData, data->cbData);
        if (data->dwData != 1 || scheme.empty() || _wcsnicmp(answer.c_str(), (scheme + L":").c_str(), scheme.size() + 1)) return FALSE;
        finishSignIn(&answer);
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

void shell_style(void) {
    wchar_t library[MAX_PATH];
    if (!GetSystemDirectoryW(library, MAX_PATH) || !PathAppendW(library, L"shell32.dll")) return;
    ACTCTXW context = {sizeof context, ACTCTX_FLAG_RESOURCE_NAME_VALID};
    context.lpSource = library;
    // The manifest shell32 uses for its own dialogs.
    context.lpResourceName = MAKEINTRESOURCEW(124);
    HANDLE made = CreateActCtxW(&context);
    ULONG_PTR cookie;
    if (made != INVALID_HANDLE_VALUE) ActivateActCtx(made, &cookie);
}

BOOL shell_running(void) {
    HWND other = FindWindowExW(HWND_MESSAGE, nullptr, shellClass, nullptr);
    if (!other) return FALSE;
    DWORD process = 0;
    GetWindowThreadProcessId(other, &process);
    AllowSetForegroundWindow(process);
    PostMessageW(other, WM_AGAIN, 0, 0);
    return TRUE;
}

// Command line tools open a window of their own unless the app that starts them has a console. Sharing the console
// of a windowless process gives the app one that nobody sees.
static void shareConsole() {
    wchar_t command[] = L"cmd.exe /d /k";
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION process = {};
    if (GetConsoleWindow() || !CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return;
    for (int i = 0; i < 100 && !AttachConsole(process.dwProcessId) && GetLastError() != ERROR_ACCESS_DENIED; i++) Sleep(5);
    TerminateProcess(process.hProcess, 0);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

void shell_open(void) {
    shareConsole();
    WNDCLASSW type = {};
    type.lpfnWndProc = proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = shellClass;
    RegisterClassW(&type);
    shell = CreateWindowExW(0, shellClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    // A crash during a sign-in leaves the address type behind.
    releaseScheme(L"raycast");
    releaseScheme(L"com.raycast");
    int i = 0;
    for (const KNOWNFOLDERID &id : {FOLDERID_Programs, FOLDERID_CommonPrograms}) {
        wchar_t *path = nullptr;
        Watch &watch = watches[i++];
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)))
            watch.change = FindFirstChangeNotificationW(path, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
        CoTaskMemFree(path);
        if (watch.change != INVALID_HANDLE_VALUE) RegisterWaitForSingleObject(&watch.wait, watch.change, changed, &watch, INFINITE, WT_EXECUTEDEFAULT);
    }
}

void shell_close(void) {
    finishSignIn(nullptr);
    for (Watch &watch : watches) {
        if (watch.wait) UnregisterWaitEx(watch.wait, INVALID_HANDLE_VALUE);
        if (watch.change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch.change);
        watch = Watch();
    }
    if (shell) DestroyWindow(shell);
    shell = nullptr;
    UnregisterClassW(shellClass, GetModuleHandleW(nullptr));
}
