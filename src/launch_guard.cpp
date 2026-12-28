#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace {

std::wstring QuoteArg(const std::wstring& s) {
    std::wstring out = L"\"";
    for (wchar_t c : s) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}

bool SpawnGuard(const std::wstring& guardExe, const std::wstring& pipeName, DWORD extraFlags) {
    std::wstring cmd = QuoteArg(guardExe) + L" " + QuoteArg(pipeName);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | extraFlags;
    BOOL ok = CreateProcessW(
        guardExe.c_str(),
        cmd.data(),
        nullptr,
        nullptr,
        FALSE,
        flags,
        nullptr,
        nullptr,
        &si,
        &pi);
    if (!ok) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace

// Short-lived trampoline: spawns dotkin-guard.exe detached and exits immediately
// so Task Manager "End task" and "End process tree" on the main app cannot kill the guard.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 3) {
        if (argv) LocalFree(argv);
        return 1;
    }

    std::wstring guardExe = argv[1];
    std::wstring pipeName = argv[2];
    LocalFree(argv);

    // Prefer breaking out of any parent Job Object; fall back if disallowed.
    if (!SpawnGuard(guardExe, pipeName, CREATE_BREAKAWAY_FROM_JOB)) {
        if (!SpawnGuard(guardExe, pipeName, 0)) {
            return 2;
        }
    }
    return 0;
}
