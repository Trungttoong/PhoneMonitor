#pragma once
#include <string>

// Runs a process, captures stdout+stderr. Returns exit code (or -1 on failure).
int runProcess(const std::wstring& cmdline, std::string* output = nullptr, unsigned timeoutMs = 30000);

class Adb {
public:
    bool init(const std::wstring& overridePath, const std::wstring& serial);
    int run(const std::wstring& args, std::string* out = nullptr, unsigned timeoutMs = 30000);
    const std::wstring& path() const { return adb_; }

private:
    std::wstring adb_;
    std::wstring serialArg_;
};

std::wstring exeDir();
