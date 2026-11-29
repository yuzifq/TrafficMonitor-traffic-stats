#pragma once

#include <string>
#include <vector>

class CProcessFinder
{
public:
    struct ProcessEntry
    {
        std::wstring exeName;
        std::wstring exePath;
    };

    static std::vector<ProcessEntry> EnumerateProcesses();
};
