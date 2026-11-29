#include "ProcessFinder.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <array>

namespace
{
std::wstring QueryProcessPath(DWORD pid)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr)
    {
        return {};
    }

    std::array<wchar_t, 32768> buffer;
    DWORD size = static_cast<DWORD>(buffer.size());
    const BOOL found = QueryFullProcessImageNameW(process, 0, buffer.data(), &size);
    CloseHandle(process);
    return found ? std::wstring(buffer.data(), size) : std::wstring{};
}
}

std::vector<CProcessFinder::ProcessEntry> CProcessFinder::EnumerateProcesses()
{
    std::vector<ProcessEntry> processes;

    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return processes;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);

    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            processes.push_back({ entry.szExeFile, QueryProcessPath(entry.th32ProcessID) });
        } while (Process32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);
    return processes;
}
