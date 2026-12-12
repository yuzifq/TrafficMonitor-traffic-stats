#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include "../ProcessTrafficPlugin/NetworkTrafficStore.h"
#include "../ProcessTrafficPlugin/PluginInterface.h"
#include "../ProcessTrafficPlugin/Utils.h"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <chrono>

namespace
{
using Collector = CNetworkTrafficCollector;
using Store = CNetworkTrafficStore;
using U64 = std::uint64_t;

void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

U64 Time(WORD year, WORD month, WORD day, WORD hour = 12, WORD minute = 0)
{
    SYSTEMTIME time{};
    time.wYear = year; time.wMonth = month; time.wDay = day; time.wHour = hour; time.wMinute = minute;
    FILETIME file{};
    Check(SystemTimeToFileTime(&time, &file) != FALSE, "Invalid test time");
    return (static_cast<U64>(file.dwHighDateTime) << 32 | file.dwLowDateTime) / 10000;
}

Collector::Adapter Adapter(const wchar_t* id, U64 rx, U64 tx, bool connected = true, bool hardware = true)
{
    return { id, id, 1, rx, tx, connected, hardware };
}

std::string Read(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

void Write(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    Check(output.good(), "Could not write fixture");
}

std::filesystem::path DailyFile(const std::filesystem::path& fixture)
{
    for (const auto& entry : std::filesystem::recursive_directory_iterator(fixture / L"network_traffic_history"))
        if (entry.path().extension() == L".tsv" && entry.path().stem().wstring().size() == 10) return entry.path();
    throw std::runtime_error("No daily network file");
}

void CheckTransientLocks(const std::filesystem::path& fixture)
{
    const auto base = Time(2026, 10, 16);
    Store seed;
    Check(seed.Initialize(fixture.wstring()) && seed.Add({base, base + 1000, 100, 10, L"A", false}) && seed.Flush(),
        "Cannot seed network pending transaction");
    const auto pending = fixture / L"network_traffic_history/pending.tsv";
    auto lock = CreateFileW(pending.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "Cannot lock pending file");
    Store store;
    Check(!store.Initialize(fixture.wstring()), "Locked pending treated as empty");
    store.Add({base + 60000, base + 61000, 50, 5, L"A", false});
    store.Add({base + 120000, base + 121000, 25, 2, L"A", false});
    Check(!store.Flush(true) && !store.Healthy(), "Locked checkpoint reported healthy");
    CloseHandle(lock);
    Check(store.Flush(true) && store.Flush(true) && store.Healthy() && store.GetAllTimeTotal().rxBytes == 175,
        "Live intervals lost or replayed after unlocking pending");
    Store reopened;
    Check(reopened.Initialize(fixture.wstring()) && reopened.GetAllTimeTotal().rxBytes == 175, "Network recovery did not persist");
    lock = CreateFileW(DailyFile(fixture).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "Cannot lock day");
    Check(!reopened.GetRangeUtc(base, base + 1000).healthy, "Locked history reported healthy");
    CloseHandle(lock);
    const auto retry = reopened.GetRangeUtc(base, base + 1000);
    Check(retry.healthy && retry.amount.rxBytes == 100 && retry.amount.txBytes == 10, "Failed network query was cached");
    std::cout << "PASS: locked pending and day files, concurrent new intervals, retry and restart\n";
}

void CheckCollector()
{
    Collector collector;
    const auto base = Time(2024, 1, 1);
    auto a = Adapter(L"A", 1ULL << 40, 1ULL << 41);
    auto virtual_adapter = Adapter(L"Virtual", 1ULL << 50, 1ULL << 50, true, false);
    Check(!collector.Observe({ a, virtual_adapter }, 1000, base), "First sample counted boot traffic");
    Check(collector.GetSnapshot().activeName == L"A", "Automatic selection preferred a tunnel over hardware");
    a.rxBytes += 8192; a.txBytes += 1024;
    const auto sample = collector.Observe({ a, virtual_adapter }, 3000, base + 2000);
    Check(sample && sample->rxBytes == 8192 && sample->txBytes == 1024 && collector.GetSnapshot().rxPerSec == 4096,
        "64-bit delta or elapsed-time rate is wrong");
    for (int i = 0; i < 100; ++i) collector.GetSnapshot();
    a.rxBytes += 123; a.txBytes += 456;
    Check(!collector.Observe({ a }, 3000, base + 2000), "Duplicate timestamp produced a second sample");
    const auto next = collector.Observe({ a }, 4000, base + 3000);
    Check(next && next->rxBytes == 123 && next->txBytes == 456, "Display reads consumed traffic");
    auto b = Adapter(L"B", 1ULL << 55, 1ULL << 55);
    a.rxBytes += 10;
    Check(collector.Observe({ a, b }, 5000, base + 4000)->adapterId == L"A", "Automatic selection flapped");
    a.rxBytes = 4;
    Check(!collector.Observe({ a }, 6000, base + 5000), "Counter reset underflowed");
    a.rxBytes += 10;
    Check(collector.Observe({ a }, 7000, base + 6000)->rxBytes == 10, "Reset baseline did not recover");
    collector.SelectAdapter(L"B");
    Check(!collector.Observe({ a, b }, 8000, base + 7000), "Adapter change counted another adapter's counters");
    b.instance = 2;
    b.rxBytes += 10;
    Check(!collector.Observe({ b }, 9000, base + 8000), "Reused interface instance did not reset baseline");
    b.connected = false;
    Check(!collector.Observe({ b }, 10000, base + 9000), "Disconnected adapter produced traffic");
    b.connected = true;
    Check(!collector.Observe({ b }, 11000, base + 10000), "Reconnect did not establish a baseline");
    Check(!collector.Observe({}, 12000, base + 11000), "Missing adapter produced traffic");
    Check(!collector.Observe({ b }, 13000, base + 12000), "Missing sample gap was bridged");
    b.rxBytes += 42;
    Check(!collector.Observe({ b }, 14000, base + 3600000), "Wall-clock jump produced a false interval");
    b.rxBytes += 8;
    const auto after_jump = collector.Observe({ b }, 15000, base + 3601000);
    Check(after_jump && after_jump->rxBytes == 8, "Clock jump did not recover");
    b.rxBytes += 12345;
    const auto coarse = collector.Observe({ b }, 35000, base + 3621000);
    Check(coarse && coarse->coarse && coarse->rxBytes == 12345, "Long interval was lost or presented as minute precision");
    Check(!collector.Observe({ b }, 36000, base), "Backward clock jump was accepted");
    std::cout << "PASS: independent 64-bit sampling, stable adapter selection, rates, resets, reconnect, missing reads, clock jumps, coarse intervals\n";
}

void CheckRecentAdapterSelection()
{
    Collector collector;
    const auto base = Time(2024, 1, 1);
    auto a = Adapter(L"A", 100ULL << 30, 100ULL << 30);
    auto b = Adapter(L"B", 10ULL << 20, 10ULL << 20);
    auto tunnel = Adapter(L"Tunnel", 1ULL << 60, 1ULL << 60, true, false);
    collector.Observe({ a, b, tunnel }, 1000, base);
    Check(collector.GetSnapshot().activeName == L"A", "Initial eligible choice is not deterministic");
    for (U64 i = 1; i <= 40; ++i)
    {
        b.rxBytes += 100; b.txBytes += 50;
        tunnel.rxBytes += 1000000;
        const auto sample = collector.Observe({ a, b, tunnel }, 1000 + i * 1000, base + i * 1000);
        Check(collector.GetSnapshot().activeName == (i < 31 ? L"A" : L"B"),
            "Idle high boot total defeated recent activity or the 30-second hysteresis");
        if (i == 31) Check(!sample, "Automatic switch bridged counters from different adapters");
        if (i > 31) Check(sample && sample->rxBytes == 100 && sample->txBytes == 50,
            "Automatic switch backfilled boot counters or lost its new baseline");
    }
    // An active selected adapter stays stable even when another is much busier.
    a.rxBytes += 1ULL << 40; b.rxBytes += 1;
    collector.Observe({ a, b }, 42000, base + 41000);
    Check(collector.GetSnapshot().activeName == L"B", "Concurrent traffic caused selection flapping");
    for (U64 i = 1; i <= 31; ++i)
        collector.Observe({ a, b }, 42000 + i * 1000, base + 41000 + i * 1000);
    Check(collector.GetSnapshot().activeName == L"B", "All-idle adapters changed selection");
    a.instance = 2; a.rxBytes = 1ULL << 62;
    collector.Observe({ a, b }, 74000, base + 73000);
    Check(collector.GetSnapshot().activeName == L"B", "New interface instance was treated as new traffic");
    a.rxBytes = 1;
    collector.Observe({ a, b }, 75000, base + 74000);
    Check(collector.GetSnapshot().activeName == L"B", "Counter rollback was treated as activity");
    a.rxBytes += 500;
    collector.Observe({ a, b }, 81000, base + 80000);
    Check(collector.GetSnapshot().activeName == L"B", "Stale observation promoted an unmeasured adapter");
    a.rxBytes += 1;
    collector.Observe({ a, b }, 82000, base + 81000);
    Check(collector.GetSnapshot().activeName == L"A", "Fresh activity after reset/stale baselines did not recover");
    b.rxBytes += 1ULL << 40;
    collector.Observe({ a, b }, 83000, base + 82000);
    Check(collector.GetSnapshot().activeName == L"A", "Automatic selection switched back without hysteresis");
    std::cout << "PASS: recent adapter deltas, physical priority, idle hysteresis, active stability, reset/instance/stale guards\n";
}

void CheckReinitialize(const std::filesystem::path& fixture)
{
    const auto base = Time(2024, 5, 1);
    for (const bool checkpointFailure : { false, true })
    {
        const auto root = fixture / (checkpointFailure ? L"checkpoint" : L"append");
        const auto oldRoot = root / L"old", newRoot = root / L"new";
        Store oldStore, target;
        Check(oldStore.Initialize(oldRoot.wstring()) && target.Initialize(newRoot.wstring()), "Cannot initialize root-switch fixtures");
        Check(oldStore.SetPreferredAdapter(L"A") && target.SetPreferredAdapter(L"B"), "Cannot seed root preferences");
        Check(oldStore.Add({ base, base + 1000, 100, 10, L"A", false }) && oldStore.Flush(true) &&
            target.Add({ base, base + 1000, 900, 90, L"B", false }) && target.Flush(true), "Cannot seed root-switch histories");
        const auto oldDay = DailyFile(oldRoot), newDay = DailyFile(newRoot);
        const auto oldBytes = Read(oldDay), newBytes = Read(newDay);
        Check(oldStore.Add({ base + 1000, base + 2000, 200, 20, L"A", false }), "Cannot seed unsaved old-root bytes");
        const auto lockPath = checkpointFailure ? oldRoot / L"network_traffic_history/pending.tsv.tmp" : oldDay;
        const auto locked = CreateFileW(lockPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            checkpointFailure ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "Cannot lock root-switch fixture");
        try
        {
            Check(!oldStore.Initialize(newRoot.wstring()) && !oldStore.Healthy() &&
                oldStore.GetPreferredAdapter() == L"A" && oldStore.GetAllTimeTotal().rxBytes == 300 &&
                Read(oldDay) == oldBytes && Read(newDay) == newBytes,
                "Failed reinitialization cleared old RAM, changed roots or touched target history");
        }
        catch (...) { CloseHandle(locked); throw; }
        CloseHandle(locked);
        Check(oldStore.Initialize(newRoot.wstring()) && oldStore.GetAllTimeTotal().rxBytes == 900 &&
            oldStore.GetPreferredAdapter() == L"B", "Reinitialization did not resume after old-root recovery");
        Store recovered;
        Check(recovered.Initialize(oldRoot.wstring()) && recovered.GetAllTimeTotal().rxBytes == 300 &&
            recovered.GetAllTimeTotal().txBytes == 30 && recovered.Flush(true),
            "Retried reinitialization lost or duplicated old-root bytes");
        Check(!oldStore.Initialize(L"") && oldStore.GetAllTimeTotal().rxBytes == 900,
            "Empty initialization changed an established root");
    }
    std::cout << "PASS: failed checkpoint/append blocks root replacement; original RAM, files and preferences survive exact retry\n";
}

void CheckStore(const std::filesystem::path& fixture)
{
    const auto base = Time(2024, 2, 29);
    Store store;
    store.Initialize(fixture.wstring());
    Check(store.SetPreferredAdapter(L"A"), "Cannot save adapter preference");
    Check(store.Add({ base, base + 1000, 100, 10, L"A", false }), "Cannot add first sample");
    Check(store.Add({ base + 1000, base + 59000, 200, 20, L"A", false }), "Cannot merge a minute");
    Check(store.Add({ base + 59000, base + 61000, 50, 5, L"A", false }), "Cannot keep boundary interval");
    Check(store.Add({ base + 61000, base + 62000, 30, 3, L"A", false }), "Cannot add next minute");
    const auto minute = store.GetRangeUtc(base + 60000, base + 120000);
    Check(minute.amount.rxBytes == 30 && minute.boundary.rxBytes == 50 && minute.coveredMs == 2000 &&
        minute.requestedMs == 60000 && minute.available, "Minute boundary bytes were guessed or gaps hidden");
    const auto full = store.GetRangeUtc(base, base + 120000);
    Check(full.amount.rxBytes == 380 && full.amount.txBytes == 38 && full.coveredMs == 62000,
        "Interval totals or coverage changed");
    Check(!store.GetRangeUtc(base - 60000, base).available, "Missing history was reported as measured zero");
    Check(store.Flush(), "Cannot checkpoint current record");
    const auto pending_path = fixture / L"network_traffic_history" / L"pending.tsv";
    const auto checkpoint = Read(pending_path);
    Check(store.Flush(true), "Cannot commit records");
    const auto day = DailyFile(fixture);
    auto summary = day; summary += L".sum";
    {
        // The next range query or restart should be able to reuse this summary immediately.
        std::array<U64, 3> header{};
        std::ifstream saved(summary, std::ios::binary);
        Check(saved.read(reinterpret_cast<char*>(header.data()), sizeof(header)) &&
            header[1] == std::filesystem::file_size(day) &&
            header[2] == static_cast<U64>(std::filesystem::last_write_time(day).time_since_epoch().count()),
            "Post-append summary did not describe the closed day file");
    }
    Write(pending_path, checkpoint);
    Store recovered;
    recovered.Initialize(fixture.wstring());
    Check(recovered.GetAllTimeTotal().rxBytes == 380 && recovered.GetPreferredAdapter() == L"A",
        "Restart replay duplicated a committed record or lost preference");
    Check(recovered.Flush(true) && recovered.GetAllTimeTotal().rxBytes == 380, "Repeated flush duplicated history");
    Write(summary, "damaged summary");
    Store fallback;
    fallback.Initialize(fixture.wstring());
    Check(fallback.GetAllTimeTotal().rxBytes == 380, "Corrupt summary did not fall back to raw records");
    {
        std::ofstream append(day, std::ios::binary | std::ios::app);
        append << "incomplete row";
    }
    Store partial;
    partial.Initialize(fixture.wstring());
    Check(!partial.GetRangeUtc(base, base + 120000).healthy, "Incomplete tail was hidden");
    Check(partial.Add({ base + 120000, base + 121000, 20, 2, L"A", false }) && partial.Flush(true),
        "Could not recover a truncated append tail");
    Check(partial.GetAllTimeTotal().rxBytes == 400 && partial.GetRangeUtc(base, base + 180000).healthy,
        "Tail recovery removed valid history");
    HANDLE locked = CreateFileW(day.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "Cannot lock test history");
    partial.Add({ base + 180000, base + 181000, 40, 4, L"A", false });
    Check(!partial.Flush(true), "Locked append unexpectedly succeeded");
    Check(partial.GetAllTimeTotal().rxBytes == 440, "Failed write lost or duplicated in-memory bytes");
    CloseHandle(locked);
    Check(partial.Flush(true) && partial.Flush(true) && partial.GetAllTimeTotal().rxBytes == 440,
        "Write retry duplicated or dropped bytes");
    Check(partial.Add({ base + 181000, base + 182000, 0, 0, L"B", false }), "Cannot record an idle interval");
    Check(partial.GetRangeUtc(base + 181000, base + 182000).available, "Measured idle traffic was treated as missing");
    const auto local_range = [&] {
        FILETIME file{};
        ULARGE_INTEGER value{}; value.QuadPart = base * 10000;
        file.dwLowDateTime = value.LowPart; file.dwHighDateTime = value.HighPart;
        SYSTEMTIME utc{}, local{};
        FileTimeToSystemTime(&file, &utc);
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
        Store::Range range{ local, local }; range.end.wMinute += 4; return range;
    }();
    std::wstring error;
    Check(partial.ExportRange(local_range, (fixture / L"network-export.tsv").wstring(), error), "Network export failed");
    const auto exported = Read(fixture / L"network-export.tsv");
    Check(exported.find("StartUtc\tEndUtc") == 0 && exported.find("\tA\tsampled\tinside") != std::string::npos,
        "Export lost actual time intervals or adapter identity");
    Check(!partial.ExportRange(local_range, day.wstring(), error), "Export overwrote managed network history");
    Check(partial.IsManagedPath((fixture / L"app_traffic_history" / L"apps.tsv").wstring()), "Process history is not protected");
    Store relocated;
    relocated.Initialize((fixture / L"history").wstring());
    Check(relocated.IsManagedPath((fixture / L"history_traffic.dat").wstring()) &&
        relocated.IsManagedPath((fixture / L"history_traffic.dat.bak").wstring()) &&
        relocated.IsManagedPath((fixture / L"app_traffic_state.tsv").wstring()) &&
        relocated.IsManagedPath((fixture / L"history/app_traffic_state.tsv.tmp").wstring()) &&
        !relocated.IsManagedPath((fixture / L"export.tsv").wstring()),
        "Relocated storage lost managed/official export protection or blocked ordinary exports");
    const auto corrupt_fixture = fixture / L"corrupt-checkpoint";
    Store corrupt;
    corrupt.Initialize(corrupt_fixture.wstring());
    const auto corrupt_path = corrupt_fixture / L"network_traffic_history" / L"pending.tsv";
    Write(corrupt_path, "damaged checkpoint\n");
    Store damaged;
    damaged.Initialize(corrupt_fixture.wstring());
    damaged.Add({ base, base + 1000, 10, 1, L"A", false });
    bool preserved = false;
    for (const auto& file : std::filesystem::directory_iterator(corrupt_path.parent_path() / L"recovery"))
        preserved |= Read(file.path()) == "damaged checkpoint\n";
    Check(preserved && damaged.Flush(true) && damaged.Healthy() && damaged.GetAllTimeTotal().rxBytes == 10,
        "Damaged network checkpoint blocked new collection or its evidence was lost");
    Store retried;
    retried.Initialize(corrupt_fixture.wstring());
    Check(retried.GetAllTimeTotal().rxBytes == 10, "Recovered network checkpoint replayed new bytes");
    const auto partial_fixture = fixture / L"partial-checkpoint";
    Store partial_checkpoint;
    partial_checkpoint.Initialize(partial_fixture.wstring());
    Check(partial_checkpoint.Add({ base, base + 1000, 13, 17, L"A", false }) && partial_checkpoint.Flush(), "Cannot seed partial network checkpoint");
    const auto partial_path = partial_fixture / L"network_traffic_history/pending.tsv";
    const auto partial_text = Read(partial_path) + "incomplete record";
    Write(partial_path, partial_text);
    Store prefix;
    Check(prefix.Initialize(partial_fixture.wstring()) && prefix.GetAllTimeTotal().rxBytes == 13 &&
        prefix.Add({ base + 1000, base + 2000, 3, 5, L"A", false }) && prefix.Flush(true),
        "Validated network prefix was lost or collection could not resume");
    Store prefix_twice;
    prefix_twice.Initialize(partial_fixture.wstring());
    Check(prefix_twice.GetAllTimeTotal().rxBytes == 16 && prefix_twice.GetAllTimeTotal().txBytes == 22,
        "Recovered partial network checkpoint was repeated on second restart");
    bool prefix_preserved = false;
    for (const auto& file : std::filesystem::directory_iterator(partial_path.parent_path() / L"recovery"))
        prefix_preserved |= Read(file.path()) == partial_text;
    Check(prefix_preserved, "Partial network checkpoint evidence was changed");
    std::cout << "PASS: minute boundaries, missing/idle coverage, restart replay, summary fallback, partial-tail repair, locked writes/retry, preference, streaming export\n";
}

void CheckMidnight(const std::filesystem::path& fixture)
{
    const auto base = Time(2024, 12, 31, 15, 59);
    Store store;
    store.Initialize(fixture.wstring());
    Check(store.Add({ base, base + 59000, 100, 10, L"A", false }), "Midnight add failed");
    Check(store.Add({ base + 59000, base + 61000, 200, 20, L"A", false }), "Cross-day sample failed");
    Check(store.Add({ base + 61000, base + 62000, 300, 30, L"A", false }) && store.Flush(true), "Next-day sample failed");
    Store reopened;
    reopened.Initialize(fixture.wstring());
    Check(reopened.GetRangeUtc(base, base + 120000).amount.rxBytes == 600,
        "Year/day rollover dropped a cross-day interval");
    std::cout << "PASS: leap-day storage and year/day rollover\n";
}

void CheckInterruptedCreation(const std::filesystem::path& fixture)
{
    const auto base = Time(2024, 5, 1);
    const auto header_fixture = fixture / L"header";
    Store initial;
    initial.Initialize(header_fixture.wstring());
    initial.Add({ base, base + 1000, 10, 1, L"A", false });
    Check(initial.Flush(true), "Cannot create header fixture");
    const auto path = DailyFile(header_fixture);
    for (const auto& prefix : { std::string{}, std::string("netw"), std::string("network\t1") })
    {
        Write(path, prefix);
        Store resumed;
        resumed.Initialize(header_fixture.wstring());
        resumed.Add({ base + 60000, base + 61000, 30, 3, L"A", false });
        Check(resumed.Flush(true) && resumed.GetAllTimeTotal().rxBytes == 30 &&
            Read(path).find("network\t1\n") == 0, "Interrupted first-file header could not be repaired");
    }
    const auto committed_fixture = fixture / L"committed";
    Store committed;
    committed.Initialize(committed_fixture.wstring());
    committed.Add({ base, base + 1000, 10, 1, L"A", false });
    Check(committed.Flush(true), "Cannot create committed fixture");
    const auto committed_path = DailyFile(committed_fixture);
    const auto committed_data = Read(committed_path);
    const auto other_fixture = fixture / L"other";
    Store other;
    other.Initialize(other_fixture.wstring());
    other.Add({ base + 60000, base + 61000, 40, 4, L"A", false });
    Check(other.Flush(), "Cannot create conflicting checkpoint");
    const auto checkpoint = Read(other_fixture / L"network_traffic_history" / L"pending.tsv");
    const auto checkpoint_path = committed_fixture / L"network_traffic_history" / L"pending.tsv";
    Write(checkpoint_path, checkpoint);
    Store collision;
    collision.Initialize(committed_fixture.wstring());
    Check(!collision.Healthy() && !collision.Flush(true) && Read(committed_path) == committed_data && Read(checkpoint_path) == checkpoint,
        "Conflicting commit ID was silently discarded or counted");
    std::cout << "PASS: interrupted file creation, durable replay checks, conflicting commit IDs preserve original data\n";
}

void LiveCheck()
{
    Collector collector;
    collector.Sample();
    auto first = collector.GetSnapshot();
    Check(!first.activeName.empty(), "No active adapter for live check");
    const auto chosen = [&] {
        for (const auto& adapter : first.adapters) if (adapter.name == first.activeName) return adapter;
        throw std::runtime_error("Missing live adapter");
    }();
    collector.SelectAdapter(chosen.id);
    NET_LUID luid{};
    luid.Value = chosen.instance;
    NET_IFINDEX index{};
    Check(ConvertInterfaceLuidToIndex(&luid, &index) == NO_ERROR, "Cannot find legacy interface index");
    const auto legacy = [&] {
        MIB_IFROW row{};
        row.dwIndex = index;
        Check(GetIfEntry(&row) == NO_ERROR, "Cannot read legacy adapter counters");
        return row;
    };
    const auto legacy_start_before = legacy();
    collector.Sample();
    const auto legacy_start_after = legacy();
    const auto baseline = collector.GetSnapshot();
    const auto before = [&] {
        for (const auto& adapter : baseline.adapters) if (adapter.id == chosen.id) return adapter;
        throw std::runtime_error("Missing baseline");
    }();
    U64 rx{}, tx{};
    MIB_IFROW legacy_end_before{}, legacy_end_after{};
    for (int i = 0; i < 40; ++i)
    {
        Sleep(250);
        if (i == 39) legacy_end_before = legacy();
        const auto interval = collector.Sample();
        if (i == 39) legacy_end_after = legacy();
        Check(interval.has_value(), "Live sampling lost its baseline");
        rx += interval->rxBytes; tx += interval->txBytes;
    }
    const auto last = collector.GetSnapshot();
    for (const auto& adapter : last.adapters)
    {
        if (adapter.id != chosen.id) continue;
        Check(rx == adapter.rxBytes - before.rxBytes && tx == adapter.txBytes - before.txBytes,
            "Live totals diverged from Windows counters");
        const auto rx_low = static_cast<DWORD>(legacy_end_before.dwInOctets - legacy_start_after.dwInOctets);
        const auto rx_high = static_cast<DWORD>(legacy_end_after.dwInOctets - legacy_start_before.dwInOctets);
        const auto tx_low = static_cast<DWORD>(legacy_end_before.dwOutOctets - legacy_start_after.dwOutOctets);
        const auto tx_high = static_cast<DWORD>(legacy_end_after.dwOutOctets - legacy_start_before.dwOutOctets);
        Check(rx >= rx_low && rx <= rx_high && tx >= tx_low && tx <= tx_high,
            "64-bit collection disagrees with the legacy counters used by the host");
        std::wcout << L"PASS: live adapter=" << chosen.name << L" rx=" << rx << L" tx=" << tx << L" bytes; 40 samples equal Windows counter deltas\n";
        std::wcout << L"PASS: legacy counter brackets rx=" << rx_low << L".." << rx_high << L" tx=" << tx_low << L".." << tx_high << L" bytes\n";
    }
}

void CheckDll(const wchar_t* dll_path, bool collect = true)
{
    const auto fixture = std::filesystem::absolute(std::filesystem::path(L"build") /
        (L"dll-checks-" + std::to_wstring(GetTickCount64())));
    std::filesystem::create_directories(fixture);
    const auto official = fixture / L"history_traffic.dat";
    Write(official, "host history sentinel\n");
    const auto storage = std::filesystem::path(Utils::GetHistoryDirectory());
    const auto host_directory = storage.parent_path();
    const auto root_state = Read(host_directory / L"app_traffic_state.tsv");
    class Host final : public ITrafficMonitor
    {
    public:
        unsigned reads{};
        WORD language{ 0x0804 };
        std::wstring directory;
        int GetAPIVersion() override { return 0; }
        const wchar_t* GetVersion() override { return L"1.86"; }
        double GetMonitorValue(MonitorItem) override { ++reads; return 1e30; }
        const wchar_t* GetMonitorValueString(MonitorItem, int) override { ++reads; return L"invalid host value"; }
        void ShowNotifyMessage(const wchar_t*) override {}
        WORD GetLanguageId() const override { return language; }
        const wchar_t* GetPluginConfigDir() const override { return directory.c_str(); }
        int GetDPI(DPIType) const override { return 96; }
        COLORREF GetThemeColor() const override { return 0; }
        const wchar_t* GetStringRes(const wchar_t*, const wchar_t*) override { return L""; }
    } host;
    host.directory = fixture.wstring();
    HMODULE library = LoadLibraryW(std::filesystem::absolute(dll_path).c_str());
    if (!library) throw std::runtime_error("Release DLL failed to load; Win32 error " + std::to_string(GetLastError()));
    using Entry = ITMPlugin* (*)();
    const auto entry = reinterpret_cast<Entry>(GetProcAddress(library, "TMPluginGetInstance"));
    Check(entry != nullptr, "Plugin entry export is missing");
    auto* plugin = entry();
    Check(plugin && plugin->GetAPIVersion() == 7, "Plugin API changed");
    // Hosts may ask for names/language before supplying their config directory.
    Check(plugin->GetInfo(ITMPlugin::TMI_NAME) != nullptr, "Early plugin metadata failed");
    plugin->OnInitialize(&host);
    Check(std::wstring(plugin->GetInfo(ITMPlugin::TMI_NAME)) == L"\u8fdb\u7a0b\u6d41\u91cf\u7edf\u8ba1",
        "Fresh plugin did not inherit the Chinese host language");
    host.language = 0x0409;
    plugin->OnInitialize(&host);
    Check(std::wstring(plugin->GetInfo(ITMPlugin::TMI_NAME)) == L"Process Traffic Stats",
        "Fresh plugin did not inherit the English host language");
    plugin->OnExtenedInfo(ITMPlugin::EI_CONFIG_DIR, host.directory.c_str());
    Check(std::filesystem::exists(storage / L"app_traffic_state.tsv") &&
        std::filesystem::exists(storage / L"network_traffic_history") &&
        !std::filesystem::exists(fixture / L"app_traffic_state.tsv") &&
        !std::filesystem::exists(fixture / L"network_traffic_history") &&
        Read(host_directory / L"app_traffic_state.tsv") == root_state,
        "Early metadata or late config selected storage outside host/history");
    Check(std::wstring(plugin->GetInfo(ITMPlugin::TMI_VERSION)) == L"2.0.1", "Plugin version is not 2.0.1");
    Check(plugin->GetItem(0) && plugin->GetItem(9) && !plugin->GetItem(10), "Process ranking items changed");
    if (!collect)
    {
        std::cout << "PASS: actual Release DLL load, API 7, version, ranking, early metadata and late config use host/history without starting collectors\n";
        return;
    }
    plugin->DataRequired(); // Start once, then suspend all host/UI callbacks.
    Check(host.reads == 0 && Read(official) == "host history sentinel\n", "Plugin reused official statistics");
    const auto checkpointPath = storage / L"network_traffic_history" / L"pending.tsv";
    const auto waitCheckpoint = [&](const std::string& previous) {
        const auto deadline = GetTickCount64() + 6000;
        std::string text;
        do
        {
            Sleep(50);
            text = Read(checkpointPath);
            if (text.find("network\t1\n") == 0 && text.size() > 10 && text != previous) return text;
        } while (GetTickCount64() < deadline);
        throw std::runtime_error("Release DLL stopped adapter sampling/checkpointing without host callbacks");
    };
    const auto first = waitCheckpoint({});
    const auto second = waitCheckpoint(first);
    Check(FreeLibrary(library) != FALSE, "Cannot release host DLL handle");
    waitCheckpoint(second); // The existing module pin must still protect the worker.
    std::cout << "PASS: actual Release DLL independently samples/checkpoints with one host callback and survives host handle release\n";
}
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc == 2 && std::wstring(argv[1]) == L"--live") { LiveCheck(); return 0; }
        if (argc == 3 && std::wstring(argv[1]) == L"--dll") { CheckDll(argv[2]); return 0; }
        if (argc == 3 && std::wstring(argv[1]) == L"--dll-load") { CheckDll(argv[2], false); return 0; }
        const auto fixture = std::filesystem::absolute(std::filesystem::path(L"build") /
            (L"network-checks-" + std::to_wstring(GetTickCount64())) / L"\u4e2d\u6587");
        CheckCollector();
        CheckRecentAdapterSelection();
        CheckTransientLocks(fixture / L"locked");
        CheckReinitialize(fixture / L"reinitialize");
        CheckStore(fixture);
        CheckMidnight(fixture / L"rollover");
        CheckInterruptedCreation(fixture / L"interrupted");
        return 0;
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
