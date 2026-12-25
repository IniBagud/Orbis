#include <windows.h>
#include <psapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <sstream>

const wchar_t* PIPE_NAME = L"\\\\.\\pipe\\OrbisPipe";
const wchar_t* WATCHER_MUTEX = L"Orbis_Watcher_Mutex";
const wchar_t* CONVERTER_MUTEX = L"Orbis_Converter_Mutex";
constexpr UINT WM_APP_TRIGGER = WM_APP + 1;
constexpr UINT WM_APP_FOCUS   = WM_APP + 2;
constexpr UINT WM_APP_UNFOCUS = WM_APP + 3;

bool g_isTargetAppFocused = false;
HHOOK g_mouseHook = NULL;
HWINEVENTHOOK g_winEventHook = NULL;
HWINEVENTHOOK g_minEventHook = NULL;
DWORD g_mainThreadId = 0;

std::wstring GetProcessExeName(HWND hwnd) {
    if (!hwnd) return L"";
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    if (processId == 0) return L"";

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!hProcess) return L"";

    wchar_t processPath[MAX_PATH];
    DWORD size = MAX_PATH;
    std::wstring exeName;

    if (QueryFullProcessImageNameW(hProcess, 0, processPath, &size)) {
        std::wstring fullPath(processPath);
        size_t lastSlash = fullPath.find_last_of(L"\\/");
        exeName = (lastSlash != std::wstring::npos) ? fullPath.substr(lastSlash + 1) : fullPath;
        std::transform(exeName.begin(), exeName.end(), exeName.begin(), ::towlower);
    }

    CloseHandle(hProcess);
    return exeName;
}

bool IsExplorerClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t className[256] = {0};
    if (GetClassNameW(hwnd, className, 256) == 0) return false;
    std::wstring cls(className);
    return (cls == L"CabinetWClass" || cls == L"ExploreWClass");
}

// True hanya jika jendela adalah File Explorer asli dan tidak sedang di-minimize
bool IsActiveExplorerWindow(HWND hwnd) {
    if (!hwnd || IsIconic(hwnd)) return false;
    if (!IsExplorerClass(hwnd)) return false;
    return GetProcessExeName(hwnd) == L"explorer.exe";
}

// True jika fokus sedang berada di radial menu atau pop-up error OrbisConverter
bool IsOrbisConverterWindow(HWND hwnd) {
    if (!hwnd) return false;
    return GetProcessExeName(hwnd) == L"orbisconverter.exe";
}

bool IsConverterRunning() {
    HANDLE hMutex = OpenMutexW(SYNCHRONIZE, FALSE, CONVERTER_MUTEX);
    if (hMutex) {
        CloseHandle(hMutex);
        return true;
    }
    return false;
}

bool LaunchConverterProcess() {
    wchar_t watcherPath[MAX_PATH];
    GetModuleFileNameW(NULL, watcherPath, MAX_PATH);
    std::wstring dir(watcherPath);
    size_t lastSlash = dir.find_last_of(L"\\/");
    std::wstring converterPath = dir.substr(0, lastSlash + 1) + L"OrbisConverter.exe";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    if (CreateProcessW(converterPath.c_str(), NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        WaitNamedPipeW(PIPE_NAME, 1500);
        return true;
    }
    return false;
}

bool WriteRawPipe(const std::string& message) {
    HANDLE hPipe = CreateFileW(
        PIPE_NAME, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL
    );
    if (hPipe == INVALID_HANDLE_VALUE) return false;

    DWORD bytesWritten = 0;
    BOOL ok = WriteFile(hPipe, message.c_str(), static_cast<DWORD>(message.size()), &bytesWritten, NULL);
    CloseHandle(hPipe);
    return ok != FALSE;
}

// Menyalakan OrbisConverter jika mati, lalu mengirim pesan
void SendWakeAndMessage(const std::string& message) {
    if (IsConverterRunning()) {
        if (WriteRawPipe(message)) return;
        // Jika pipe gagal karena proses lama baru saja keluar, tunggu sebentar lalu jalankan ulang
        Sleep(60);
    }
    if (LaunchConverterProcess()) {
        WriteRawPipe(message);
    }
}

// Mengirim perintah tutup ke OrbisConverter hanya jika prosesnya sedang hidup
void SendCloseIfRunning() {
    if (!IsConverterRunning()) return;
    WriteRawPipe("CLOSE");
}

void UpdateExplorerFocusState(bool forceUnfocus = false) {
    HWND fg = GetForegroundWindow();
    if (!forceUnfocus && IsOrbisConverterWindow(fg)) {
        return; // Abaikan perpindahan fokus ke radial menu / dialog milik OrbisConverter
    }

    bool nowFocused = forceUnfocus ? false : IsActiveExplorerWindow(fg);

    if (nowFocused && !g_isTargetAppFocused) {
        g_isTargetAppFocused = true;
        PostThreadMessageW(g_mainThreadId, WM_APP_FOCUS, 0, 0);
    } else if (!nowFocused && g_isTargetAppFocused) {
        g_isTargetAppFocused = false;
        PostThreadMessageW(g_mainThreadId, WM_APP_UNFOCUS, 0, 0);
    }
}

void CALLBACK WinEventProc(HWINEVENTHOOK hWinEventHook, DWORD event, HWND hwnd,
                           LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime) {
    if (event == EVENT_SYSTEM_MINIMIZESTART) {
        // Jika jendela Explorer yang sedang aktif baru saja di-minimize, langsung matikan state fokus
        if (IsExplorerClass(hwnd) && GetForegroundWindow() == hwnd) {
            UpdateExplorerFocusState(true);
        }
    } else if (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_MINIMIZEEND) {
        UpdateExplorerFocusState(false);
    }
}

LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_isTargetAppFocused) {
        if (wParam == WM_MBUTTONDOWN) {
            bool isShiftPressed = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            if (isShiftPressed) {
                MSLLHOOKSTRUCT* pMouse = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
                HWND fgHwnd = GetForegroundWindow();

                PostThreadMessageW(
                    g_mainThreadId, WM_APP_TRIGGER,
                    reinterpret_cast<WPARAM>(fgHwnd),
                    MAKELPARAM(pMouse->pt.x, pMouse->pt.y)
                );
                return 1;
            }
        }
    }
    return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);
}

int main() {
    HANDLE hMutex = CreateMutexW(NULL, TRUE, WATCHER_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    g_mainThreadId = GetCurrentThreadId();
    g_isTargetAppFocused = IsActiveExplorerWindow(GetForegroundWindow());
    if (g_isTargetAppFocused) {
        SendWakeAndMessage("FOCUS");
    }

    g_winEventHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        NULL, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    g_minEventHook = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
        NULL, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    g_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, GetModuleHandle(NULL), 0);

    if (!g_winEventHook || !g_minEventHook || !g_mouseHook) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.hwnd == NULL) {
            if (msg.message == WM_APP_FOCUS) {
                SendWakeAndMessage("FOCUS");
                continue;
            } else if (msg.message == WM_APP_UNFOCUS) {
                SendCloseIfRunning();
                continue;
            } else if (msg.message == WM_APP_TRIGGER) {
                int x = static_cast<short>(LOWORD(msg.lParam));
                int y = static_cast<short>(HIWORD(msg.lParam));
                uintptr_t hwndVal = reinterpret_cast<uintptr_t>(msg.wParam);

                std::ostringstream oss;
                oss << "SHOW " << x << " " << y << " " << hwndVal;
                SendWakeAndMessage(oss.str());
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    UnhookWindowsHookEx(g_mouseHook);
    UnhookWinEvent(g_winEventHook);
    UnhookWinEvent(g_minEventHook);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}
