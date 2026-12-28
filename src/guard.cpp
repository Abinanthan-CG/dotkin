#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace {

void EnablePerMonitorDpiV2() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

void RestoreSystemCursors() {
    // Reload the user's configured Windows cursor scheme in Per-Monitor-V2 DPI context.
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

HANDLE ConnectGuardPipe(const std::wstring& pipeName) {
    constexpr int kMaxAttempts = 60;
    for (int i = 0; i < kMaxAttempts; ++i) {
        HANDLE hPipe = CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr);
        if (hPipe != INVALID_HANDLE_VALUE) {
            return hPipe;
        }
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(pipeName.c_str(), 100);
        } else {
            Sleep(50);
        }
    }
    return INVALID_HANDLE_VALUE;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    EnablePerMonitorDpiV2();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2) {
        if (argv) LocalFree(argv);
        return 1;
    }

    std::wstring pipeName = argv[1];
    LocalFree(argv);

    HANDLE hPipe = ConnectGuardPipe(pipeName);
    if (hPipe == INVALID_HANDLE_VALUE) {
        // Main app never came up or pipe already closed; restore defensively.
        RestoreSystemCursors();
        return 2;
    }

    // Acknowledge to the main app that the detached guard is armed.
    const char readyByte = 'R';
    DWORD written = 0;
    if (!WriteFile(hPipe, &readyByte, 1, &written, nullptr) || written != 1) {
        CloseHandle(hPipe);
        RestoreSystemCursors();
        return 3;
    }
    FlushFileBuffers(hPipe);

    // Block until the main app either sends 'C' (clean restore already completed)
    // or terminates (kernel closes pipe -> ReadFile fails with ERROR_BROKEN_PIPE).
    char msg = 0;
    DWORD bytesRead = 0;
    bool cleanShutdown = false;
    while (true) {
        BOOL ok = ReadFile(hPipe, &msg, 1, &bytesRead, nullptr);
        if (!ok || bytesRead == 0) {
            break;
        }
        if (msg == 'C') {
            cleanShutdown = true;
            break;
        }
    }

    CloseHandle(hPipe);

    if (!cleanShutdown) {
        RestoreSystemCursors();
    }

    return 0;
}
