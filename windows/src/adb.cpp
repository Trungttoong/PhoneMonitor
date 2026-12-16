#include "adb.h"
#include <windows.h>
#include <vector>

std::wstring exeDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf, n);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}

int runProcess(const std::wstring& cmdline, std::string* output, unsigned timeoutMs) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd(cmdline.begin(), cmdline.end());
    cmd.push_back(0);
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return -1; }

    std::string out;
    char buf[4096];
    DWORD start = GetTickCount();
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD r = 0;
            if (ReadFile(rd, buf, sizeof(buf), &r, nullptr) && r > 0) out.append(buf, r);
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            DWORD r = 0;
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(rd, buf, sizeof(buf), &r, nullptr) && r > 0)
                out.append(buf, r);
            break;
        }
        if (GetTickCount() - start > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    if (output) *output = out;
    return (int)code;
}

static bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool Adb::init(const std::wstring& overridePath, const std::wstring& serial) {
    std::vector<std::wstring> candidates;
    if (!overridePath.empty()) candidates.push_back(overridePath);
    candidates.push_back(exeDir() + L"\\adb.exe");
    candidates.push_back(exeDir() + L"\\platform-tools\\adb.exe");
    wchar_t env[MAX_PATH];
    if (GetEnvironmentVariableW(L"ANDROID_HOME", env, MAX_PATH)) candidates.push_back(std::wstring(env) + L"\\platform-tools\\adb.exe");
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", env, MAX_PATH)) candidates.push_back(std::wstring(env) + L"\\Android\\Sdk\\platform-tools\\adb.exe");
    for (auto& c : candidates) {
        if (fileExists(c)) { adb_ = c; break; }
    }
    if (adb_.empty()) {
        wchar_t found[MAX_PATH];
        if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH, found, nullptr)) adb_ = found;
    }
    if (adb_.empty()) return false;
    if (!serial.empty()) serialArg_ = L" -s " + serial;
    return run(L"start-server", nullptr, 15000) == 0;
}

int Adb::run(const std::wstring& args, std::string* out, unsigned timeoutMs) {
    return runProcess(L"\"" + adb_ + L"\"" + serialArg_ + L" " + args, out, timeoutMs);
}
