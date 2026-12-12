#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

SYSTEMTIME fakeNow{ 2026, 10, 5, 16, 10, 0, 0, 0 };
void WINAPI FixtureLocalTime(SYSTEMTIME* value) { *value = fakeNow; }
bool rejectFileFlush{};
unsigned fileFlushCalls{};
BOOL WINAPI FixtureFileFlush(HANDLE file)
{
    ++fileFlushCalls;
    if (rejectFileFlush) { SetLastError(ERROR_WRITE_FAULT); return FALSE; }
    return FlushFileBuffers(file);
}
#define private public
#include "../ProcessTrafficPlugin/HistoryTrafficStore.h"
#undef private
#define GetLocalTime FixtureLocalTime
#define FlushFileBuffers FixtureFileFlush
#include "../ProcessTrafficPlugin/HistoryTrafficStore.cpp"
#undef FlushFileBuffers
#undef GetLocalTime

namespace
{
void Check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}
std::string Contents(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}
bool Preserved(const std::filesystem::path& path, const std::string& contents)
{
    const auto directory = path.parent_path() / L"recovery";
    if (!std::filesystem::exists(directory)) return false;
    for (const auto& file : std::filesystem::directory_iterator(directory))
        if (file.path().filename().wstring().rfind(path.filename().wstring() + L".", 0) == 0 && Contents(file.path()) == contents) return true;
    return false;
}
CHistoryTrafficStore::DateTimeRange Day()
{
    auto first = fakeNow, last = fakeNow;
    first.wHour = first.wMinute = 0;
    last.wHour = 23; last.wMinute = 59;
    return { first, last };
}
CHistoryTrafficStore::AppTotalEntry App(std::uint64_t rx, std::uint64_t tx, const std::wstring& path = L"C:\\One\\same.exe")
{
    CHistoryTrafficStore::AppTotalEntry app{ L"same.exe", path, rx, tx };
    app.identity = L"path:" + path;
    FILETIME timestamp{};
    SystemTimeToFileTime(&fakeNow, &timestamp);
    app.sampleStart = (static_cast<std::uint64_t>(timestamp.dwHighDateTime) << 32) | timestamp.dwLowDateTime;
    app.sampleEnd = app.sampleStart + 10000;
    return app;
}

void CrossMidnightRanges(const std::filesystem::path& fixture)
{
    const auto original_now = fakeNow;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    fakeNow = { 2026, 11, 0, 30, 23, 58, 0, 0 };
    const auto yesterday = Day();
    Check(store.Update({ App(100, 200) }), "Cannot seed the first minute before midnight");
    fakeNow.wMinute = 59;
    Check(store.Update({ App(30, 40) }), "Cannot seed the final minute before midnight");
    fakeNow = { 2026, 12, 0, 1, 0, 0, 0, 0 };
    Check(store.Update({ App(5, 7) }), "Cannot record traffic across midnight");
    const auto today = Day();
    const CHistoryTrafficStore::DateTimeRange combined{ yesterday.start, today.end };
    const auto rows = store.GetRangeAppTotals(combined);
    const auto total = store.GetRangeTotal(combined);
    Check(rows.size() == 1 && rows[0].rxTotalBytes == 135 && rows[0].txTotalBytes == 247 &&
        total.rxBytes == 135 && total.txBytes == 247, "A cross-midnight query counted cached previous-day bytes twice");
    Check(store.GetRangeTotal(yesterday).rxBytes == 130 && store.GetRangeTotal(today).rxBytes == 5,
        "Fixing the cross-midnight query changed either single-day total");
    Check(store.m_bucketByApp.size() == 1 && store.m_bucketTimeRangeByKey.size() == 1,
        "Old minutes remained in memory after midnight or a historical query");
    Check(store.GetAllTimeTotal().rxBytes == 135 && store.GetAllTimeTotal().txBytes == 247,
        "Cross-midnight queries changed all-time traffic");

    fakeNow.wHour = 23; fakeNow.wMinute = 59;
    Check(store.Update({ App(11, 13) }), "Cannot seed a minute for the idle rollover");
    ++fakeNow.wDay; fakeNow.wHour = fakeNow.wMinute = 0;
    Check(store.Checkpoint(true) && store.m_currentMinuteKey.empty(), "Idle rollover left the old minute uncommitted");
    Check(store.m_bucketByApp.empty() && store.m_bucketTimeRangeByKey.empty(), "Idle rollover retained yesterday's cache");
    const CHistoryTrafficStore::DateTimeRange extended{ yesterday.start, Day().end };
    const auto idle = store.GetRangeTotal(extended);
    CHistoryTrafficStore reopened;
    reopened.Initialize(fixture.wstring());
    const auto recovered = reopened.GetRangeTotal(extended);
    Check(idle.rxBytes == 146 && idle.txBytes == 260 && recovered.rxBytes == idle.rxBytes && recovered.txBytes == idle.txBytes,
        "Idle rollover or reopening lost or duplicated the final minute before midnight");
    fakeNow = today.start;
    Check(store.Update({App(2, 3)}) && store.GetRangeTotal(today).rxBytes == 18 &&
        store.GetAllTimeTotal().rxBytes == 148, "Clock rollback failed to reload committed buckets");
    fakeNow = original_now;
    std::cout << "PASS: continuous and idle midnight rollover, single-day totals, ranking, and restart agreement\n";
}

void StreamingDailyExport(const std::filesystem::path& fixture)
{
    const auto history = fixture / L"app_traffic_history";
    const auto day = history / L"2026/10/2026-10-15.tsv";
    std::filesystem::create_directories(day.parent_path());
    std::ofstream(history / L"apps.tsv") << "version\t4\napp\t1\tone.exe\napp\t2\ttwo.exe\n";
    std::ofstream(day) << "09:59\t1\t1\t1\n10:00\t1\t2\t3\n\t2\t4\t5\n10:01\t1\t6\t7\n";
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    store.GetAllTimeTotal();
    store.m_bucketTimeRangeByKey.clear();
    SYSTEMTIME at{2026, 10, 0, 15, 10, 0};
    const auto target = fixture / L"export.tsv";
    std::wstring error;
    Check(store.ExportRange({at, at}, target.wstring(), error), "Minute export failed");
    const auto expected = "10:00\tUpload\tDownload\none.exe\t3\t2\ntwo.exe\t5\t4\n";
    Check(Contents(target) == expected && store.m_bucketTimeRangeByKey.empty(),
        "Export cached old minutes, lost compact rows or ignored the range");
    std::ofstream(day, std::ios::app) << "99:00\t1\t2\t3\n";
    Check(!store.ExportRange({at, at}, target.wstring(), error) && Contents(target) == expected &&
        !std::filesystem::exists(target.wstring() + L".tmp"), "Invalid minute published a partial export");
    std::cout << "PASS: streaming daily export, compact minute bounds and atomic failure\n";
}

void IdentityAndLegacy(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 10; fakeNow.wMinute = 0;
    const auto root = fixture / L"app_traffic_history";
    const auto raw = root / L"2026/10/2026-10-16.tsv";
    std::filesystem::create_directories(raw.parent_path());
    std::ofstream(root / L"apps.tsv") << "version\t4\napp\t1\tlegacy.exe\n";
    const std::string original = "09:00\t1\ta\tb\n";
    std::ofstream(raw, std::ios::binary) << original;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.GetRangeTotal(Day()).rxBytes == 10, "Legacy fixture was not read");
    auto a = App(100, 200), b = App(300, 400, L"C:\\Two\\same.exe"), unknown = App(5, 6, L"");
    b.confidence = Traffic::Confidence::Incomplete;
    unknown.appName = L"PID4321"; unknown.identity = L"unknown:4321:0:1"; unknown.confidence = Traffic::Confidence::Unknown;
    Check(store.Update({ a, b, unknown }) && store.Checkpoint(true), "V2 history update/checkpoint failed");
    Check(Contents(raw) == original, "V2 overwrote legacy raw history before commit");
    Check(store.GetRangeAppTotals(Day()).size() == 4, "Same-name distinct paths or unknown ownership was merged");
    Check(store.GetAllTimeTotal().rxBytes == 415 && store.GetAllTimeTotal().txBytes == 617, "Legacy/new amount merge changed bytes");
    Check(store.AppendEngineMetadata(), "Cannot write the metadata retry fixture");
    ++fakeNow.wMinute;
    Check(store.Update({}), "Minute transition failed");
    Check(Contents(raw).rfind(original, 0) == 0, "V2 rewrote or removed legacy raw records");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    const auto apps = recovered.GetRangeAppTotals(Day());
    Check(apps.size() == 4 && recovered.GetAllTimeTotal().rxBytes == 415 && recovered.GetAllTimeTotal().txBytes == 617,
        "Restart duplicated or lost legacy/V2 history");
    unsigned sameNames{};
    for (const auto& app : apps)
    {
        if (app.appName == L"same.exe") { ++sameNames; Check(!app.identity.empty() && !app.exePath.empty(), "Path identity was lost"); }
        Check(app.appName.rfind(L"v2:", 0) != 0, "Internal identity escaped into the visible program name");
    }
    Check(sameNames == 2, "Visible names were not preserved for same-name paths");
    const auto metadata = recovered.GetEngineMetadata(Day());
    Check(metadata.cutover == a.sampleStart && metadata.sources == 1 && metadata.confidence == 7 && metadata.minutes == 1 && !metadata.corrupt,
        "Cutover, source, quality or retried metadata snapshots changed after restart");
    std::wstring error;
    const auto exported = fixture / L"export.tsv";
    Check(recovered.ExportRange(Day(), exported.wstring(), error), "V2/legacy export failed");
    const auto text = Contents(exported);
    Check(text.find("same.exe") != std::string::npos && text.find("legacy.exe") != std::string::npos && text.find("v2:") == std::string::npos,
        "Export lost real names or exposed internal identities");
    const auto rawBeforeExport = Contents(raw);
    for (const auto& protectedPath : { raw, root / L"apps.tsv", root / L"append.pending", fixture / L"app_traffic_state.tsv",
            fixture / L"history_traffic.dat", fixture / L"network_traffic_history/2026/10/2026-10-16.tsv" })
        Check(!recovered.ExportRange(Day(), protectedPath.wstring(), error), "Export was allowed to overwrite owned history/checkpoints");
    Check(Contents(raw) == rawBeforeExport, "Rejected export changed the raw history file");
    std::ofstream(raw.parent_path() / L"2026-10-16.quality.tsv", std::ios::app) << "10:00\tbroken\n";
    Check(recovered.GetEngineMetadata(Day()).corrupt && recovered.GetAllTimeTotal().rxBytes == 415,
        "Corrupt metadata silently changed traffic or was not diagnosed");
    std::cout << "PASS: legacy preservation, path-separated V2 names, unknown ownership, restart, metadata retry/CRC and export\n";
}
void DamagedDictionaryAndRaw(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 10; fakeNow.wMinute = 0;
    const auto root = fixture / L"app_traffic_history";
    const auto raw = root / L"2026/10/2026-10-16.tsv";
    std::filesystem::create_directories(raw.parent_path());
    const auto dictionary = root / L"apps.tsv";
    const std::string good = "version\t4\napp\t1\tlegacy.exe\n";
    std::ofstream(raw) << "09:00\t1\ta\tb\n";
    std::ofstream(dictionary) << "version\t4\napp\t!\tbroken.exe\n";
    const auto original = Contents(dictionary);
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    store.GetAllTimeTotal();
    Check(!store.IsReady() && !store.Update({ App(7, 9) }) && Contents(dictionary) == original,
        "Damaged dictionary was treated as an empty database or overwritten");
    std::filesystem::remove(dictionary);
    store.GetAllTimeTotal();
    Check(!store.IsReady() && !store.Update({ App(7, 9) }) && !std::filesystem::exists(dictionary),
        "Missing dictionary was silently recreated over existing history IDs");
    std::ofstream(dictionary) << good;
    Check(store.GetRangeTotal(Day()).rxBytes == 10 && store.IsRangeHealthy(Day()) && store.IsAllTimeHealthy(),
        "Restoring a dictionary did not safely reload the original bytes");
    std::ofstream(raw, std::ios::app) << "corrupt\n";
    CHistoryTrafficStore damaged;
    damaged.Initialize(fixture.wstring());
    damaged.GetRangeTotal(Day());
    Check(damaged.IsReady() && !damaged.IsRangeHealthy(Day()) && !damaged.IsAllTimeHealthy() &&
        damaged.GetEngineMetadata(Day()).corrupt,
        "Malformed raw data was presented as complete zero/partial traffic");
    const auto before = Contents(raw);
    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount> totals{ { L"sentinel", { 3, 5 } } };
    Check(!damaged.AddMinuteFileTotals(raw.wstring(), Day(), totals) && totals.size() == 1 && totals.at(L"sentinel").rxBytes == 3,
        "A failed raw read leaked its partial prefix into fallback totals");
    Check(Contents(raw) == before, "Corrupt-history checks modified the original raw bytes");
    std::cout << "PASS: damaged/missing dictionary blocks unsafe writes; corrupt raw is unknown and fallback reads are atomic\n";
}

void ArchiveFallback(const std::filesystem::path& fixture)
{
    const auto root = fixture / L"app_traffic_history";
    const auto raw = root / L"2026/10/2026-10-15.tsv";
    const auto archive = raw.parent_path() / L"2026-10.tmh";
    std::filesystem::create_directories(raw.parent_path());
    std::ofstream(root / L"apps.tsv") << "version\t4\napp\t1\tlegacy.exe\n";
    std::ofstream(raw) << "09:00\t1\ta\tb\ncorrupt\n";
    const std::vector<unsigned char> payload{ 1, 0x9c, 4, 1, 0, 10, 11 };
    const auto writeArchive = [&](std::uint64_t indexedRx) {
        std::ofstream out(archive, std::ios::binary);
        const auto little = [&](std::uint64_t value, unsigned bytes) {
            for (unsigned i = 0; i < bytes; ++i) { out.put(static_cast<char>(value & 255)); value >>= 8; }
        };
        out.write("TMH2", 4); little(2, 2); little(2026, 2); little(10, 1); little(0, 1);
        little(1, 4); little(1, 4);
        out.put(10); out.write("legacy.exe", 10);
        little(15, 1); little(kTmhHeaderSize + 11 + kTmhDayIndexSize, 8); little(payload.size(), 8);
        little(1, 8); little(indexedRx, 8); little(11, 8); little(CalculateCrc32(payload.data(), payload.size()), 4);
        out.write(reinterpret_cast<const char*>(payload.data()), payload.size());
    };
    writeArchive(10);
    const auto rawBefore = Contents(raw), archiveBefore = Contents(archive);
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    auto range = Day(); range.start.wDay = range.end.wDay = 15;
    range.start.wHour = range.end.wHour = 9; range.start.wMinute = 0; range.end.wMinute = 1;
    const auto amount = store.GetRangeTotal(range);
    Check(amount.rxBytes == 10 && amount.txBytes == 11 && store.IsRangeHealthy(range),
        "TMH fallback duplicated a damaged raw file's valid prefix or lost the archive");
    Check(Contents(raw) == rawBefore && Contents(archive) == archiveBefore, "Archive fallback rewrote history");
    std::filesystem::rename(raw, raw.wstring() + L".fixture");
    const auto exported = fixture / L"archive-export.tsv";
    std::wstring error;
    Check(store.ExportRange(range, exported.wstring(), error), "Cannot export legacy TMH archive");
    const auto expected = Contents(exported);
    Check(expected == "09:00\tUpload\tDownload\nlegacy.exe\t11\t10\n", "Legacy archive export changed");

    // The payload and its CRC pass. The day total fails after the record callback.
    writeArchive(12);
    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount> totals{ { L"legacy.exe", { 3, 5 } } };
    Check(!AddTmhRangeTotals(archive, range.start, range.end, totals) && totals.size() == 1 &&
        totals.at(L"legacy.exe").rxBytes == 3 && totals.at(L"legacy.exe").txBytes == 5,
        "A rejected archive changed previously accumulated totals");
    Check(!store.ExportRange(range, exported.wstring(), error) && Contents(exported) == expected,
        "A rejected archive replaced a previous export");
    std::cout << "PASS: TMH fallback, legacy export and atomic rejection of invalid archive totals\n";
}
void MixedSourceMetadata(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 10; fakeNow.wMinute = 5;
    auto etw = App(101, 202), estats = App(303, 404);
    estats.source = Traffic::Source::EStats;
    estats.confidence = Traffic::Confidence::Incomplete;
    estats.sampleStart = etw.sampleEnd;
    estats.sampleEnd = estats.sampleStart + 10000;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ etw, estats }) && store.Checkpoint(true), "Mixed-source minute checkpoint failed");
    const auto quality = store.GetEngineMetadata(Day());
    Check(quality.sources == 3 && quality.confidence == 3 && !quality.corrupt,
        "Mixed-source quality lost a source or the worst completeness flag");
    Check(store.GetRangeAppTotals(Day()).size() == 1 && store.GetRangeTotal(Day()).rxBytes == 404 &&
        store.GetRangeTotal(Day()).txBytes == 606, "Mixed sources duplicated a visible app or changed bytes");
    ++fakeNow.wMinute;
    Check(store.Update({}), "Mixed-source minute commit failed");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetEngineMetadata(Day()).sources == 3 && recovered.GetAllTimeTotal().rxBytes == 404 &&
        recovered.GetAllTimeTotal().txBytes == 606 && recovered.GetRangeAppTotals(Day()).size() == 1,
        "Mixed-source provenance or amounts changed across restart");
    std::cout << "PASS: mixed-source same-app amounts and source/confidence metadata survive checkpoint, minute commit and restart\n";
}

void IoFailure(const std::filesystem::path& fixture, bool state_failure)
{
    fakeNow.wHour = 11; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    store.GetAllTimeTotal();
    const auto block = state_failure ? fixture / L"app_traffic_state.tsv.new" : fixture / L"app_traffic_history/current.tmp.new";
    std::filesystem::create_directories(block);
    Check(store.Update({ App(42, 61) }), "Applied RAM deltas were incorrectly reported as unapplied");
    Check(!store.IsWriteHealthy() && store.GetAllTimeTotal().rxBytes == 42, "Write failure lost or duplicated applied traffic");
    std::filesystem::remove(block);
    Check(store.Checkpoint(true), "Idle checkpoint retry did not recover after the file became writable");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetAllTimeTotal().rxBytes == 42 && recovered.GetAllTimeTotal().txBytes == 61,
        "Recovered checkpoint/state replayed an already applied delta");
    std::cout << "PASS: " << (state_failure ? "state" : "checkpoint") << " failure, truthful RAM acknowledgment and idle durable retry\n";
}
void StateFailureAtMidnight(const std::filesystem::path& fixture, bool legacy)
{
    const auto original = fakeNow;
    const auto range = Day();
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({App(100, 10)}) && store.Checkpoint(true), "Cannot seed state recovery");
    const auto block = fixture / L"app_traffic_state.tsv.new";
    const auto checkpoint = fixture / L"app_traffic_history/current.tmp";
    std::filesystem::create_directory(block);
    Check(store.Update({App(50, 5)}) && !store.Checkpoint(true), "State write should be blocked");
    ++fakeNow.wDay;
    fakeNow.wHour = fakeNow.wMinute = 0;
    Check(!store.Checkpoint(true) && std::filesystem::exists(checkpoint), "Lost checkpoint before state was durable");
    if (legacy) std::filesystem::remove(checkpoint);
    else
    {
        CHistoryTrafficStore interrupted;
        interrupted.Initialize(fixture.wstring());
        Check(interrupted.GetAllTimeTotal().rxBytes == 150 && std::filesystem::exists(checkpoint),
            "A second interrupted recovery discarded the committed checkpoint");
    }
    std::filesystem::remove(block);
    for (int i = 0; i < 2; ++i)
    {
        CHistoryTrafficStore reopened;
        reopened.Initialize(fixture.wstring());
        const auto amount = reopened.GetAllTimeTotal();
        Check(amount.rxBytes == 150 && amount.txBytes == 15 && reopened.GetRangeTotal(range).rxBytes == 150 &&
            reopened.IsAllTimeHealthy() && !std::filesystem::exists(checkpoint), "State and raw history disagree on restart");
    }
    const auto metadata = Contents(fixture / L"app_traffic_history/2026/10/2026-10-16.quality.tsv");
    Check(metadata.find("2026-10-16 ") != std::string::npos && metadata.find("2026-10-16 ") == metadata.rfind("2026-10-16 "),
        "Commit or restart duplicated the same quality record");
    fakeNow = original;
    std::cout << "PASS: committed minute with blocked state and repeated restart, legacy=" << legacy << '\n';
}

void IpRecovery(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    store.GetAllTimeTotal();
    const auto root = fixture / L"ip_traffic_history";
    const auto identity = App(0, 0).identity;
    const Traffic::RemoteAmounts bytes{ { identity, { { { 203, 0, 113, 2 }, 100, 7, 4 } } } };
    auto now = fakeNow;
    now.wHour = 10;
    now.wMinute = 0;
    const auto count = [&](CHistoryTrafficStore& target) {
        return target.GetIpTotals(Day(), identity)[L"203.0.113.2"].rxBytes;
    };
    std::ofstream(root) << "blocked";
    for (int i = 0; i < 3; ++i)
    {
        store.UpdateIpHistory(bytes, now);
        ++now.wMinute;
    }
    Check(!store.IsIpWriteHealthy() && count(store) == 300, "Failed IP writes lost buffered minutes");
    std::filesystem::remove(root);
    store.UpdateIpHistory(bytes, now);
    Check(store.IsIpWriteHealthy() && !store.DroppedIpBatches() && count(store) == 400, "IP retry discarded the oldest minute");
    store.UpdateIpHistory(bytes, now);
    Check(count(store) == 500, "Live deltas were omitted or counted twice");
    for (auto& minute : store.m_ipMinutes) minute.lastWrite = 0;
    store.UpdateIpHistory({}, now);
    store.UpdateIpHistory({}, now, true);
    Check(count(store) == 500, "Idle IP checkpoint duplicated bytes");
    CHistoryTrafficStore read;
    read.Initialize(fixture.wstring());
    read.GetAllTimeTotal();
    const auto path = root / L"2026/10/16/10-00.tsv";
    const auto lock = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "Cannot lock IP fixture");
    Check(count(read) == 400 && !read.IsIpReadHealthy(), "Partial IP scan was reported complete");
    CloseHandle(lock);
    Check(count(read) == 500 && read.IsIpReadHealthy() && count(read) == 500, "IP retry cached partial or duplicated totals");
    read.GetIpTotals(Day(), L"another");
    read.UpdateIpHistory(bytes, now);
    Check(count(read) == 600, "Inactive cached app missed a concurrent write");
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    twice.GetAllTimeTotal();
    Check(count(twice) == 600, "Same-minute restart overwrote previous IP samples");
    std::cout << "PASS: IP write outage, idle deltas, failed read retry, repeated same-minute restart\n";
}

void IpQueueLimit(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore s;
    s.Initialize(fixture.wstring());
    s.GetAllTimeTotal();
    const auto root = fixture / L"ip_traffic_history";
    std::ofstream(root) << "blocked";
    const Traffic::RemoteAmounts bytes{ { L"ip-limit", { { { 203, 0, 113, 3 }, 100, 7, 4 } } } };
    auto now = fakeNow;
    for (now.wMinute = 0; now.wMinute <= s.m_ipMinutes.size(); ++now.wMinute)
        s.UpdateIpHistory(bytes, now);
    Check(!s.IsIpWriteHealthy() && s.DroppedIpBatches() == 1, "IP overflow was silent");
    std::filesystem::remove(root);
    s.UpdateIpHistory(bytes, now);
    Check(s.IsIpWriteHealthy() && s.GetIpTotals(Day(), L"ip-limit").at(L"203.0.113.3").rxBytes ==
        100 * (s.m_ipMinutes.size() + 1), "IP overflow evicted old data or prevented recovery");
    now.wMinute = 0;
    Check(s.GetIpTotals({now, now}, L"ip-limit").at(L"203.0.113.3").rxBytes == 100, "Oldest IP minute was overwritten");
    std::cout << "PASS: bounded IP backlog, visible overflow and recovery\n";
}

void NumericFields()
{
    std::uint64_t decoded{};
    Check(TryParseUInt64(L"18446744073709551615", decoded) && decoded == UINT64_MAX &&
        !TryParseUInt64(L"18446744073709551616", decoded) && !TryParseUInt64(L"-1", decoded) &&
        !TryParseUInt64(L"1x", decoded) && !TryParseUInt64(L"", decoded), "Decimal field validation changed");
    for (std::uint64_t value = 0; value < 62; ++value)
        Check(TryParseStoredAppId(std::wstring(1, kBase62Digits[value]), decoded) && decoded == value, "Base62 alphabet changed");
    for (const std::uint64_t value : { 62ULL, 3843ULL, 3844ULL, 4294967296ULL, UINT64_MAX })
        Check(TryParseStoredAppId(FormatStoredAppId(value), decoded) && decoded == value, "Base62 round trip failed");
    for (const auto* invalid : { L"", L"00", L"01", L"!", L"ZZZZZZZZZZZ", L"100000000000" })
        Check(!TryParseStoredAppId(invalid, decoded), "Invalid Base62 accepted");
    std::cout << "PASS: strict decimal and Base62 alphabet, canonical forms and 64-bit bounds\n";
}

void GapOnlyMetadata(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 10; fakeNow.wMinute = 9;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    auto gap = App(0, 0);
    gap.confidence = Traffic::Confidence::Incomplete;
    Check(store.Update({ gap }) && store.Checkpoint(true), "Zero-byte gap checkpoint failed");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check((recovered.GetEngineMetadata(Day()).confidence & 2) && !recovered.GetAllTimeTotal().rxBytes &&
        recovered.GetRangeAppTotals(Day()).empty(), "Gap-only restart lost uncertainty or invented an application amount");
    const auto blocked = fixture / L"app_traffic_history/2026/10/2026-10-16.quality.tsv";
    std::filesystem::create_directories(blocked);
    ++fakeNow.wMinute;
    Check(!recovered.Update({ App(7, 11) }), "Failed gap append consumed a later traffic batch");
    std::filesystem::remove(blocked);
    Check(recovered.Update({ App(7, 11) }) && recovered.Checkpoint(true), "Gap-only append retry failed");
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    Check((twice.GetEngineMetadata(Day()).confidence & 2) && twice.GetAllTimeTotal().rxBytes == 7 &&
        twice.GetAllTimeTotal().txBytes == 11, "Gap commit retry lost provenance or repeated traffic");
    std::cout << "PASS: zero-byte gaps survive checkpoint, restart and append failure without fabricated traffic\n";
}
void MinuteRetry(const std::filesystem::path& fixture, bool metadata_failure)
{
    fakeNow.wHour = 12; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }), "Initial minute update failed");
    const auto block = metadata_failure ? fixture / L"app_traffic_history/2026/10/2026-10-16.quality.tsv" :
        fixture / L"app_traffic_history/current.tmp.new";
    std::filesystem::create_directories(block);
    ++fakeNow.wMinute;
    Check(!store.Update({ App(7, 11) }) && store.GetAllTimeTotal().rxBytes == 13,
        "Failed minute commit consumed the next pending batch");
    std::filesystem::remove(block);
    Check(store.Update({ App(7, 11) }) && store.Checkpoint(true), "Retried minute commit failed");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetAllTimeTotal().rxBytes == 20 && recovered.GetAllTimeTotal().txBytes == 28 &&
        recovered.GetRangeTotal(Day()).rxBytes == 20, "Minute/metadata retry duplicated a partially committed block");
    std::cout << "PASS: " << (metadata_failure ? "metadata append" : "minute checkpoint") << " failure/retry without losing or repeating the pending batch\n";
}
void DateParsing()
{
    SYSTEMTIME value{}, last{};
    Check(CHistoryTrafficStore::TryParseStoredTime(L"2024-02-29 23:59", value), "Leap day rejected");
    for (const auto* invalid : { L"2026-02-30 12:00", L"2026-13-01 12:00", L"2026-01-01 24:00", L"2026-01-01 12:60",
            L"2026-1-01 12:00", L"2026-01-01 12:00junk", L"abcd-01-01 12:00" })
        Check(!CHistoryTrafficStore::TryParseStoredTime(invalid, value), "Invalid fixed-format time accepted");
    Check(CHistoryTrafficStore::TryParseBucketKey(L"2026-10-16", value, last) && value.wHour == 0 && last.wHour == 23 && last.wMinute == 59,
        "Legacy day bucket semantics changed");
    std::cout << "PASS: strict fixed dates, leap day, invalid separators/ranges/trailing input and legacy day buckets\n";
}
void DamagedCheckpointMetadata(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 13; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(71, 83) }) && store.Checkpoint(true), "Cannot create checkpoint metadata fixture");
    const auto path = fixture / L"app_traffic_history/current.tmp";
    auto text = Contents(path);
    const auto begin = text.find("engine\t");
    Check(begin != std::string::npos, "No engine metadata in checkpoint");
    text.replace(begin, text.find('\n', begin) - begin, "engine\tcorrupt");
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetAllTimeTotal().rxBytes == 71 && recovered.GetAllTimeTotal().txBytes == 83,
        "Damaged provenance changed otherwise valid traffic bytes");
    const auto metadata = recovered.GetEngineMetadata(Day());
    Check(metadata.corrupt && (metadata.confidence & 4), "Damaged provenance was silently presented as complete");
    std::cout << "PASS: corrupt checkpoint provenance preserves bytes and marks source/quality unknown\n";
}
void InterruptedAppend(const std::filesystem::path& fixture, unsigned kind)
{
    fakeNow.wHour = 14; fakeNow.wMinute = 0;
    const auto history = fixture / L"app_traffic_history";
    const auto raw = history / L"2026/10/2026-10-16.tsv";
    std::filesystem::create_directories(raw.parent_path());
    const std::string prefix = "09:00\t1\ta\tb\n";
    std::ofstream(raw, std::ios::binary) << prefix;
    std::ofstream(history / L"apps.tsv") << "version\t4\napp\t1\tlegacy.exe\n";
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(100, 200), App(300, 400, L"C:\\Two\\same.exe") }) && store.Checkpoint(true), "Cannot prepare interrupted append checkpoint");
    std::vector<std::pair<std::wstring, CHistoryTrafficStore::TrafficAmount>> entries(store.m_currentMinuteTotals.begin(), store.m_currentMinuteTotals.end());
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string block;
    bool first = true;
    for (const auto& entry : entries)
    {
        block += WideToUtf8((first ? L"14:00" : std::wstring{}) + L"\t" + FormatStoredAppId(store.m_appIdByName.at(entry.first)) +
            L"\t" + FormatStoredAppId(entry.second.rxBytes) + L"\t" + FormatStoredAppId(entry.second.txBytes)) + '\n';
        first = false;
    }
    RawAppendHeader header{};
    {
        ManagedFile file;
        file.value = CreateFileW(raw.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        BY_HANDLE_FILE_INFORMATION identity{};
        Check(file.value != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file.value, &identity), "Cannot read fixture file identity");
        header.offset = prefix.size(); header.volume = identity.dwVolumeSerialNumber;
        header.indexHigh = identity.nFileIndexHigh; header.indexLow = identity.nFileIndexLow;
        header.date = (2026u << 16) | (10u << 8) | 16; header.minute = 14 * 60;
        header.allRx = 410; header.allTx = 611;
        header.transaction = store.m_currentCommitId;
        header.cutover = store.m_engine.cutover; header.firstEvent = store.m_currentEngine.firstEvent; header.lastEvent = store.m_currentEngine.lastEvent;
        header.sources = store.m_currentEngine.sources; header.confidence = store.m_currentEngine.confidence;
        Check(AnchorHash(file.value, header.offset, header.anchorHash) && WriteAppendJournal(history.wstring(), header, block), "Cannot persist interrupted append journal");
    }
    auto partial = block.substr(0, block.find('\n') + 4);
    if (kind == 1) partial.back() ^= 1;
    std::ofstream(raw, std::ios::binary | std::ios::app) << partial;
    if (kind == 2) std::ofstream(AppendJournalPath(history.wstring()), std::ios::binary | std::ios::trunc) << "broken";
    const auto before = Contents(raw);
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    if (!kind)
    {
        Check(recovered.GetRangeTotal(Day()).rxBytes == 410 && recovered.GetAllTimeTotal().txBytes == 611,
            "Crash recovery duplicated a fully written prefix or lost the rest of a minute");
        Check(Contents(raw) == prefix + block && !std::filesystem::exists(AppendJournalPath(history.wstring())),
            "Crash recovery changed older bytes, repeated rows or left a completed journal");
        CHistoryTrafficStore twice;
        twice.Initialize(fixture.wstring());
        Check(twice.GetRangeTotal(Day()).rxBytes == 410 && Contents(raw) == prefix + block,
            "Reopening a completed append replayed its transaction");
        std::cout << "PASS: partial multi-row append crash recovery resumes exact suffix without rewriting/truncating old history\n";
    }
    else
    {
        recovered.GetAllTimeTotal();
        Check(!recovered.IsReady() && !recovered.IsWriteHealthy() && Contents(raw) == before && !recovered.Update({ App(1, 2) }),
            "Conflicting/corrupt append journal was guessed, overwritten or accepted as a healthy ledger");
        std::wstring error;
        Check(!recovered.ExportRange(Day(), (fixture / L"export.tsv").wstring(), error), "Unavailable history was exported as measured zero");
        const auto state_before = Contents(fixture / L"app_traffic_state.tsv");
        recovered.SetPreferredRange(Day());
        recovered.SetPreferredLanguage(CHistoryTrafficStore::DisplayLanguage::English);
        Check(Contents(fixture / L"app_traffic_state.tsv") == state_before,
            "UI preferences overwrote state while append recovery was blocked");
        std::cout << "PASS: " << (kind == 1 ? "conflicting raw prefix" : "corrupt append journal") << " preserves all existing bytes and blocks unsafe recovery\n";
    }
}
void SameMinuteTransactions(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 15; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(100, 200) }), "Cannot prepare same-minute first transaction");
    const auto first_id = store.m_currentCommitId;
    Check(store.FlushCurrentMinute(), "Cannot commit same-minute first transaction");
    const auto raw = fixture / L"app_traffic_history/2026/10/2026-10-16.tsv";
    const auto first_block = Contents(raw);
    Check(store.Update({ App(100, 200) }) && store.m_currentCommitId > first_id && store.Checkpoint(true),
        "A new same-minute batch reused the previous transaction identity");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetRangeTotal(Day()).rxBytes == 200 && recovered.GetAllTimeTotal().txBytes == 400,
        "An earlier same-minute commit discarded legitimate identical new traffic on restart");
    Check(recovered.FlushCurrentMinute() && Contents(raw) == first_block + first_block,
        "An identical tail was mistaken for a replay instead of a distinct transaction");
    ++fakeNow.wMinute;
    Check(recovered.Update({ App(11, 22) }) && recovered.FlushCurrentMinute(), "Cannot prepare forward-clock transaction");
    --fakeNow.wMinute;
    Check(recovered.Update({ App(100, 200) }) && recovered.Checkpoint(true), "Clock rollback batch failed");
    CHistoryTrafficStore rollback;
    rollback.Initialize(fixture.wstring());
    Check(rollback.GetRangeTotal(Day()).rxBytes == 311 && rollback.GetAllTimeTotal().txBytes == 622 && rollback.FlushCurrentMinute(),
        "Clock rollback reused a stale minute commit or duplicated a prior transaction");
    const auto complete = Contents(raw);
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    Check(twice.GetRangeTotal(Day()).rxBytes == 311 && Contents(raw) == complete,
        "Reopening a committed transaction replayed identical bytes");
    std::cout << "PASS: unique same-minute transactions, identical legitimate payloads, clock rollback and restart replay\n";
}
void CommitMarkerFailure(const std::filesystem::path& fixture)
{
    fakeNow.wHour = 16; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }), "Cannot prepare failed commit marker");
    const auto blocked = fixture / L"app_traffic_history/current.commit.new";
    std::filesystem::create_directories(blocked);
    ++fakeNow.wMinute;
    Check(!store.Update({ App(7, 11) }), "A failed commit marker consumed the next batch");
    const auto raw = fixture / L"app_traffic_history/2026/10/2026-10-16.tsv";
    const auto appended = Contents(raw);
    Check(!appended.empty() && std::filesystem::exists(fixture / L"app_traffic_history/append.pending"),
        "A failed commit marker lost its durable append intent");
    std::filesystem::remove(blocked);
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetRangeTotal(Day()).rxBytes == 13 && Contents(raw) == appended && recovered.Update({ App(7, 11) }) &&
        recovered.Checkpoint(true) && recovered.GetAllTimeTotal().rxBytes == 20,
        "Restart after marker failure repeated appended bytes or lost the unaccepted batch");
    std::cout << "PASS: append completed but commit marker failed; restart resumes marker without repeated traffic\n";
}
void DurableReplacement(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.Checkpoint(true), "Cannot seed durable replacement fixture");
    const auto root = fixture / L"app_traffic_history";
    const auto marker = root / L"current.commit";
    Check(WriteCommittedMinute(marker.wstring(), L"2026-10-16 09:00", 1), "Cannot seed durable marker");
    const auto checkpoint = root / L"current.tmp", dictionary = root / L"apps.tsv", state = fixture / L"app_traffic_state.tsv";
    const auto oldCheckpoint = Contents(checkpoint), oldDictionary = Contents(dictionary), oldState = Contents(state), oldMarker = Contents(marker);
    const auto calls = fileFlushCalls;
    rejectFileFlush = true;
    try
    {
        Check(!store.SaveCheckpoint() && !store.SaveAppDictionary() && !store.SaveState() &&
            !WriteCommittedMinute(marker.wstring(), L"2026-10-16 10:00", 2), "A failed file flush published a replacement");
        Check(fileFlushCalls == calls + 4 && Contents(checkpoint) == oldCheckpoint && Contents(dictionary) == oldDictionary &&
            Contents(state) == oldState && Contents(marker) == oldMarker, "Flush failure changed an existing valid file");
    }
    catch (...) { rejectFileFlush = false; throw; }
    rejectFileFlush = false;
    Check(store.SaveCheckpoint() && store.SaveAppDictionary() && store.SaveState() &&
        WriteCommittedMinute(marker.wstring(), L"2026-10-16 10:00", 2), "File replacement did not retry after flush recovery");
    Check(fileFlushCalls == calls + 8, "A critical replacement bypassed FlushFileBuffers");
    std::cout << "PASS: checkpoint, dictionary, state and marker flush before replacement; failed flush preserves originals and retries\n";
}

void ZeroedRestartFiles(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.FlushCurrentMinute() && store.Update({ App(3, 5) }) && store.Checkpoint(true),
        "Cannot seed zero-filled restart fixture");
    const auto root = fixture / L"app_traffic_history";
    const auto raw = root / L"2026/10/2026-10-16.tsv";
    const auto checkpoint = root / L"current.tmp", state = fixture / L"app_traffic_state.tsv";
    const auto original = Contents(raw), dictionary = Contents(root / L"apps.tsv");
    const std::string zeroCheckpoint(Contents(checkpoint).size(), '\0'), zeroState(Contents(state).size(), '\0');
    std::ofstream(checkpoint, std::ios::binary | std::ios::trunc) << zeroCheckpoint;
    std::ofstream(state, std::ios::binary | std::ios::trunc) << zeroState;
    CHistoryTrafficStore repaired;
    repaired.Initialize(fixture.wstring());
    Check(repaired.GetAllTimeTotal().rxBytes == 13 && repaired.GetAllTimeTotal().txBytes == 17 && repaired.IsReady() &&
        repaired.IsAllTimeHealthy() && Contents(raw) == original && Contents(root / L"apps.tsv") == dictionary &&
        Preserved(checkpoint, zeroCheckpoint) && Preserved(state, zeroState) && Utils::HasHistoryRecovery(fixture.wstring()),
        "Automatic quarantine did not preserve evidence and rebuild exact committed totals");
    Check(repaired.Update({ App(1, 2) }) && repaired.Checkpoint(true), "Fresh collection failed after automatic recovery");
    CHistoryTrafficStore restarted;
    restarted.Initialize(fixture.wstring());
    Check(restarted.GetAllTimeTotal().rxBytes == 14 && restarted.GetAllTimeTotal().txBytes == 19 &&
        Contents(raw) == original && Preserved(checkpoint, zeroCheckpoint),
        "Repaired restart invented missing bytes, replayed old traffic or changed preserved evidence");
    std::cout << "PASS: all-zero state/checkpoint automatically quarantined; exact committed totals rebuilt and collection resumes\n";
}

void TransactionChecksum(const std::filesystem::path& fixture, bool marker)
{
    fakeNow.wHour = 17; fakeNow.wMinute = 0;
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.Checkpoint(true), "Cannot prepare transaction checksum fixture");
    const auto checkpoint = fixture / L"app_traffic_history/current.tmp";
    const auto path = marker ? fixture / L"app_traffic_history/current.commit" : checkpoint;
    if (marker)
    {
        const auto id = store.m_currentCommitId;
        Check(store.FlushCurrentMinute(), "Cannot prepare checksummed commit marker");
        Check(WriteCommittedMinute(path.wstring(), L"2026-10-16 17:00", id), "Cannot prepare marker checksum");
        Check(store.Update({ App(13, 17) }) && store.Checkpoint(true), "Cannot prepare later same-minute checkpoint");
    }
    auto text = Contents(path);
    const auto at = marker ? text.find('\t') + 1 : text.find("transaction\t") + 12;
    Check(at < text.size() && text[at] >= '0' && text[at] <= '9', "No transaction ID to damage");
    text[at] = text[at] == '9' ? '8' : static_cast<char>(text[at] + 1);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    const auto before = Contents(checkpoint);
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    const auto expected = marker ? 13ULL : 0ULL;
    Check(recovered.GetAllTimeTotal().rxBytes == expected && recovered.IsReady() &&
        Preserved(path, text) && Preserved(checkpoint, before) && recovered.Update({ App(1, 2) }) && recovered.Checkpoint(true),
        "Corrupted transaction metadata was guessed, replayed, or blocked future collection");
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    Check(twice.GetAllTimeTotal().rxBytes == expected + 1, "Recovered transaction replayed after another restart");
    std::cout << "PASS: " << (marker ? "commit marker" : "checkpoint") << " checksum failure preserves evidence, rebuilds totals and resumes without replay\n";
}

void StateIntegrity(const std::filesystem::path& fixture, unsigned kind)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.FlushCurrentMinute() && store.Update({ App(3, 5) }) && store.Checkpoint(true),
        "Cannot seed state integrity test");
    const auto path = fixture / L"app_traffic_state.tsv";
    auto damaged = Contents(path);
    if (kind == 0) damaged[damaged.find("all_time\t") + 9] = '9';
    else if (kind == 1) damaged.resize(damaged.find("checksum\t"));
    else
    {
        const auto begin = damaged.find("state_checksum_version\t");
        damaged.erase(begin, damaged.find('\n', begin) + 1 - begin);
        damaged.resize(damaged.find("checksum\t"));
    }
    std::ofstream(path, std::ios::binary | std::ios::trunc) << damaged;
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetAllTimeTotal().rxBytes == 16 && recovered.GetRangeTotal(Day()).txBytes == 22 && recovered.IsReady(),
        "State checksum/truncation recovery lost valid pending bytes or inflated totals");
    Check(kind == 2 ? !Preserved(path, damaged) : Preserved(path, damaged), "Legacy state compatibility or corrupt state isolation failed");
    Check(recovered.Update({ App(1, 2) }) && recovered.Checkpoint(true), "Cannot persist after state recovery");
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    Check(twice.GetAllTimeTotal().rxBytes == 17 && twice.GetAllTimeTotal().txBytes == 24, "State recovery repeated pending bytes");
    std::cout << "PASS: state " << kind << " integrity, legacy compatibility and repeated restart\n";
}

void QuarantineFailure(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.FlushCurrentMinute() && store.Update({ App(3, 5) }) && store.Checkpoint(true), "Cannot seed quarantine failure");
    const auto state = fixture / L"app_traffic_state.tsv", checkpoint = fixture / L"app_traffic_history/current.tmp";
    const auto before = Contents(state);
    const std::string damaged(128, '\0');
    std::ofstream(checkpoint, std::ios::binary | std::ios::trunc) << damaged;
    const auto locked = CreateFileW(state.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "Cannot lock recovery source");
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    recovered.GetAllTimeTotal();
    const bool safe = !recovered.IsReady() && !recovered.Update({ App(1, 2) }) && Contents(state) == before && Contents(checkpoint) == damaged;
    CloseHandle(locked);
    Check(safe, "Failed quarantine overwrote evidence or accepted traffic");
    Check(recovered.GetAllTimeTotal().rxBytes == 13 && recovered.IsReady() && recovered.Update({ App(1, 2) }) && recovered.Checkpoint(true),
        "Recovery failed to retry after the lock was released, or kept uncommitted cached totals");
    std::cout << "PASS: quarantine failure preserves originals; retry excludes lost pending bytes from otherwise valid state\n";
}

void MissingOrStaleCheckpoint(const std::filesystem::path& fixture, unsigned kind)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    Check(store.Update({ App(13, 17) }) && store.Checkpoint(true), "Cannot seed stale checkpoint");
    const auto checkpoint = fixture / L"app_traffic_history/current.tmp", state = fixture / L"app_traffic_state.tsv";
    const auto previous = Contents(checkpoint);
    if (kind == 2)
        Check(store.Update({ App(3, 5) }) && store.Checkpoint(true), "Cannot advance same transaction checkpoint");
    else
        Check(store.FlushCurrentMinute() && store.Update({ App(3, 5) }) && store.Checkpoint(true), "Cannot advance checkpoint transaction");
    const auto savedState = Contents(state);
    if (kind == 0) std::filesystem::remove(checkpoint);
    else
    {
        if (kind == 1) Check(store.FlushCurrentMinute(), "Cannot commit newer transaction");
        std::ofstream(checkpoint, std::ios::binary | std::ios::trunc) << previous;
    }
    CHistoryTrafficStore recovered;
    recovered.Initialize(fixture.wstring());
    const auto expected = kind == 1 ? 16ULL : 13ULL;
    Check(recovered.GetAllTimeTotal().rxBytes == expected && recovered.GetRangeTotal(Day()).rxBytes == expected && recovered.IsReady(),
        "Missing/stale checkpoint repeated committed bytes or retained unrecorded cached traffic");
    if (kind != 1) Check(Preserved(state, savedState), "State containing lost pending bytes was not preserved");
    Check(recovered.Update({ App(1, 2) }) && recovered.Checkpoint(true), "Cannot collect after missing/stale checkpoint");
    CHistoryTrafficStore twice;
    twice.Initialize(fixture.wstring());
    Check(twice.GetAllTimeTotal().rxBytes == expected + 1 && twice.GetRangeTotal(Day()).rxBytes == expected + 1,
        "Missing/stale checkpoint recovery was not restart-idempotent");
    std::cout << "PASS: missing/stale checkpoint " << kind << " reconciles durable totals without replay or cached lost bytes\n";
}
}
int main(int argc, char** argv)
{
    try
    {
        if (argc == 3 && (std::string(argv[1]) == "--inspect-store" || std::string(argv[1]) == "--rebuild-state"))
        {
            ::GetLocalTime(&fakeNow);
            CHistoryTrafficStore store;
            store.Initialize(std::filesystem::u8path(argv[2]).wstring());
            const auto all = store.GetAllTimeTotal();
            auto range = Day(); range.start.wMonth = range.start.wDay = 1;
            const auto rows = store.GetRangeAppTotals(range);
            CHistoryTrafficStore::TrafficAmount verified{};
            for (const auto& row : rows) { verified.rxBytes += row.rxTotalBytes; verified.txBytes += row.txTotalBytes; }
            std::cout << "ready=" << store.IsReady() << " all_healthy=" << store.IsAllTimeHealthy() << " range_healthy=" << store.IsRangeHealthy(range)
                << " rows=" << rows.size() << " rx=" << all.rxBytes << " tx=" << all.txBytes
                << " year_rx=" << verified.rxBytes << " year_tx=" << verified.txBytes << '\n';
            if (!store.IsReady() || !store.IsAllTimeHealthy() || !store.IsRangeHealthy(range)) return 2;
            if (std::string(argv[1]) == "--rebuild-state")
            {
                store.SetPreferredLanguage(CHistoryTrafficStore::DisplayLanguage::Chinese);
                store.SetPreferredRange({ Day().start, fakeNow });
                Check(store.SaveState(), "Cannot persist rebuilt state preferences");
            }
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--reset-fixture")
        {
            const auto fixture = std::filesystem::u8path(argv[2]);
            fakeNow.wDay = 17; fakeNow.wHour = 3; fakeNow.wMinute = 0;
            const auto old = fixture / L"app_traffic_history/2026/10/2026-10-16.tsv";
            const auto before = Contents(old);
            CHistoryTrafficStore reset;
            reset.Initialize(fixture.wstring());
            const auto amount = reset.GetRangeTotal(Day());
            Check(!amount.rxBytes && !amount.txBytes && reset.IsReady() && reset.GetAllTimeTotal().rxBytes == 2963210484269ULL &&
                reset.GetAllTimeTotal().txBytes == 2381640650024ULL, "Reset fixture replayed old today traffic or damaged all-time totals");
            Check(reset.Update({ App(1, 2) }) && reset.Checkpoint(true), "Fresh traffic failed after day reset");
            CHistoryTrafficStore reopened;
            reopened.Initialize(fixture.wstring());
            Check(reopened.GetRangeTotal(Day()).rxBytes == 1 && reopened.GetRangeTotal(Day()).txBytes == 2 &&
                reopened.GetAllTimeTotal().rxBytes == 2963210484270ULL && Contents(old) == before,
                "Fresh day restart restored removed traffic or modified the previous raw day");
            std::cout << "PASS: reset fixture loads as zero today, preserves old cumulative totals and exactly restarts fresh traffic\n";
            return 0;
        }
        const auto root = std::filesystem::path(L"build") / (L"history-recovery-" + std::to_wstring(GetTickCount64()));
        DateParsing();
        NumericFields();
        CrossMidnightRanges(root / L"cross-midnight");
        StateFailureAtMidnight(root / L"committed-state", false);
        StateFailureAtMidnight(root / L"legacy-state", true);
        IpRecovery(root / L"ip-recovery");
        IpQueueLimit(root / L"ip-limit");
        StreamingDailyExport(root / L"streaming-export");
        IdentityAndLegacy(root / L"identity");
        DamagedDictionaryAndRaw(root / L"dictionary-and-raw");
        ArchiveFallback(root / L"archive-fallback");
        MixedSourceMetadata(root / L"mixed-source");
        GapOnlyMetadata(root / L"gap-only");
        IoFailure(root / L"checkpoint", false);
        IoFailure(root / L"state", true);
        MinuteRetry(root / L"minute", false);
        MinuteRetry(root / L"metadata", true);
        DamagedCheckpointMetadata(root / L"damaged-metadata");
        InterruptedAppend(root / L"append", 0);
        InterruptedAppend(root / L"append-conflict", 1);
        InterruptedAppend(root / L"append-corrupt", 2);
        SameMinuteTransactions(root / L"same-minute");
        CommitMarkerFailure(root / L"commit-marker");
        DurableReplacement(root / L"durable-replacement");
        ZeroedRestartFiles(root / L"zeroed-restart");
        TransactionChecksum(root / L"checkpoint-checksum", false);
        TransactionChecksum(root / L"marker-checksum", true);
        StateIntegrity(root / L"state-number", 0);
        StateIntegrity(root / L"state-truncated", 1);
        StateIntegrity(root / L"state-legacy", 2);
        QuarantineFailure(root / L"quarantine-failure");
        MissingOrStaleCheckpoint(root / L"missing-checkpoint", 0);
        MissingOrStaleCheckpoint(root / L"older-committed-checkpoint", 1);
        MissingOrStaleCheckpoint(root / L"older-pending-checkpoint", 2);
        MissingOrStaleCheckpoint(root / L"committed-instead-of-pending", 3);
        return 0;
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
