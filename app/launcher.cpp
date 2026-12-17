// shapeword-viewer.exe: what the Start menu entry runs. It starts "shapeword.exe --watch" from the
// same folder without a console window (shapeword.exe is a console program so that it can serve MCP
// over stdio and print to terminals) and exits.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return 1;
    path.resize(length);
    const std::wstring exe = path.substr(0, path.find_last_of(L"\\/") + 1) + L"shapeword.exe";
    std::wstring command = L"\"" + exe + L"\" --watch";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &process)) {
        const std::wstring message = L"Could not start " + exe + L".\n\nReinstall Shapeword to repair it.";
        MessageBoxW(nullptr, message.c_str(), L"Shapeword", MB_OK | MB_ICONERROR);
        return 1;
    }
    // The window it opens may come to the front, as if this program had opened it.
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
