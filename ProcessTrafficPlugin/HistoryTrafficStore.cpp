#include "HistoryTrafficStore.h"
#include "Utils.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <type_traits>
#include <vector>

namespace
{
std::wstring DisplayAppName(const std::wstring& key, const std::wstring& path = {})
{
    if (key.rfind(L"v2:path:", 0) == 0)
    {
        const auto& value = path.empty() ? key : path;
        const auto slash = value.find_last_of(L"\\/");
        return value.substr(slash == std::wstring::npos ? 8 : slash + 1);
    }
    if (key.rfind(L"v2:unknown:", 0) == 0)
    {
        const auto end = key.find(L':', 11);
        return L"PID" + key.substr(11, end == std::wstring::npos ? end : end - 11);
    }
    return key;
}

std::uint64_t MetadataChecksum(std::wstring_view text)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (const auto ch : text) { hash ^= static_cast<unsigned char>(ch); hash *= 1099511628211ULL; }
    return hash;
}
void FoldCheckpointLine(std::uint64_t& hash, const std::wstring& line)
{
    hash ^= MetadataChecksum(line);
    hash *= 1099511628211ULL;
}

enum class SummaryKind
{
    Day,
    Week,
    Month,
    Quarter,
};

struct SummaryData
{
    std::map<std::uint64_t, CHistoryTrafficStore::TrafficAmount> byId;
    CHistoryTrafficStore::TrafficAmount total{};
    std::uint64_t sourceCount{};
    std::uint64_t sourceGeneration{};
};

constexpr std::uint64_t kFileTimePerDay = 864000000000ULL;
constexpr int kCurrentAllTimeRecoveryFormat = 1;

ULONGLONG SystemTimeValue(const SYSTEMTIME& time);

CHistoryTrafficStore::TrafficAmount MakeAmount(std::uint64_t rx, std::uint64_t tx)
{
    CHistoryTrafficStore::TrafficAmount amount{};
    amount.rxBytes = rx;
    amount.txBytes = tx;
    return amount;
}

void AddAmount(CHistoryTrafficStore::TrafficAmount& target, const CHistoryTrafficStore::TrafficAmount& delta)
{
    target.rxBytes += delta.rxBytes;
    target.txBytes += delta.txBytes;
}

bool IsSameAmount(
    const CHistoryTrafficStore::TrafficAmount& left,
    const CHistoryTrafficStore::TrafficAmount& right)
{
    return left.rxBytes == right.rxBytes && left.txBytes == right.txBytes;
}

using Utils::TryParseUInt64;

constexpr std::uint64_t kInvalidAppId = (std::numeric_limits<std::uint64_t>::max)();
constexpr wchar_t kBase62Digits[] = L"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

std::wstring FormatStoredAppId(std::uint64_t value)
{
    wchar_t digits[11]; // 62^11 exceeds UINT64_MAX.
    auto first = std::end(digits);
    do
    {
        *--first = kBase62Digits[value % 62];
        value /= 62;
    }
    while (value != 0);
    return { first, std::end(digits) };
}

bool TryParseStoredAppId(std::wstring_view text, std::uint64_t& app_id)
{
    // Canonical Base62 has no leading zero. Validate while decoding instead
    // of allocating and encoding every field again on a historical scan.
    if (text.empty() || text.size() > 11 || (text.size() > 1 && text.front() == L'0')) return false;

    std::uint64_t parsed = 0;
    for (const auto ch : text)
    {
        unsigned digit;
        if (ch >= L'0' && ch <= L'9') digit = ch - L'0';
        else if (ch >= L'a' && ch <= L'z') digit = ch - L'a' + 10;
        else if (ch >= L'A' && ch <= L'Z') digit = ch - L'A' + 36;
        else return false;
        if (parsed > (UINT64_MAX - digit) / 62) return false;
        parsed = parsed * 62 + digit;
    }
    app_id = parsed;
    return true;
}

bool TryReadDailyHistoryLine(
    const std::wstring& date_key,
    const std::wstring& line,
    const std::unordered_map<std::uint64_t, std::wstring>& app_name_by_id,
    std::wstring& current_time_key,
    std::wstring& bucket_key,
    std::wstring& app_name,
    CHistoryTrafficStore::TrafficAmount& amount)
{
    const auto first_tab = line.find(L'\t');
    if (first_tab == std::wstring::npos)
    {
        return false;
    }

    const auto second_tab = line.find(L'\t', first_tab + 1);
    if (second_tab == std::wstring::npos)
    {
        return false;
    }

    const auto third_tab = line.find(L'\t', second_tab + 1);
    if (third_tab == std::wstring::npos)
    {
        return false;
    }

    std::uint64_t rx = 0;
    std::uint64_t tx = 0;
    const std::wstring_view rx_text(line.data() + second_tab + 1, third_tab - second_tab - 1);
    const std::wstring_view tx_text(line.data() + third_tab + 1, line.size() - third_tab - 1);
    if (!TryParseStoredAppId(rx_text, rx) || !TryParseStoredAppId(tx_text, tx))
    {
        return false;
    }

    const std::wstring_view stored_time_key(line.data(), first_tab);
    if (stored_time_key.size() == 5)
    {
        current_time_key.assign(stored_time_key);
    }
    else if (!stored_time_key.empty() || current_time_key.empty())
    {
        return false;
    }

    std::uint64_t app_id = 0;
    const std::wstring_view app_id_text(line.data() + first_tab + 1, second_tab - first_tab - 1);
    if (!TryParseStoredAppId(app_id_text, app_id))
    {
        return false;
    }
    const auto app_it = app_name_by_id.find(app_id);
    if (app_it == app_name_by_id.end())
    {
        return false;
    }

    bucket_key = date_key;
    bucket_key += L" ";
    bucket_key += current_time_key;
    app_name = app_it->second;
    amount = MakeAmount(rx, tx);
    return !bucket_key.empty() && !app_name.empty();
}

class TabReader
{
public:
    explicit TabReader(std::wstring_view text) : m_text(text) {}
    bool Read(std::wstring& value)
    {
        if (m_text.empty()) return false;
        const auto end = m_text.find(L'\t');
        value.assign(m_text.substr(0, end));
        m_text.remove_prefix(end == std::wstring_view::npos ? m_text.size() : end + 1);
        return true;
    }
private:
    std::wstring_view m_text;
};

bool ReadTabField(TabReader& stream, std::wstring& value) { return stream.Read(value); }

bool ReadStoredAmount(TabReader& stream, CHistoryTrafficStore::TrafficAmount& amount)
{
    std::wstring rx_text;
    std::wstring tx_text;
    if (!ReadTabField(stream, rx_text) || !ReadTabField(stream, tx_text))
    {
        return false;
    }

    return TryParseStoredAppId(rx_text, amount.rxBytes) &&
        TryParseStoredAppId(tx_text, amount.txBytes);
}

bool ReadDecimalAmount(TabReader& stream, CHistoryTrafficStore::TrafficAmount& amount)
{
    std::wstring rx_text;
    std::wstring tx_text;
    if (!ReadTabField(stream, rx_text) || !ReadTabField(stream, tx_text))
    {
        return false;
    }
    return TryParseUInt64(rx_text, amount.rxBytes) && TryParseUInt64(tx_text, amount.txBytes);
}

bool ReadUtf8Line(std::ifstream& input, std::wstring& line);
void WriteUtf8Line(std::ofstream& output, const std::wstring& line);

bool TryParseDateKey(const std::wstring& text, SYSTEMTIME& date);
std::filesystem::path DailyHistoryPath(const std::wstring& history_root, const SYSTEMTIME& date);

bool DailyHistoryEndsWithBlock(
    const std::wstring& history_directory,
    const std::wstring& bucket_key,
    const std::unordered_map<std::uint64_t, std::wstring>& app_name_by_id,
    const std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount>& expected)
{
    if (history_directory.empty() || bucket_key.size() != 16 || expected.empty())
    {
        return false;
    }
    const auto date_key = bucket_key.substr(0, 10);
    const auto time_key = bucket_key.substr(11, 5);
    SYSTEMTIME date{};
    if (!TryParseDateKey(date_key, date))
    {
        return false;
    }
    const auto path = DailyHistoryPath(history_directory, date);
    if (!std::filesystem::exists(path))
    {
        return false;
    }

    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount> last_matching_block;
    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount> current_block;
    std::wstring current_time;
    std::ifstream input(path, std::ios::binary);
    std::wstring line;
    while (ReadUtf8Line(input, line))
    {
        const auto first_tab = line.find(L'\t');
        const auto second_tab = first_tab == std::wstring::npos ? std::wstring::npos : line.find(L'\t', first_tab + 1);
        const auto third_tab = second_tab == std::wstring::npos ? std::wstring::npos : line.find(L'\t', second_tab + 1);
        if (third_tab == std::wstring::npos)
        {
            continue;
        }
        const auto stored_time = line.substr(0, first_tab);
        if (!stored_time.empty())
        {
            if (current_time == time_key)
            {
                last_matching_block = current_block;
            }
            current_time = stored_time;
            current_block.clear();
        }
        if (current_time != time_key)
        {
            continue;
        }
        std::uint64_t rx = 0;
        std::uint64_t tx = 0;
        const std::wstring_view rx_text(line.data() + second_tab + 1, third_tab - second_tab - 1);
        const std::wstring_view tx_text(line.data() + third_tab + 1, line.size() - third_tab - 1);
        if (TryParseStoredAppId(rx_text, rx) && TryParseStoredAppId(tx_text, tx))
        {
            std::uint64_t app_id = 0;
            const std::wstring_view app_id_text(line.data() + first_tab + 1, second_tab - first_tab - 1);
            if (!TryParseStoredAppId(app_id_text, app_id))
            {
                continue;
            }
            const auto app_it = app_name_by_id.find(app_id);
            if (app_it != app_name_by_id.end())
            {
                AddAmount(current_block[app_it->second], MakeAmount(rx, tx));
            }
        }
    }
    if (current_time == time_key)
    {
        last_matching_block = current_block;
    }
    if (last_matching_block.size() != expected.size())
    {
        return false;
    }
    for (const auto& entry : expected)
    {
        const auto found = last_matching_block.find(entry.first);
        if (found == last_matching_block.end() || !IsSameAmount(found->second, entry.second))
        {
            return false;
        }
    }
    return true;
}

constexpr std::array<unsigned char, 4> kTmhMagic{ 'T', 'M', 'H', '2' };
constexpr std::uint16_t kTmhVersion = 2;
constexpr std::size_t kTmhHeaderSize = 18;
constexpr std::size_t kTmhDayIndexSize = 45;

struct TmhDayIndex
{
    std::uint8_t day{};
    std::uint64_t dataOffset{};
    std::uint64_t dataLength{};
    std::uint64_t recordCount{};
    std::uint64_t rxTotal{};
    std::uint64_t txTotal{};
    std::uint32_t crc32{};
};

struct TmhMetadata
{
    std::uint16_t year{};
    std::uint8_t month{};
    std::vector<std::wstring> appNames;
    std::vector<TmhDayIndex> days;
};

template<typename T>
bool ReadLittleEndian(std::istream& input, T& value)
{
    static_assert(std::is_unsigned_v<T>);
    value = 0;
    for (std::size_t index = 0; index < sizeof(T); ++index)
    {
        const auto ch = input.get();
        if (ch == std::char_traits<char>::eof())
        {
            return false;
        }
        value |= static_cast<T>(static_cast<unsigned char>(ch)) << (index * 8);
    }
    return true;
}

bool ReadVarUInt(std::istream& input, std::uint64_t& value)
{
    value = 0;
    for (unsigned int shift = 0; shift < 64; shift += 7)
    {
        const auto ch = input.get();
        if (ch == std::char_traits<char>::eof())
        {
            return false;
        }
        const auto byte = static_cast<unsigned char>(ch);
        if (shift == 63 && (byte & 0xfe) != 0)
        {
            return false;
        }
        value |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0)
        {
            return true;
        }
    }
    return false;
}

bool ReadVarUInt(
    const unsigned char*& current,
    const unsigned char* end,
    std::uint64_t& value)
{
    value = 0;
    for (unsigned int shift = 0; shift < 64 && current < end; shift += 7)
    {
        const auto byte = *current++;
        if (shift == 63 && (byte & 0xfe) != 0)
        {
            return false;
        }
        value |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0)
        {
            return true;
        }
    }
    return false;
}

std::uint32_t CalculateCrc32(const unsigned char* data, std::size_t size)
{
    std::uint32_t crc = 0xffffffffU;
    for (std::size_t index = 0; index < size; ++index)
    {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

std::string WideToUtf8(const std::wstring& value)
{
    if (value.empty())
    {
        return {};
    }
    const auto length = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0)
    {
        return {};
    }
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& value)
{
    if (value.empty())
    {
        return {};
    }
    const auto length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0)
    {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), length);
    return result;
}

std::wstring SanitizeTsvField(const std::wstring& value)
{
    std::wstring result;
    result.reserve(value.size());
    for (const auto ch : value)
    {
        result.push_back(ch == L'\t' || ch == L'\r' || ch == L'\n' ? L' ' : ch);
    }
    return result;
}

bool ReadUtf8Line(std::ifstream& input, std::wstring& line)
{
    std::string raw;
    if (!std::getline(input, raw))
    {
        return false;
    }
    if (!raw.empty() && raw.back() == '\r')
    {
        raw.pop_back();
    }
    line = Utf8ToWide(raw);
    if (!line.empty() && line.front() == L'\ufeff')
    {
        line.erase(line.begin());
    }
    return raw.empty() || !line.empty();
}

void WriteUtf8Line(std::ofstream& output, const std::wstring& line)
{
    const auto utf8 = WideToUtf8(line);
    output.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    output.put('\n');
}

void LogHistoryIoFailure(const wchar_t* operation, const std::wstring& path, DWORD error)
{
    std::wstring message = operation;
    message += L" failed for ";
    message += path;
    message += L" (error ";
    message += std::to_wstring(error);
    message += L")\n";
    OutputDebugStringW(message.c_str());
}

bool ReadCommittedMinute(const std::wstring& path, std::wstring& minute, std::uint64_t* transaction)
{
    if (path.empty() || !std::filesystem::exists(path))
    {
        return false;
    }
    std::ifstream input{ std::filesystem::path(path), std::ios::binary };
    std::wstring line, id;
    if (!ReadUtf8Line(input, line)) return false;
    TabReader fields(line);
    SYSTEMTIME date{};
    std::uint64_t hour{}, minutes{};
    if (!ReadTabField(fields, minute) || minute.size() != 16 ||
        !TryParseDateKey(minute.substr(0, 10), date) || minute[10] != L' ' ||
        minute[13] != L':' || !TryParseUInt64(minute.substr(11, 2), hour) || hour > 23 ||
        !TryParseUInt64(minute.substr(14, 2), minutes) || minutes > 59) return false;
    *transaction = 0;
    if (ReadTabField(fields, id))
    {
        std::wstring checksum;
        std::uint64_t expected{};
        if (!TryParseUInt64(id, *transaction) || !ReadTabField(fields, checksum) || !TryParseUInt64(checksum, expected) ||
            expected != MetadataChecksum(minute + L"\t" + id)) return false;
    }
    return true;
}

bool FlushAndReplace(const std::filesystem::path& temporary, const std::filesystem::path& destination)
{
    // Closing an iostream only drains its user-space buffer. Flush the file
    // contents before publishing its replacement name, including same-volume moves.
    const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool flushed = FlushFileBuffers(file) != FALSE;
    const auto error = flushed ? ERROR_SUCCESS : GetLastError();
    const bool closed = CloseHandle(file) != FALSE;
    if (!flushed) { SetLastError(error); return false; }
    return closed && MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

bool FinishAtomicFile(std::ofstream& output, const std::filesystem::path& temporary,
    const std::filesystem::path& destination)
{
    output.flush();
    output.close();
    if (output && FlushAndReplace(temporary, destination)) return true;
    LogHistoryIoFailure(L"PublishFile", destination.wstring(), GetLastError());
    std::error_code error;
    std::filesystem::remove(temporary, error);
    return false;
}

bool WriteCommittedMinute(const std::wstring& path, const std::wstring& minute, std::uint64_t transaction)
{
    const auto temporary = path + L".new";
    std::ofstream output{ std::filesystem::path(temporary), std::ios::binary | std::ios::trunc };
    const auto text = minute + L"\t" + std::to_wstring(transaction);
    WriteUtf8Line(output, text + L"\t" + std::to_wstring(MetadataChecksum(text)));
    return FinishAtomicFile(output, temporary, path);
}

std::wstring FormatDateKey(const SYSTEMTIME& time)
{
    return Utils::FormatDate(time);
}

bool TryParseDateKey(const std::wstring& text, SYSTEMTIME& date)
{
    if (text.size() != 10 || text[4] != L'-' || text[7] != L'-') return false;
    std::uint64_t year{}, month{}, day{};
    const std::wstring_view fields(text);
    if (!TryParseUInt64(fields.substr(0, 4), year) || !TryParseUInt64(fields.substr(5, 2), month) ||
        !TryParseUInt64(fields.substr(8, 2), day))
    {
        return false;
    }
    SYSTEMTIME normalized{};
    normalized.wYear = static_cast<WORD>(year);
    normalized.wMonth = static_cast<WORD>(month);
    normalized.wDay = static_cast<WORD>(day);
    FILETIME file_time{};
    if (SystemTimeToFileTime(&normalized, &file_time) == FALSE ||
        month < 1 || month > 12 || day < 1 || day > 31)
    {
        return false;
    }
    date = normalized;
    return true;
}

bool AddDays(SYSTEMTIME& date, int days)
{
    FILETIME file_time{};
    if (SystemTimeToFileTime(&date, &file_time) == FALSE)
    {
        return false;
    }
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    if (days > 0)
    {
        value.QuadPart += kFileTimePerDay * static_cast<std::uint64_t>(days);
    }
    else if (days < 0)
    {
        value.QuadPart -= kFileTimePerDay * static_cast<std::uint64_t>(-days);
    }
    file_time.dwLowDateTime = value.LowPart;
    file_time.dwHighDateTime = value.HighPart;
    return FileTimeToSystemTime(&file_time, &date) != FALSE;
}

struct RawAppendHeader
{
    std::uint64_t magic, offset, length, dataHash, anchorHash, allRx, allTx, cutover, firstEvent, lastEvent, transaction;
    DWORD volume, indexHigh, indexLow, date, minute, sources, confidence;
    std::uint64_t headerHash;
};
constexpr std::uint64_t kAppendMagic = 0x3230444e50414d54ULL;
constexpr std::size_t kMaxAppendBytes = 16 * 1024 * 1024;
struct ManagedFile
{
    HANDLE value{ INVALID_HANDLE_VALUE };
    ~ManagedFile() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
std::uint64_t HashBytes(const void* data, std::size_t size)
{
    auto* bytes = static_cast<const unsigned char*>(data);
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 1099511628211ULL; }
    return hash;
}
std::filesystem::path AppendJournalPath(const std::wstring& root)
{
    return std::filesystem::path(root) / L"append.pending";
}
bool WriteBytes(HANDLE file, const void* data, std::size_t size)
{
    const auto* bytes = static_cast<const char*>(data);
    while (size)
    {
        DWORD written{};
        const auto part = static_cast<DWORD>((std::min)(size, std::size_t(1024 * 1024)));
        if (!WriteFile(file, bytes, part, &written, nullptr) || !written) return false;
        bytes += written; size -= written;
    }
    return true;
}
bool ReadBytesAt(HANDLE file, std::uint64_t at, void* data, DWORD size)
{
    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(at);
    DWORD read{};
    return SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) && ReadFile(file, data, size, &read, nullptr) && read == size;
}
bool AnchorHash(HANDLE file, std::uint64_t offset, std::uint64_t& hash)
{
    std::array<char, 128> bytes{};
    const auto size = static_cast<DWORD>((std::min)(offset, static_cast<std::uint64_t>(bytes.size())));
    if (size && !ReadBytesAt(file, offset - size, bytes.data(), size)) return false;
    hash = HashBytes(bytes.data(), size);
    return true;
}
bool WriteAppendJournal(const std::wstring& root, RawAppendHeader header, const std::string& block)
{
    const auto path = AppendJournalPath(root);
    auto temporary = path;
    temporary += L".new";
    header.magic = kAppendMagic;
    header.length = block.size();
    header.dataHash = HashBytes(block.data(), block.size());
    header.headerHash = HashBytes(&header, offsetof(RawAppendHeader, headerHash));
    {
        ManagedFile file;
        file.value = CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (file.value == INVALID_HANDLE_VALUE || !WriteBytes(file.value, &header, sizeof(header)) ||
            !WriteBytes(file.value, block.data(), block.size()) || !FlushFileBuffers(file.value)) return false;
    }
    return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
bool ReadAppendJournal(const std::wstring& root, RawAppendHeader& header, std::string& block)
{
    std::ifstream input(AppendJournalPath(root), std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.magic != kAppendMagic ||
        header.headerHash != HashBytes(&header, offsetof(RawAppendHeader, headerHash)) ||
        !header.length || !header.transaction || header.length > kMaxAppendBytes || header.offset > UINT64_MAX - header.length ||
        header.minute >= 1440 || header.sources > 3 || header.confidence > 7) return false;
    block.resize(static_cast<std::size_t>(header.length));
    return input.read(block.data(), static_cast<std::streamsize>(block.size())) && input.peek() == EOF &&
        header.dataHash == HashBytes(block.data(), block.size());
}
bool CompleteRawAppend(const std::wstring& root, const RawAppendHeader& header, const std::string& block)
{
    SYSTEMTIME date{};
    date.wYear = static_cast<WORD>(header.date >> 16);
    date.wMonth = static_cast<WORD>((header.date >> 8) & 255);
    date.wDay = static_cast<WORD>(header.date & 255);
    FILETIME valid{};
    if (!SystemTimeToFileTime(&date, &valid) || date.wYear < 1601 || date.wYear > 9999) return false;
    const auto path = DailyHistoryPath(root, date);
    ManagedFile file;
    file.value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION identity{};
    LARGE_INTEGER size{};
    std::uint64_t anchor{};
    if (!GetFileInformationByHandle(file.value, &identity) || !GetFileSizeEx(file.value, &size) || size.QuadPart < 0 ||
        identity.dwVolumeSerialNumber != header.volume || identity.nFileIndexHigh != header.indexHigh || identity.nFileIndexLow != header.indexLow ||
        static_cast<std::uint64_t>(size.QuadPart) < header.offset ||
        static_cast<std::uint64_t>(size.QuadPart) > header.offset + header.length ||
        !AnchorHash(file.value, header.offset, anchor) || anchor != header.anchorHash)
        return false;
    const auto present = (std::min)(header.length, static_cast<std::uint64_t>(size.QuadPart) - header.offset);
    std::array<char, 4096> bytes{};
    for (std::uint64_t at = 0; at < present;)
    {
        const auto part = static_cast<DWORD>((std::min)(static_cast<std::uint64_t>(bytes.size()), present - at));
        if (!ReadBytesAt(file.value, header.offset + at, bytes.data(), part) ||
            std::memcmp(bytes.data(), block.data() + at, part) != 0) return false;
        at += part;
    }
    if (present < header.length)
    {
        LARGE_INTEGER zero{};
        if (!SetFilePointerEx(file.value, zero, nullptr, FILE_END) ||
            !WriteBytes(file.value, block.data() + present, static_cast<std::size_t>(header.length - present))) return false;
    }
    return FlushFileBuffers(file.value) != FALSE;
}

int DaysInMonth(unsigned short year, unsigned short month)
{
    SYSTEMTIME first{};
    first.wYear = year;
    first.wMonth = month;
    first.wDay = 1;
    SYSTEMTIME next = first;
    next.wMonth = month == 12 ? 1 : static_cast<WORD>(month + 1);
    next.wYear = month == 12 ? static_cast<WORD>(year + 1) : year;
    if (!AddDays(next, -1))
    {
        return 0;
    }
    return next.wDay;
}

int DayOfWeek(const SYSTEMTIME& date)
{
    FILETIME file_time{};
    if (SystemTimeToFileTime(&date, &file_time) == FALSE)
    {
        return -1;
    }
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return static_cast<int>((value.QuadPart / kFileTimePerDay + 1) % 7);
}

bool IsSameDate(const SYSTEMTIME& left, const SYSTEMTIME& right)
{
    return left.wYear == right.wYear && left.wMonth == right.wMonth && left.wDay == right.wDay;
}

bool IsBeforeDate(const SYSTEMTIME& left, const SYSTEMTIME& right)
{
    return SystemTimeValue(left) < SystemTimeValue(right);
}

bool IsCurrentDate(const SYSTEMTIME& date)
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return IsSameDate(date, now);
}

std::wstring SummaryKindText(SummaryKind kind)
{
    switch (kind)
    {
    case SummaryKind::Day:
        return L"day";
    case SummaryKind::Week:
        return L"week";
    case SummaryKind::Month:
        return L"month";
    case SummaryKind::Quarter:
        return L"quarter";
    }
    return {};
}

std::filesystem::path YearDirectory(const std::wstring& history_root, unsigned short year)
{
    return std::filesystem::path(history_root) / std::to_wstring(year);
}

std::filesystem::path MonthDirectory(const std::wstring& history_root, unsigned short year, unsigned short month)
{
    return YearDirectory(history_root, year) / Utils::PaddedNumber(month, 2);
}

std::filesystem::path DailyHistoryPath(const std::wstring& history_root, const SYSTEMTIME& date)
{
    return MonthDirectory(history_root, date.wYear, date.wMonth) / (FormatDateKey(date) + L".tsv");
}

std::filesystem::path DaySummaryPath(const std::wstring& history_root, const SYSTEMTIME& date)
{
    return MonthDirectory(history_root, date.wYear, date.wMonth) / (FormatDateKey(date) + L".day.tsv");
}

std::filesystem::path MonthSummaryPath(const std::wstring& history_root, const SYSTEMTIME& date)
{
    const auto name = Utils::PaddedNumber(date.wYear, 4) + L"-" + Utils::PaddedNumber(date.wMonth, 2) + L".month.tsv";
    return MonthDirectory(history_root, date.wYear, date.wMonth) / name;
}

std::filesystem::path QuarterSummaryPath(const std::wstring& history_root, const SYSTEMTIME& date)
{
    const auto name = Utils::PaddedNumber(date.wYear, 4) + L"-Q" + std::to_wstring((date.wMonth - 1) / 3 + 1) + L".quarter.tsv";
    return YearDirectory(history_root, date.wYear) / name;
}

std::filesystem::path WeekSummaryPath(const std::wstring& history_root, const SYSTEMTIME& monday)
{
    SYSTEMTIME thursday = monday;
    AddDays(thursday, 3);
    SYSTEMTIME january_fourth{};
    january_fourth.wYear = thursday.wYear;
    january_fourth.wMonth = 1;
    january_fourth.wDay = 4;
    SYSTEMTIME first_monday = january_fourth;
    AddDays(first_monday, -((DayOfWeek(january_fourth) + 6) % 7));
    const auto distance = SystemTimeValue(monday) - SystemTimeValue(first_monday);
    const auto week = static_cast<unsigned int>(distance / kFileTimePerDay / 7 + 1);
    const auto name = Utils::PaddedNumber(thursday.wYear, 4) + L"-W" + Utils::PaddedNumber(week, 2) + L".week.tsv";
    return MonthDirectory(history_root, monday.wYear, monday.wMonth) / name;
}

void GetIsoWeek(const SYSTEMTIME& date, SYSTEMTIME& monday, SYSTEMTIME& sunday)
{
    monday = date;
    const auto day = DayOfWeek(date);
    AddDays(monday, -((day + 6) % 7));
    sunday = monday;
    AddDays(sunday, 6);
}

void GetMonthRange(const SYSTEMTIME& date, SYSTEMTIME& start, SYSTEMTIME& end)
{
    start = date;
    start.wDay = 1;
    end = start;
    end.wDay = static_cast<WORD>(DaysInMonth(start.wYear, start.wMonth));
}

void GetQuarterRange(const SYSTEMTIME& date, SYSTEMTIME& start, SYSTEMTIME& end)
{
    start = date;
    start.wMonth = static_cast<WORD>(((date.wMonth - 1) / 3) * 3 + 1);
    start.wDay = 1;
    end = start;
    end.wMonth = static_cast<WORD>(start.wMonth + 2);
    end.wDay = static_cast<WORD>(DaysInMonth(end.wYear, end.wMonth));
}

std::uint64_t GetSourceGeneration(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    const auto stamp = std::filesystem::last_write_time(path, error).time_since_epoch().count();
    return static_cast<std::uint64_t>(size) ^ static_cast<std::uint64_t>(stamp);
}

bool TryReadSummaryFile(
    const std::filesystem::path& path,
    SummaryKind expected_kind,
    const SYSTEMTIME& expected_start,
    const SYSTEMTIME& expected_end,
    SummaryData& summary)
{
    summary = {};
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        return false;
    }

    bool version_ok = false;
    bool type_ok = false;
    bool start_ok = false;
    bool end_ok = false;
    bool complete_ok = false;
    bool total_seen = false;
    std::uint64_t previous_id = 0;
    bool has_previous_id = false;
    std::wstring line;
    while (ReadUtf8Line(input, line))
    {
        TabReader stream(line);
        std::vector<std::wstring> fields;
        std::wstring field;
        while (ReadTabField(stream, field))
        {
            fields.push_back(field);
        }
        if (fields.size() == 2 && fields[0] == L"version")
        {
            std::uint64_t value = 0;
            version_ok = TryParseUInt64(fields[1], value) && value == 1;
        }
        else if (fields.size() == 2 && fields[0] == L"type")
        {
            type_ok = fields[1] == SummaryKindText(expected_kind);
        }
        else if (fields.size() == 2 && fields[0] == L"start")
        {
            start_ok = fields[1] == FormatDateKey(expected_start);
        }
        else if (fields.size() == 2 && fields[0] == L"end")
        {
            end_ok = fields[1] == FormatDateKey(expected_end);
        }
        else if (fields.size() == 2 && fields[0] == L"complete")
        {
            complete_ok = fields[1] == L"1";
        }
        else if (fields.size() == 2 && fields[0] == L"source_count")
        {
            summary.sourceCount = 0;
            if (!TryParseUInt64(fields[1], summary.sourceCount))
            {
                return false;
            }
        }
        else if (fields.size() == 2 && fields[0] == L"source_generation")
        {
            summary.sourceGeneration = 0;
            if (!TryParseUInt64(fields[1], summary.sourceGeneration))
            {
                return false;
            }
        }
        else if (fields.size() == 4 && fields[0] == L"app")
        {
            std::uint64_t id = 0;
            CHistoryTrafficStore::TrafficAmount amount{};
            if (!TryParseStoredAppId(fields[1], id) ||
                (has_previous_id && id <= previous_id) ||
                !TryParseStoredAppId(fields[2], amount.rxBytes) || !TryParseStoredAppId(fields[3], amount.txBytes))
            {
                return false;
            }
            summary.byId.emplace(id, amount);
            previous_id = id;
            has_previous_id = true;
            AddAmount(summary.total, amount);
        }
        else if (fields.size() == 3 && fields[0] == L"total")
        {
            if (!TryParseStoredAppId(fields[1], summary.total.rxBytes) || !TryParseStoredAppId(fields[2], summary.total.txBytes))
            {
                return false;
            }
            total_seen = true;
        }
        else
        {
            return false;
        }
    }
    if (!input.eof() || !version_ok || !type_ok || !start_ok || !end_ok || !complete_ok ||
        !total_seen || summary.sourceCount == 0)
    {
        return false;
    }

            CHistoryTrafficStore::TrafficAmount calculated{};
    for (const auto& entry : summary.byId)
    {
        AddAmount(calculated, entry.second);
    }
    return IsSameAmount(calculated, summary.total);
}

bool WriteSummaryFileAtomic(
    const std::filesystem::path& path,
    SummaryKind kind,
    const SYSTEMTIME& start,
    const SYSTEMTIME& end,
    std::uint64_t source_count,
    std::uint64_t source_generation,
    const SummaryData& summary)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    const auto temporary = path.wstring() + L".new";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        return false;
    }
    WriteUtf8Line(output, L"version\t1");
    WriteUtf8Line(output, L"type\t" + SummaryKindText(kind));
    WriteUtf8Line(output, L"start\t" + FormatDateKey(start));
    WriteUtf8Line(output, L"end\t" + FormatDateKey(end));
    WriteUtf8Line(output, L"complete\t1");
    WriteUtf8Line(output, L"source_count\t" + std::to_wstring(source_count));
    WriteUtf8Line(output, L"source_generation\t" + std::to_wstring(source_generation));
    for (const auto& entry : summary.byId)
    {
        WriteUtf8Line(output, L"app\t" + FormatStoredAppId(entry.first) + L"\t" +
            FormatStoredAppId(entry.second.rxBytes) + L"\t" + FormatStoredAppId(entry.second.txBytes));
    }
    WriteUtf8Line(output, L"total\t" + FormatStoredAppId(summary.total.rxBytes) + L"\t" +
        FormatStoredAppId(summary.total.txBytes));
    return FinishAtomicFile(output, temporary, path);
}

ULONGLONG SystemTimeValue(const SYSTEMTIME& time)
{
    FILETIME file_time{};
    if (SystemTimeToFileTime(&time, &file_time) == FALSE)
    {
        return 0;
    }
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return value.QuadPart;
}

bool TryReadTmhMetadata(const std::filesystem::path& path, TmhMetadata& metadata)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        return false;
    }

    std::array<unsigned char, 4> magic{};
    input.read(reinterpret_cast<char*>(magic.data()), static_cast<std::streamsize>(magic.size()));
    std::uint16_t version = 0;
    std::uint8_t flags = 0;
    std::uint32_t app_count = 0;
    std::uint32_t day_count = 0;
    if (!input || magic != kTmhMagic ||
        !ReadLittleEndian(input, version) || version != kTmhVersion ||
        !ReadLittleEndian(input, metadata.year) ||
        !ReadLittleEndian(input, metadata.month) ||
        !ReadLittleEndian(input, flags) ||
        !ReadLittleEndian(input, app_count) ||
        !ReadLittleEndian(input, day_count) ||
        metadata.month < 1 || metadata.month > 12 ||
        app_count > 1000000 || day_count > 31)
    {
        return false;
    }

    metadata.appNames.clear();
    metadata.appNames.reserve(app_count);
    for (std::uint32_t index = 0; index < app_count; ++index)
    {
        std::uint64_t length = 0;
        if (!ReadVarUInt(input, length) || length == 0 || length > 32768)
        {
            return false;
        }
        std::string utf8_name(static_cast<std::size_t>(length), '\0');
        input.read(utf8_name.data(), static_cast<std::streamsize>(utf8_name.size()));
        auto app_name = Utf8ToWide(utf8_name);
        if (!input || app_name.empty())
        {
            return false;
        }
        metadata.appNames.push_back(std::move(app_name));
    }

    std::error_code error;
    const auto file_size = std::filesystem::file_size(path, error);
    if (error)
    {
        return false;
    }

    metadata.days.clear();
    metadata.days.reserve(day_count);
    std::set<std::uint8_t> seen_days;
    for (std::uint32_t index = 0; index < day_count; ++index)
    {
        TmhDayIndex day{};
        if (!ReadLittleEndian(input, day.day) ||
            !ReadLittleEndian(input, day.dataOffset) ||
            !ReadLittleEndian(input, day.dataLength) ||
            !ReadLittleEndian(input, day.recordCount) ||
            !ReadLittleEndian(input, day.rxTotal) ||
            !ReadLittleEndian(input, day.txTotal) ||
            !ReadLittleEndian(input, day.crc32) ||
            day.day < 1 || day.day > 31 ||
            !seen_days.insert(day.day).second ||
            day.dataOffset > file_size || day.dataLength > file_size - day.dataOffset)
        {
            return false;
        }
        metadata.days.push_back(day);
    }
    return true;
}

using TmhRecordCallback = std::function<bool(
    const SYSTEMTIME& minute_time,
    const std::wstring& app_name,
    const CHistoryTrafficStore::TrafficAmount& amount)>;

bool StreamTmhRange(
    const std::filesystem::path& path,
    const SYSTEMTIME& range_start_time,
    const SYSTEMTIME& range_end_time,
    const TmhRecordCallback& callback)
{
    TmhMetadata metadata{};
    if (!TryReadTmhMetadata(path, metadata))
    {
        return false;
    }

    const auto range_start = SystemTimeValue(range_start_time);
    const auto range_end = SystemTimeValue(range_end_time);
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        return false;
    }

    for (const auto& day : metadata.days)
    {
        SYSTEMTIME day_start{};
        day_start.wYear = metadata.year;
        day_start.wMonth = metadata.month;
        day_start.wDay = day.day;
        SYSTEMTIME day_end = day_start;
        day_end.wHour = 23;
        day_end.wMinute = 59;
        if (SystemTimeValue(day_end) < range_start || SystemTimeValue(day_start) > range_end)
        {
            continue;
        }

        std::vector<unsigned char> data(static_cast<std::size_t>(day.dataLength));
        input.clear();
        input.seekg(static_cast<std::streamoff>(day.dataOffset), std::ios::beg);
        input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!input || CalculateCrc32(data.data(), data.size()) != day.crc32)
        {
            return false;
        }

        const auto* current = data.data();
        const auto* end = current + data.size();
        std::uint64_t minute_count = 0;
        if (!ReadVarUInt(current, end, minute_count) || minute_count > 1440)
        {
            return false;
        }

        std::uint64_t minute = 0;
        std::uint64_t parsed_records = 0;
        std::uint64_t parsed_rx = 0;
        std::uint64_t parsed_tx = 0;
        for (std::uint64_t minute_index = 0; minute_index < minute_count; ++minute_index)
        {
            std::uint64_t minute_delta = 0;
            std::uint64_t record_count = 0;
            if (!ReadVarUInt(current, end, minute_delta) ||
                !ReadVarUInt(current, end, record_count) ||
                record_count > metadata.appNames.size())
            {
                return false;
            }
            minute = minute_index == 0 ? minute_delta : minute + minute_delta;
            if (minute >= 1440)
            {
                return false;
            }

            SYSTEMTIME minute_time = day_start;
            minute_time.wHour = static_cast<WORD>(minute / 60);
            minute_time.wMinute = static_cast<WORD>(minute % 60);
            const auto minute_value = SystemTimeValue(minute_time);
            const bool selected = minute_value >= range_start && minute_value <= range_end;
            for (std::uint64_t record_index = 0; record_index < record_count; ++record_index)
            {
                std::uint64_t app_id = 0;
                std::uint64_t rx = 0;
                std::uint64_t tx = 0;
                if (!ReadVarUInt(current, end, app_id) ||
                    !ReadVarUInt(current, end, rx) ||
                    !ReadVarUInt(current, end, tx) ||
                    app_id >= metadata.appNames.size())
                {
                    return false;
                }
                if (selected)
                {
                    if (!callback(minute_time, metadata.appNames[static_cast<std::size_t>(app_id)], MakeAmount(rx, tx)))
                    {
                        return false;
                    }
                }
                parsed_rx += rx;
                parsed_tx += tx;
                ++parsed_records;
            }
        }
        if (current != end || parsed_records != day.recordCount ||
            parsed_rx != day.rxTotal || parsed_tx != day.txTotal)
        {
            return false;
        }
    }
    return true;
}

bool AddTmhRangeTotals(
    const std::filesystem::path& path,
    const SYSTEMTIME& range_start_time,
    const SYSTEMTIME& range_end_time,
    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount>& totals_by_app)
{
    // A late validation failure must leave the caller's totals intact.
    std::unordered_map<std::wstring, CHistoryTrafficStore::TrafficAmount> archive_totals;
    const bool valid = StreamTmhRange(path, range_start_time, range_end_time,
        [&](const SYSTEMTIME&, const std::wstring& app_name, const CHistoryTrafficStore::TrafficAmount& amount) {
            AddAmount(archive_totals[app_name], amount);
            return true;
        });
    if (!valid) return false;

    for (const auto& entry : archive_totals)
    {
        AddAmount(totals_by_app[entry.first], entry.second);
    }
    return true;
}

}

void CHistoryTrafficStore::Initialize(const std::wstring& base_dir)
{
    if (base_dir.empty())
    {
        return;
    }

    const auto normalized_base_dir = std::filesystem::path(base_dir).wstring();
    if (!m_baseDir.empty() && m_baseDir == normalized_base_dir && !m_historyDir.empty() && !m_stateFilePath.empty())
    {
        return;
    }

    m_baseDir = normalized_base_dir;
    std::filesystem::create_directories(std::filesystem::path(m_baseDir));
    m_historyDir = (std::filesystem::path(m_baseDir) / L"app_traffic_history").wstring();
    m_appDictionaryPath = (std::filesystem::path(m_historyDir) / L"apps.tsv").wstring();
    m_stateFilePath = (std::filesystem::path(m_baseDir) / L"app_traffic_state.tsv").wstring();
    m_checkpointFilePath = (std::filesystem::path(m_historyDir) / L"current.tmp").wstring();
    m_checkpointCommitPath = (std::filesystem::path(m_historyDir) / L"current.commit").wstring();
    m_loaded = false;
    m_bucketByApp.clear();
    m_bucketTimeRangeByKey.clear();
    m_currentMinuteKey.clear();
    m_currentMinuteTotals.clear();
    m_currentCommitId = 0;
    m_legacyCheckpoint = m_checkpointBlocked = false;
    m_lastCheckpointTick = 0;
    m_appIdByName.clear();
    m_appNameById.clear();
    m_nextAppId = 1;
    m_pathByApp.clear();
    m_historyMigrationFormat = 0;
    m_allTimeRecoveryFormat = 0;
    m_hasPersistedAllTime = false;
    m_checkpointDirty = m_stateDirty = false;
    m_writeHealthy = true;
    m_currentDayHealthy = m_rangeHealthy = m_historyReadHealthy = true;
    m_engine = m_currentEngine = {};
    m_ipMinutes = {};
    m_ipPrunedDay.clear();
    m_ipCutoffDay.clear();
    m_ipDiskCache = {};
    ++m_ipRevision;
    m_droppedIpBatches = 0;
    m_ipReadHealthy = m_ipWriteHealthy = true;
    InvalidateCaches();
}

std::wstring CHistoryTrafficStore::GetStorageDirectory() const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    return m_baseDir;
}

namespace
{
bool PlainIpPath(const std::filesystem::path& path, bool* readable = nullptr)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (readable && attributes == INVALID_FILE_ATTRIBUTES)
    {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) *readable = false;
    }
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

std::filesystem::path IpDayDirectory(std::filesystem::path root, const std::wstring& day, bool create, bool* readable = nullptr)
{
    for (const auto& part : { day.substr(0, 4), day.substr(5, 2), day.substr(8, 2) })
    {
        root /= part;
        if (create)
        {
            std::error_code error;
            std::filesystem::create_directory(root, error);
            if (error) return {};
        }
        if (!PlainIpPath(root, readable)) return {};
    }
    return root;
}

bool IsIpMinuteName(const std::wstring& name)
{
    return name.size() == 5 && name[2] == L'-' && name[0] >= L'0' && name[1] >= L'0' && name[1] <= L'9' &&
        name[3] >= L'0' && name[3] <= L'5' && name[4] >= L'0' && name[4] <= L'9' && name.compare(0, 2, L"23") <= 0;
}

std::wstring IpNestedDate(const std::filesystem::path& day)
{
    const auto month = day.parent_path();
    return month.parent_path().filename().wstring() + L'-' + month.filename().wstring() + L'-' + day.filename().wstring();
}

void PruneIpFiles(const std::filesystem::path& root, const std::wstring& cutoff)
{
    if (!PlainIpPath(root)) return;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator file(root, error), end; !error && file != end; file.increment(error))
    {
        const auto& path = file->path();
        const auto depth = file.depth();
        if (file->is_directory(error))
        {
            const auto name = path.filename().wstring();
            SYSTEMTIME date{};
            std::uint64_t part{};
            if (depth >= 3 || !PlainIpPath(path) || name.size() != (depth ? 2 : 4) || !TryParseUInt64(name, part) ||
                (depth == 2 && (IpNestedDate(path) >= cutoff || !TryParseDateKey(IpNestedDate(path), date))))
                file.disable_recursion_pending();
            continue;
        }
        if (depth == 3 && path.extension() == L".tsv" && IsIpMinuteName(path.stem().wstring()) && PlainIpPath(path))
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }
}

void AddIpFields(std::wstring_view fields, CHistoryTrafficStore::IpTotals& totals)
{
    const auto tab = fields.find(L'\t');
    if (!tab || tab > 45) return;
    const auto divider = fields.find(L'\t', tab + 1);
    if (divider == std::wstring_view::npos) return;
    CHistoryTrafficStore::TrafficAmount amount{};
    if (TryParseStoredAppId(fields.substr(tab + 1, divider - tab - 1), amount.rxBytes) &&
        TryParseStoredAppId(fields.substr(divider + 1), amount.txBytes))
        AddAmount(totals[std::wstring(fields.substr(0, tab))], amount);
}

std::wstring IpAppId(const std::wstring& identity)
{
    // Independent of the ordinary history dictionary, which migrations may renumber.
    const auto key = SanitizeTsvField(identity);
    return FormatStoredAppId(HashBytes(key.data(), key.size() * sizeof(wchar_t)));
}

bool AppendIpMinute(const std::filesystem::path& path, const std::string& block)
{
    ManagedFile file;
    file.value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{}, zero{};
    if (file.value == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file.value, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !SetFilePointerEx(file.value, zero, &size, FILE_END)) return false;
    char tail = '\n';
    if (size.QuadPart && !ReadBytesAt(file.value, size.QuadPart - 1, &tail, 1)) return false;
    // A crash-truncated row must never absorb the next minute's first row.
    if ((tail == '\n' || WriteBytes(file.value, "\t!\n", 3)) &&
        WriteBytes(file.value, block.data(), block.size()) && FlushFileBuffers(file.value)) return true;
    if (SetFilePointerEx(file.value, size, nullptr, FILE_BEGIN)) SetEndOfFile(file.value);
    return false;
}
}

bool CHistoryTrafficStore::SaveIpMinute(IpMinute& bucket)
{
    if (!bucket.dirty) return true;
    const auto root = std::filesystem::path(m_baseDir) / L"ip_traffic_history";
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error || !PlainIpPath(root)) return false;
    const auto directory = IpDayDirectory(root, GetDateKeyFromMinuteKey(bucket.key), true);
    if (directory.empty()) return false;
    auto time = GetTimeKeyFromMinuteKey(bucket.key);
    time[2] = L'-';
    std::string block;
    for (const auto& app : bucket.apps)
    {
        const auto id = IpAppId(app.first);
        for (const auto& ip : app.second)
            if (ip.second.rxBytes || ip.second.txBytes)
                block += WideToUtf8(id + L'\t' + ip.first + L'\t' +
                    FormatStoredAppId(ip.second.rxBytes) + L'\t' + FormatStoredAppId(ip.second.txBytes)) + '\n';
    }
    if (!block.empty() && !AppendIpMinute(directory / (time + L".tsv"), block)) return false;

    for (auto& cache : m_ipDiskCache)
    {
        if (bucket.key < cache.start || bucket.key > cache.end) continue;
        const auto app = bucket.apps.find(cache.identity);
        if (app != bucket.apps.end())
            for (const auto& ip : app->second)
                if (ip.second.rxBytes || ip.second.txBytes) AddAmount(cache.totals[ip.first], ip.second);
    }
    // Keep the minute's address set for the 64-IP limit, but never replay saved bytes.
    for (auto& app : bucket.apps)
        for (auto& ip : app.second) ip.second = {};
    bucket.dirty = false;
    bucket.lastWrite = GetTickCount64();
    ++m_ipRevision;
    return true;
}

void CHistoryTrafficStore::UpdateIpHistory(const Traffic::RemoteAmounts& bytes, const SYSTEMTIME& now, bool flush)
{
    if (!m_loaded || m_baseDir.empty()) return;
    const auto minute = FormatMinuteTime(now);
    const auto day = GetDateKeyFromMinuteKey(minute);
    if (day != m_ipPrunedDay)
    {
        m_ipPrunedDay = day;
        SYSTEMTIME oldest = now;
        AddDays(oldest, -29);
        m_ipCutoffDay = FormatDateKey(oldest);
        PruneIpFiles(std::filesystem::path(m_baseDir) / L"ip_traffic_history", m_ipCutoffDay);
        ++m_ipRevision;
    }

    // Retry old minutes before allocating a slot. Never evict unsaved data.
    m_ipWriteHealthy = true;
    IpMinute* current = nullptr;
    IpMinute* empty = nullptr;
    for (auto& bucket : m_ipMinutes)
    {
        if (bucket.key == minute) { current = &bucket; continue; }
        if (!bucket.key.empty())
        {
            if (bucket.key < m_ipCutoffDay) m_droppedIpBatches += bucket.dirty;
            else if (!SaveIpMinute(bucket)) { m_ipWriteHealthy = false; continue; }
            bucket = {};
        }
        empty = &bucket;
    }
    if (!bytes.empty())
    {
        if (!current)
        {
            if (!empty) { ++m_droppedIpBatches; return; }
            current = empty;
            current->key = minute;
        }
        for (const auto& app : bytes)
        {
            auto& totals = current->apps[app.first];
            for (const auto& remote : app.second)
            {
                auto address = Utils::FormatRemoteAddress(remote);
                if (totals.size() >= 64 && !totals.count(address)) address = L"*";
                AddAmount(totals[address], { remote.rx, remote.tx });
            }
        }
        current->dirty = true;
    }
    // API 7 has no guaranteed shutdown callback. Publish the first sample promptly
    // and flush later deltas even when the traffic stops before the next minute.
    if (current && (flush || !current->lastWrite || GetTickCount64() - current->lastWrite >= 9000))
        m_ipWriteHealthy &= SaveIpMinute(*current);
}

namespace
{
bool ReadIpRange(const std::filesystem::path& root, const std::wstring& identity,
    const std::wstring& start, const std::wstring& after, const std::wstring& end, CHistoryTrafficStore::IpTotals& totals)
{
    bool readable = true;
    if (!PlainIpPath(root, &readable)) return readable;
    const auto prefix = WideToUtf8(IpAppId(identity)) + '\t';
    SYSTEMTIME date{};
    if (!TryParseDateKey((std::max)(start, after).substr(0, 10), date)) return false;
    const auto last = end.substr(0, 10);
    for (auto day = FormatDateKey(date); day <= last; day = FormatDateKey(date))
    {
        const auto directory = IpDayDirectory(root, day, false, &readable);
        if (!directory.empty())
        {
            WIN32_FIND_DATAW file{};
            const auto handle = FindFirstFileExW((directory / L"*.tsv").c_str(), FindExInfoBasic, &file,
                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (handle == INVALID_HANDLE_VALUE)
            {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) readable = false;
            }
            else
            {
                const std::unique_ptr<void, decltype(&FindClose)> search(handle, FindClose);
                do
                {
                    if (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                    std::wstring time = file.cFileName;
                    if (time.size() != 9 || time.compare(5, 4, L".tsv")) continue;
                    time.resize(5);
                    if (!IsIpMinuteName(time)) continue;
                    time[2] = L':';
                    const auto key = day + L" " + time;
                    if (key < start || key <= after || key > end) continue;
                    std::ifstream input(directory / file.cFileName, std::ios::binary);
                    std::string row;
                    while (std::getline(input, row))
                    {
                        if (input.eof()) { readable = false; break; } // Interrupted final row.
                        if (row.compare(0, prefix.size(), prefix) == 0)
                            AddIpFields(Utf8ToWide(row.substr(prefix.size())), totals);
                    }
                    if (!input.eof() || input.bad()) readable = false;
                } while (FindNextFileW(handle, &file));
                if (GetLastError() != ERROR_NO_MORE_FILES) readable = false;
            }
        }
        if (!AddDays(date, 1)) break;
    }
    return readable;
}
}

CHistoryTrafficStore::IpTotals CHistoryTrafficStore::GetIpTotals(const DateTimeRange& range,
    const std::wstring& identity, std::unique_lock<std::mutex>* lock) const
{
    IpTotals totals;
    if (identity.empty() || !m_loaded) return totals;
    const auto period = NormalizeRange(range);
    SYSTEMTIME today{}, oldest{};
    GetLocalTime(&today);
    oldest = today;
    AddDays(oldest, -29);
    const auto start = (std::max)(FormatMinuteTime(period.start), FormatDateKey(oldest) + L" 00:00");
    const auto end = (std::min)(FormatMinuteTime(period.end), FormatDateKey(today) + L" 23:59");
    if (start > end) return totals;

    // Stage reads outside the collector lock. If an append races the scan, repeat
    // once under the lock rather than mixing live deltas with a stale snapshot.
    for (;;)
    {
        auto& recent = m_ipDiskCache.front();
        auto& other = m_ipDiskCache.back();
        if (other.identity == identity && other.start == start) std::swap(recent, other);
        const bool reuse = recent.identity == identity && recent.start == start && recent.end <= end;
        totals = reuse ? recent.totals : IpTotals{};
        const auto after = reuse ? recent.end : std::wstring{};
        m_ipReadHealthy = true;
        if (end == after) break;
        const auto root = std::filesystem::path(m_baseDir) / L"ip_traffic_history";
        const auto revision = m_ipRevision;
        if (lock) lock->unlock();
        const bool ok = ReadIpRange(root, identity, start, after, end, totals);
        if (lock) lock->lock();
        if (revision != m_ipRevision) { lock = nullptr; continue; }
        m_ipReadHealthy = ok;
        if (ok)
        {
            if (recent.identity != identity || recent.start != start) other = std::move(recent);
            recent = { identity, start, end, totals };
        }
        break;
    }
    for (const auto& minute : m_ipMinutes)
    {
        if (!minute.dirty || minute.key < start || minute.key > end) continue;
        const auto app_total = minute.apps.find(identity);
        if (app_total != minute.apps.end())
            for (const auto& ip : app_total->second)
                if (ip.second.rxBytes || ip.second.txBytes) AddAmount(totals[ip.first], ip.second);
    }
    return totals;
}

bool CHistoryTrafficStore::Update(const std::vector<AppTotalEntry>& apps)
{
    EnsureLoaded();
    if (!m_loaded) return false;
    const auto bucket_key = GetCurrentMinuteKey();
    if (!m_currentMinuteKey.empty() && m_currentMinuteKey != bucket_key && !FlushCurrentMinute())
    {
        m_writeHealthy = false;
        return false;
    }
    RotateBucketDay(bucket_key);
    if (m_currentMinuteKey.empty())
    {
        m_currentMinuteKey = bucket_key;
        m_currentCommitId = 0;
        m_legacyCheckpoint = false;
    }
    if (!EnsureCommitId()) { m_writeHealthy = false; return false; }
    if (!EnsureBucketTimeRange(bucket_key))
    {
        return false;
    }

    auto& bucket = m_bucketByApp[bucket_key];
    TrafficAmount total_delta{};
    bool history_dirty = false;
    bool state_dirty = false;
    bool path_dirty = false;

    for (const auto& app : apps)
    {
        const auto app_name = SanitizeTsvField(app.identity.empty() ? app.appName : L"v2:" + app.identity);
        const auto exe_path = SanitizeTsvField(app.exePath);
        if (app_name.empty())
        {
            continue;
        }
        const auto delta = MakeAmount(app.rxTotalBytes, app.txTotalBytes);
        if (!app.identity.empty())
        {
            const bool valid_time = app.sampleStart && app.sampleEnd >= app.sampleStart;
            if (valid_time && (!m_engine.cutover || app.sampleStart < m_engine.cutover))
            {
                m_engine.cutover = app.sampleStart;
                state_dirty = true;
            }
            if (valid_time)
            {
                m_currentEngine.firstEvent = !m_currentEngine.firstEvent ? app.sampleStart : (std::min)(m_currentEngine.firstEvent, app.sampleStart);
                m_currentEngine.lastEvent = (std::max)(m_currentEngine.lastEvent, app.sampleEnd);
            }
            m_currentEngine.sources |= 1u << static_cast<unsigned>(app.source);
            m_currentEngine.confidence |= 1u << static_cast<unsigned>(app.confidence);
            if (!valid_time) m_currentEngine.confidence |= 4;
            m_checkpointDirty = true;
        }

        if (delta.rxBytes != 0 || delta.txBytes != 0)
        {
            auto& stored = bucket[app_name];
            AddAmount(stored, delta);
            AddAmount(m_currentMinuteTotals[app_name], delta);
            AddAmount(total_delta, delta);
            history_dirty = true;
        }

        if (!exe_path.empty())
        {
            auto path_it = m_pathByApp.find(app_name);
            if (path_it == m_pathByApp.end())
            {
                m_pathByApp.emplace(app_name, exe_path);
                state_dirty = true;
                path_dirty = true;
            }
            else if (path_it->second != exe_path)
            {
                path_it->second = exe_path;
                state_dirty = true;
                path_dirty = true;
            }
        }

    }

    if (history_dirty)
    {
        m_checkpointDirty = true;
        InvalidateRangeCache();
        if (m_allTimeCacheValid)
        {
            AddAmount(m_cachedAllTimeTotal, total_delta);
        }
    }
    else if (path_dirty)
    {
        InvalidateRangeCache();
    }

    m_stateDirty |= state_dirty;
    Checkpoint();
    return true; // Applied to RAM even if the durable checkpoint needs a retry.
}

bool CHistoryTrafficStore::Checkpoint(bool force)
{
    if (!m_loaded) return false;
    const auto minute = GetCurrentMinuteKey();
    if (!m_currentMinuteKey.empty() && m_currentMinuteKey.compare(0, 10, minute, 0, 10) != 0)
    {
        // Publish the last minute to its daily file even if the new day is idle.
        if (!FlushCurrentMinute()) { m_writeHealthy = false; return false; }
        InvalidateRangeCache();
    }
    RotateBucketDay(minute);
    const auto now = GetTickCount64();
    bool healthy = true;
    // Leave one scheduler period before the ten-second persistence target.
    if (m_checkpointDirty && (force || m_stateDirty || m_lastCheckpointTick == 0 || now - m_lastCheckpointTick >= 9000))
    {
        healthy = SaveCheckpoint();
        if (healthy) { m_checkpointDirty = false; m_stateDirty = true; }
    }
    if (m_stateDirty && healthy)
    {
        if (SaveState())
        {
            m_stateDirty = false;
            if (m_currentMinuteKey.empty()) ClearCheckpoint();
        }
        else healthy = false;
    }
    m_writeHealthy = healthy;
    return healthy;
}

bool CHistoryTrafficStore::AppendEngineMetadata()
{
    if ((!m_currentEngine.sources && !m_currentEngine.confidence) || m_currentMinuteKey.size() != 16) return true;
    SYSTEMTIME date{};
    if (!TryParseDateKey(m_currentMinuteKey.substr(0, 10), date)) return false;
    auto path = DailyHistoryPath(m_historyDir, date);
    path.replace_extension(L".quality.tsv");
    const auto text = m_currentMinuteKey + L"\t" + std::to_wstring(m_currentEngine.firstEvent) + L"\t" +
        std::to_wstring(m_currentEngine.lastEvent) + L"\t" + std::to_wstring(m_currentEngine.sources) + L"\t" +
        std::to_wstring(m_currentEngine.confidence);
    std::error_code error;
    const bool empty = !std::filesystem::exists(path, error) || std::filesystem::file_size(path, error) == 0;
    std::ofstream output(path, std::ios::binary | std::ios::app);
    if (!output) return false;
    if (empty) WriteUtf8Line(output, L"quality\t1");
    output.put('\n'); // Separate a previous interrupted append without interpreting it as valid metadata.
    WriteUtf8Line(output, text + L"\t" + std::to_wstring(MetadataChecksum(text)));
    output.flush();
    return static_cast<bool>(output);
}

CHistoryTrafficStore::EngineMetadata CHistoryTrafficStore::GetEngineMetadata(const DateTimeRange& range) const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    if (!m_loaded) { auto failed = m_engine; failed.corrupt = true; return failed; }
    EngineMetadata result;
    result.cutover = m_engine.cutover;
    const auto selected = NormalizeRange(range);
    SYSTEMTIME date = selected.start;
    date.wHour = date.wMinute = date.wSecond = date.wMilliseconds = 0;
    const auto add = [&](const std::wstring& minute, const EngineMetadata& metadata) {
        BucketTimeRange bucket;
        if (!TryParseBucketTimeRange(minute, bucket) || !BucketIntersectsRange(bucket,
                ToFileTimeValue(selected.start), ToFileTimeValue(selected.end))) return false;
        result.sources |= metadata.sources;
        result.confidence |= metadata.confidence;
        if (metadata.firstEvent) result.firstEvent = !result.firstEvent ? metadata.firstEvent : (std::min)(result.firstEvent, metadata.firstEvent);
        result.lastEvent = (std::max)(result.lastEvent, metadata.lastEvent);
        return true;
    };
    std::set<std::wstring> minutes;
    while (ToFileTimeValue(date) <= ToFileTimeValue(selected.end))
    {
        auto path = DailyHistoryPath(m_historyDir, date);
        path.replace_extension(L".quality.tsv");
        std::ifstream input(path, std::ios::binary);
        std::wstring line;
        while (ReadUtf8Line(input, line))
        {
            if (line.empty()) continue;
            if (line == L"quality\t1") continue;
            TabReader reader(line);
            std::wstring minute, field;
            std::uint64_t values[5]{};
            bool valid = ReadTabField(reader, minute);
            for (auto& value : values) valid = valid && ReadTabField(reader, field) && TryParseUInt64(field, value);
            const auto checksum_at = line.find_last_of(L'\t');
            if (!valid || checksum_at == std::wstring::npos || values[4] != MetadataChecksum(std::wstring_view(line).substr(0, checksum_at)) ||
                values[2] > 3 || values[3] > 7 || (values[0] && values[1] < values[0]))
            {
                result.corrupt = true;
                continue;
            }
            EngineMetadata metadata;
            metadata.firstEvent = values[0]; metadata.lastEvent = values[1];
            metadata.sources = static_cast<unsigned>(values[2]); metadata.confidence = static_cast<unsigned>(values[3]);
            if (add(minute, metadata)) minutes.insert(minute); // Retries are snapshots, not additional observations.
        }
        if (!AddDays(date, 1)) break;
    }
    if ((m_currentEngine.sources || m_currentEngine.confidence) && add(m_currentMinuteKey, m_currentEngine))
    {
        minutes.insert(m_currentMinuteKey);
        result.corrupt |= m_currentEngine.corrupt;
    }
    for (const auto& app : GetRangeAppTotals(range)) if (app.identity.empty()) { result.legacy = true; break; }
    result.corrupt |= !m_rangeHealthy;
    result.minutes = minutes.size();
    return result;
}

std::vector<CHistoryTrafficStore::AppTotalEntry> CHistoryTrafficStore::GetRangeAppTotals(const DateTimeRange& range) const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    if (!m_loaded) { m_rangeHealthy = false; return {}; }
    const auto normalized = NormalizeRange(range);
    if (m_rangeCacheValid && IsSameRange(m_cachedRange, normalized))
    {
        return m_cachedRangeApps;
    }

    std::unordered_map<std::wstring, TrafficAmount> totals_by_app;
    m_rangeHealthy = true;
    SYSTEMTIME today{};
    GetLocalTime(&today);
    SYSTEMTIME cursor = normalized.start;
    SYSTEMTIME query_end_date = normalized.end;
    cursor.wHour = 0;
    cursor.wMinute = 0;
    cursor.wSecond = 0;
    cursor.wMilliseconds = 0;
    query_end_date.wHour = 0;
    query_end_date.wMinute = 0;
    query_end_date.wSecond = 0;
    query_end_date.wMilliseconds = 0;

    const auto add_current_day = [&]() {
        const auto day = FormatDateKey(today);
        const auto range_start = ToFileTimeValue(normalized.start);
        const auto range_end = ToFileTimeValue(normalized.end);
        for (const auto& bucket_entry : m_bucketByApp)
        {
            if (bucket_entry.first.compare(0, day.size(), day) != 0) continue;
            if (!EnsureBucketTimeRange(bucket_entry.first))
            {
                continue;
            }
            const auto range_it = m_bucketTimeRangeByKey.find(bucket_entry.first);
            if (range_it == m_bucketTimeRangeByKey.end() ||
                !BucketIntersectsRange(range_it->second, range_start, range_end))
            {
                continue;
            }
            for (const auto& app_entry : bucket_entry.second)
            {
                AddAmount(totals_by_app[app_entry.first], app_entry.second);
            }
        }
    };

    const auto add_summary = [&](const SummaryData& summary) {
        for (const auto& entry : summary.byId)
        {
            const auto app_it = m_appNameById.find(entry.first);
            if (app_it == m_appNameById.end())
            {
                return false;
            }
        }
        for (const auto& entry : summary.byId)
        {
            const auto app_it = m_appNameById.find(entry.first);
            AddAmount(totals_by_app[app_it->second], entry.second);
        }
        return true;
    };

    while (ToFileTimeValue(cursor) <= ToFileTimeValue(query_end_date))
    {
        if (IsSameDate(cursor, today))
        {
            add_current_day();
            m_rangeHealthy &= m_currentDayHealthy;
            break;
        }

        bool consumed = false;
        SYSTEMTIME period_start{};
        SYSTEMTIME period_end{};
        SummaryData summary{};
        const bool partial_day =
            (IsSameDate(cursor, normalized.start) &&
                (normalized.start.wHour != 0 || normalized.start.wMinute != 0)) ||
            (IsSameDate(cursor, normalized.end) &&
                (normalized.end.wHour != 23 || normalized.end.wMinute != 59));
        const auto try_summary = [&](SummaryKind kind, const SYSTEMTIME& start, const SYSTEMTIME& end, const std::filesystem::path& path) {
            if (partial_day || ToFileTimeValue(start) < ToFileTimeValue(cursor) ||
                ToFileTimeValue(end) > ToFileTimeValue(query_end_date) ||
                !IsBeforeDate(end, today))
            {
                return false;
            }
            SummaryData candidate{};
            if (!TryReadSummaryFile(path, kind, start, end, candidate) || !add_summary(candidate))
            {
                return false;
            }
            summary = std::move(candidate);
            return true;
        };

        if (cursor.wDay == 1 && (cursor.wMonth == 1 || cursor.wMonth == 4 || cursor.wMonth == 7 || cursor.wMonth == 10))
        {
            GetQuarterRange(cursor, period_start, period_end);
            consumed = try_summary(
                SummaryKind::Quarter,
                period_start,
                period_end,
                QuarterSummaryPath(m_historyDir, period_start));
        }
        if (!consumed && cursor.wDay == 1)
        {
            GetMonthRange(cursor, period_start, period_end);
            consumed = try_summary(
                SummaryKind::Month,
                period_start,
                period_end,
                MonthSummaryPath(m_historyDir, period_start));
        }
        if (!consumed)
        {
            SYSTEMTIME monday{};
            SYSTEMTIME sunday{};
            GetIsoWeek(cursor, monday, sunday);
            if (IsSameDate(cursor, monday))
            {
                consumed = try_summary(
                    SummaryKind::Week,
                    monday,
                    sunday,
                    WeekSummaryPath(m_historyDir, monday));
                if (consumed)
                {
                    period_start = monday;
                    period_end = sunday;
                }
            }
        }
        if (!consumed)
        {
            period_start = cursor;
            period_end = cursor;
            SummaryData day_summary{};
            consumed = try_summary(
                SummaryKind::Day,
                period_start,
                period_end,
                DaySummaryPath(m_historyDir, period_start));
        }

        if (consumed)
        {
            AddDays(period_end, 1);
            cursor = period_end;
            continue;
        }

        DateTimeRange day_range = normalized;
        day_range.start = cursor;
        day_range.start.wHour = 0;
        day_range.start.wMinute = 0;
        day_range.start.wSecond = 0;
        day_range.start.wMilliseconds = 0;
        day_range.end = cursor;
        day_range.end.wHour = 23;
        day_range.end.wMinute = 59;
        day_range.end.wSecond = 0;
        day_range.end.wMilliseconds = 0;
        if (IsSameDate(cursor, normalized.start))
        {
            day_range.start = normalized.start;
        }
        if (IsSameDate(cursor, normalized.end))
        {
            day_range.end = normalized.end;
        }
        const auto day_path = DailyHistoryPath(m_historyDir, cursor).wstring();
        if (!AddMinuteFileTotals(day_path, day_range, totals_by_app))
        {
            const auto tmh_path = MonthDirectory(m_historyDir, cursor.wYear, cursor.wMonth) /
                (FormatDateKey(cursor).substr(0, 7) + L".tmh");
            if (std::filesystem::exists(tmh_path))
            {
                if (!AddTmhRangeTotals(tmh_path, day_range.start, day_range.end, totals_by_app)) m_rangeHealthy = false;
            }
            else if (std::filesystem::exists(day_path)) m_rangeHealthy = false;
        }
        AddDays(cursor, 1);
    }

    std::vector<AppTotalEntry> result;
    result.reserve(totals_by_app.size());
    TrafficAmount total{};
    for (const auto& entry : totals_by_app)
    {
        AppTotalEntry item{};
        item.appName = entry.first;
        const auto path_it = m_pathByApp.find(entry.first);
        if (path_it != m_pathByApp.end())
        {
            item.exePath = path_it->second;
        }
        if (entry.first.rfind(L"v2:", 0) == 0)
        {
            item.identity = entry.first.substr(3);
            if (item.exePath.empty() && item.identity.rfind(L"path:", 0) == 0) item.exePath = item.identity.substr(5);
            item.appName = DisplayAppName(entry.first, item.exePath);
        }
        item.rxTotalBytes = entry.second.rxBytes;
        item.txTotalBytes = entry.second.txBytes;
        AddAmount(total, entry.second);
        result.push_back(item);
    }
    m_cachedRange = normalized;
    m_historyReadHealthy &= m_rangeHealthy;
    m_cachedRangeApps = result;
    m_cachedRangeTotal = total;
    m_rangeCacheValid = m_rangeHealthy;
    return result;
}

CHistoryTrafficStore::TrafficAmount CHistoryTrafficStore::GetRangeTotal(const DateTimeRange& range) const
{
    const auto normalized = NormalizeRange(range);
    if (!m_rangeCacheValid || !IsSameRange(m_cachedRange, normalized))
    {
        static_cast<void>(GetRangeAppTotals(normalized));
    }
    return m_cachedRangeTotal;
}

CHistoryTrafficStore::TrafficAmount CHistoryTrafficStore::GetAllTimeTotal() const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    if (!m_loaded) return m_cachedAllTimeTotal;
    if (m_allTimeCacheValid)
    {
        return m_cachedAllTimeTotal;
    }

    TrafficAmount total{};
    for (const auto& bucket_entry : m_bucketByApp)
    {
        for (const auto& app_entry : bucket_entry.second)
        {
            AddAmount(total, app_entry.second);
        }
    }
    m_cachedAllTimeTotal = total;
    m_allTimeCacheValid = true;
    return total;
}

bool CHistoryTrafficStore::ExportRange(
    const DateTimeRange& range,
    const std::wstring& output_path,
    std::wstring& error_message) const
{
    error_message.clear();
    if (output_path.empty())
    {
        error_message = L"No output file was selected.";
        return false;
    }

    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    if (!m_loaded) { error_message = L"History append recovery is pending."; return false; }
    if (Utils::IsProtectedHistoryPath(m_baseDir, output_path))
    {
        error_message = L"History data and checkpoints cannot be overwritten by an export.";
        return false;
    }
    const auto normalized = NormalizeRange(range);
    const auto target = std::filesystem::path(output_path);
    const auto temporary = std::filesystem::path(output_path + L".tmp");
    std::error_code filesystem_error;
    if (!target.parent_path().empty())
    {
        std::filesystem::create_directories(target.parent_path(), filesystem_error);
    }
    std::filesystem::remove(temporary, filesystem_error);

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        error_message = L"The selected output file could not be opened.";
        return false;
    }

    const bool multiple_days = !IsSameDate(normalized.start, normalized.end);
    std::wstring current_date;
    std::wstring current_bucket;
    bool wrote_record = false;
    bool write_failed = false;
    const auto write_record = [&](const std::wstring& bucket_key,
                                  const std::wstring& app_name,
                                  const TrafficAmount& amount) {
        if (bucket_key.size() != 16 || app_name.empty())
        {
            return false;
        }
        const auto date_key = bucket_key.substr(0, 10);
        const auto time_key = bucket_key.substr(11, 5);
        if (multiple_days && date_key != current_date)
        {
            std::wstring date_line;
            if (!current_date.empty())
            {
                date_line += L'\n';
            }
            date_line += date_key + L"\n";
            const auto utf8_date_line = WideToUtf8(date_line);
            output.write(utf8_date_line.data(), static_cast<std::streamsize>(utf8_date_line.size()));
            current_date = date_key;
            current_bucket.clear();
        }
        if (bucket_key != current_bucket)
        {
            const auto utf8_header = WideToUtf8(time_key + L"\tUpload\tDownload\n");
            output.write(utf8_header.data(), static_cast<std::streamsize>(utf8_header.size()));
            current_bucket = bucket_key;
        }
        const auto path_it = m_pathByApp.find(app_name);
        const auto utf8_line = WideToUtf8(
            DisplayAppName(app_name, path_it != m_pathByApp.end() ? path_it->second : std::wstring{}) +
            L"\t" + std::to_wstring(amount.txBytes) + L"\t" + std::to_wstring(amount.rxBytes) + L"\n");
        output.write(utf8_line.data(), static_cast<std::streamsize>(utf8_line.size()));
        wrote_record = static_cast<bool>(output);
        return wrote_record;
    };

    SYSTEMTIME today{};
    GetLocalTime(&today);
    SYSTEMTIME cursor = normalized.start;
    SYSTEMTIME end_date = normalized.end;
    cursor.wHour = 0;
    cursor.wMinute = 0;
    cursor.wSecond = 0;
    cursor.wMilliseconds = 0;
    end_date.wHour = 0;
    end_date.wMinute = 0;
    end_date.wSecond = 0;
    end_date.wMilliseconds = 0;

    while (ToFileTimeValue(cursor) <= ToFileTimeValue(end_date))
    {
        DateTimeRange day_range = normalized;
        day_range.start = cursor;
        day_range.start.wHour = 0;
        day_range.start.wMinute = 0;
        day_range.start.wSecond = 0;
        day_range.start.wMilliseconds = 0;
        day_range.end = cursor;
        day_range.end.wHour = 23;
        day_range.end.wMinute = 59;
        day_range.end.wSecond = 0;
        day_range.end.wMilliseconds = 0;
        if (IsSameDate(cursor, normalized.start))
        {
            day_range.start = normalized.start;
        }
        if (IsSameDate(cursor, normalized.end))
        {
            day_range.end = normalized.end;
        }

        const auto start_value = ToFileTimeValue(day_range.start);
        const auto end_value = ToFileTimeValue(day_range.end);
        if (IsSameDate(cursor, today))
        {
            std::map<std::wstring, std::vector<std::pair<std::wstring, TrafficAmount>>> current_records;
            for (const auto& bucket_entry : m_bucketByApp)
            {
                if (!EnsureBucketTimeRange(bucket_entry.first))
                {
                    continue;
                }
                const auto range_it = m_bucketTimeRangeByKey.find(bucket_entry.first);
                if (range_it == m_bucketTimeRangeByKey.end() ||
                    !BucketIntersectsRange(range_it->second, start_value, end_value))
                {
                    continue;
                }
                auto& records = current_records[bucket_entry.first];
                for (const auto& app_entry : bucket_entry.second)
                {
                    records.emplace_back(app_entry.first, app_entry.second);
                }
            }
            for (auto& bucket_entry : current_records)
            {
                std::sort(bucket_entry.second.begin(), bucket_entry.second.end(), [](const auto& left, const auto& right) {
                    return left.first < right.first;
                });
                for (const auto& app_entry : bucket_entry.second)
                {
                    if (!write_record(bucket_entry.first, app_entry.first, app_entry.second))
                    {
                        write_failed = true;
                        break;
                    }
                }
                if (write_failed)
                {
                    break;
                }
            }
        }
        else
        {
            const auto daily_path = DailyHistoryPath(m_historyDir, cursor);
            if (std::filesystem::exists(daily_path))
            {
                std::ifstream input(daily_path, std::ios::binary);
                if (!input.is_open())
                {
                    error_message = L"A daily history file could not be opened: " + daily_path.wstring();
                    write_failed = true;
                }
                else
                {
                    std::wstring line;
                    std::wstring current_time_key;
                    const auto date_key = FormatDateKey(cursor);
                    std::wstring last_bucket;
                    bool in_range{};
                    while (!write_failed && ReadUtf8Line(input, line))
                    {
                        std::wstring bucket_key;
                        std::wstring app_name;
                        TrafficAmount amount{};
                        if (!TryReadDailyHistoryLine(date_key, line, m_appNameById, current_time_key, bucket_key, app_name, amount))
                        {
                            error_message = L"A daily history file is invalid: " + daily_path.wstring();
                            write_failed = true;
                            break;
                        }
                        if (bucket_key != last_bucket)
                        {
                            BucketTimeRange bounds{};
                            if (!TryParseBucketTimeRange(bucket_key, bounds))
                            {
                                write_failed = true;
                                break;
                            }
                            last_bucket = bucket_key;
                            in_range = BucketIntersectsRange(bounds, start_value, end_value);
                        }
                        if (in_range && !write_record(bucket_key, app_name, amount))
                        {
                            write_failed = true;
                        }
                    }
                    if (!input.eof() || input.bad()) write_failed = true;
                }
            }
            else
            {
                const auto tmh_path = MonthDirectory(m_historyDir, cursor.wYear, cursor.wMonth) /
                    (FormatDateKey(cursor).substr(0, 7) + L".tmh");
                if (std::filesystem::exists(tmh_path) &&
                    !StreamTmhRange(tmh_path, day_range.start, day_range.end,
                        [&](const SYSTEMTIME& minute, const std::wstring& app_name, const TrafficAmount& amount) {
                            return write_record(Utils::FormatDateTime(minute), app_name, amount);
                        }))
                {
                    error_message = L"An archived history file is invalid: " + tmh_path.wstring();
                    write_failed = true;
                }
            }
        }
        if (write_failed)
        {
            break;
        }
        if (!AddDays(cursor, 1))
        {
            break;
        }
    }
    if (write_failed)
    {
        output.close();
        std::filesystem::remove(temporary, filesystem_error);
        if (error_message.empty())
        {
            error_message = L"Traffic history could not be written to the selected file.";
        }
        return false;
    }
    if (!wrote_record)
    {
        output.close();
        std::filesystem::remove(temporary, filesystem_error);
        error_message = L"No traffic history exists in the selected range.";
        return false;
    }
    output.flush();
    output.close();
    if (!output)
    {
        std::filesystem::remove(temporary, filesystem_error);
        error_message = L"Traffic history could not be written to the selected file.";
        return false;
    }
    if (MoveFileExW(
            temporary.c_str(),
            target.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE)
    {
        const auto system_error = GetLastError();
        std::filesystem::remove(temporary, filesystem_error);
        error_message = L"The exported file could not be finalized (Windows error " +
            std::to_wstring(system_error) + L").";
        return false;
    }
    return true;
}

CHistoryTrafficStore::DateTimeRange CHistoryTrafficStore::GetPreferredRange() const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    return m_preferredRange;
}

void CHistoryTrafficStore::SetPreferredRange(const DateTimeRange& range)
{
    EnsureLoaded();
    if (!m_loaded) return;
    const auto normalized = NormalizeRange(range);
    if (IsSameRange(m_preferredRange, normalized))
    {
        return;
    }

    m_preferredRange = normalized;
    m_stateDirty = true;
    Checkpoint(true);
}

CHistoryTrafficStore::DisplayLanguage CHistoryTrafficStore::GetPreferredLanguage() const
{
    return GetDisplayOptions().language;
}

void CHistoryTrafficStore::SetPreferredLanguage(DisplayLanguage language)
{
    auto options = GetDisplayOptions();
    options.language = language;
    SetDisplayOptions(options);
}

CHistoryTrafficStore::DisplayOptions CHistoryTrafficStore::GetDisplayOptions() const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    return m_displayOptions;
}

bool CHistoryTrafficStore::SetDisplayOptions(const DisplayOptions& options)
{
    EnsureLoaded();
    if (!m_loaded || options.rows < kMinTooltipRows || options.rows > kMaxTooltipRows ||
        options.widgetTransparency < 0 || options.widgetTransparency > kMaxWidgetTransparency) return false;
    if (m_displayOptions == options) return true;

    const auto previous = m_displayOptions;
    m_displayOptions = options;
    m_stateDirty = true;
    if (Checkpoint(true)) return true;
    m_displayOptions = previous;
    m_stateDirty = true;
    return false;
}

CHistoryTrafficStore::WindowPlacement CHistoryTrafficStore::GetSavedPlacement(bool widget) const
{
    const_cast<CHistoryTrafficStore*>(this)->EnsureLoaded();
    return m_savedPlacements[widget];
}

void CHistoryTrafficStore::SetSavedPlacement(bool widget, const WindowPlacement& placement)
{
    EnsureLoaded();
    if (!m_loaded || IsRectEmpty(&placement.normal)) return;
    auto& stored = m_savedPlacements[widget];
    if (EqualRect(&stored.normal, &placement.normal) && stored.flags == placement.flags &&
        stored.quickRange == placement.quickRange) return;
    stored = placement;
    m_stateDirty = true;
    Checkpoint(true);
}

void CHistoryTrafficStore::ImportWindowPlacements()
{
    const auto path = m_baseDir + L"\\traffic_ui.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    WindowPlacement detail{};
    POINT widget{};
    const bool has_detail = GetPrivateProfileStructW(L"Layout", L"Details", &detail, sizeof(detail), path.c_str()) &&
        !IsRectEmpty(&detail.normal);
    const bool has_widget = GetPrivateProfileStructW(L"Layout", L"Widget", &widget, sizeof(widget), path.c_str()) &&
        widget.x < LONG_MAX && widget.y < LONG_MAX;
    if (!has_detail && !has_widget) return;
    if (has_detail && IsRectEmpty(&m_savedPlacements[0].normal))
    {
        m_savedPlacements[0] = detail;
        m_stateDirty = true;
    }
    if (has_widget && IsRectEmpty(&m_savedPlacements[1].normal))
    {
        m_savedPlacements[1].normal = { widget.x, widget.y, widget.x + 1, widget.y + 1 };
        m_stateDirty = true;
    }
    if (Checkpoint(true)) DeleteFileW(path.c_str());
}

bool CHistoryTrafficStore::RequiresAppDictionary() const
{
    std::error_code error;
    if (std::filesystem::exists(m_appDictionaryPath, error) || error) return true;
    if (!std::filesystem::exists(m_historyDir, error)) return static_cast<bool>(error);
    for (auto it = std::filesystem::recursive_directory_iterator(m_historyDir, error);
        !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
    {
        if (!it->is_regular_file(error)) continue;
        const auto name = it->path().filename().wstring();
        const auto extension = it->path().extension();
        if (extension == L".tmh" || name == L"append.pending") return true;
        if (name.find(L".quality.tsv") != std::wstring::npos) continue;
        if (extension != L".tsv" && name != L"current.tmp") continue;
        SYSTEMTIME date{};
        if (TryParseDateKey(it->path().stem().wstring(), date) && it->file_size(error)) return true;
        std::ifstream input(it->path(), std::ios::binary);
        std::wstring line;
        while (ReadUtf8Line(input, line))
            if (line.rfind(L"entry\t", 0) == 0 || line.rfind(L"app\t", 0) == 0) return true;
        if (!input.eof()) return true;
    }
    return static_cast<bool>(error);
}

void CHistoryTrafficStore::EnsureLoaded()
{
    if (m_loaded)
    {
        return;
    }

    if (m_baseDir.empty())
    {
        Initialize(Utils::GetHistoryDirectory());
    }

    if (!LoadState()) { m_writeHealthy = false; return; }
    if (!LoadAppDictionary() && RequiresAppDictionary())
    {
        m_writeHealthy = m_historyReadHealthy = m_rangeHealthy = false;
        return;
    }
    m_historyReadHealthy = m_writeHealthy = true;
    if (!RecoverAppend()) { m_writeHealthy = false; return; }
    EnsureCompletedSummaries();
    Load();
    m_loaded = !m_checkpointBlocked;
    if (!m_loaded) m_writeHealthy = false;
    else ImportWindowPlacements();
}

bool CHistoryTrafficStore::EnsureCompletedSummaries()
{
    if (m_historyDir.empty() || !std::filesystem::exists(m_historyDir))
    {
        return true;
    }

    SYSTEMTIME today{};
    GetLocalTime(&today);
    today.wHour = 0;
    today.wMinute = 0;
    today.wSecond = 0;
    today.wMilliseconds = 0;

    std::vector<std::pair<std::filesystem::path, SYSTEMTIME>> daily_files;
    std::set<unsigned int> history_years;
    std::error_code error;
    for (const auto& year_entry : std::filesystem::directory_iterator(m_historyDir, error))
    {
        if (error || !year_entry.is_directory())
        {
            continue;
        }
        const auto year_name = year_entry.path().filename().wstring();
        std::uint64_t year_value = 0;
        if (!TryParseUInt64(year_name, year_value) || year_value < 1601 || year_value > 9999)
        {
            continue;
        }
        history_years.insert(static_cast<unsigned int>(year_value));
        for (const auto& month_entry : std::filesystem::directory_iterator(year_entry.path(), error))
        {
            if (error || !month_entry.is_directory())
            {
                continue;
            }
            const auto month_name = month_entry.path().filename().wstring();
            std::uint64_t month_value = 0;
            if (!TryParseUInt64(month_name, month_value) || month_value < 1 || month_value > 12)
            {
                continue;
            }
            for (const auto& file_entry : std::filesystem::directory_iterator(month_entry.path(), error))
            {
                if (error || !file_entry.is_regular_file())
                {
                    continue;
                }
                if (file_entry.path().extension() != L".tsv")
                {
                    continue;
                }
                SYSTEMTIME date{};
                if (!TryParseDateKey(file_entry.path().stem().wstring(), date) || IsCurrentDate(date))
                {
                    continue;
                }
                daily_files.emplace_back(file_entry.path(), date);
            }
        }
    }

    const auto build_day_summary = [&](const std::filesystem::path& path, const SYSTEMTIME& date, SummaryData& summary, std::uint64_t& source_count) {
        summary = {};
        source_count = 0;
        std::ifstream input(path, std::ios::binary);
        if (!input.is_open())
        {
            return false;
        }
        const auto date_key = FormatDateKey(date);
        std::wstring line;
        std::wstring current_time_key;
        while (ReadUtf8Line(input, line))
        {
            std::wstring bucket_key;
            std::wstring app_name;
            TrafficAmount amount{};
            if (!TryReadDailyHistoryLine(date_key, line, m_appNameById, current_time_key, bucket_key, app_name, amount))
            {
                return false;
            }
            const auto app_it = m_appIdByName.find(app_name);
            if (app_it == m_appIdByName.end())
            {
                return false;
            }
            AddAmount(summary.byId[app_it->second], amount);
            AddAmount(summary.total, amount);
            ++source_count;
        }
        if (!input.eof())
        {
            return false;
        }
        if (source_count == 0)
        {
            source_count = 1;
        }
        return true;
    };

    for (const auto& daily : daily_files)
    {
        SummaryData existing{};
        const auto source_generation = GetSourceGeneration(daily.first);
        if (TryReadSummaryFile(DaySummaryPath(m_historyDir, daily.second), SummaryKind::Day, daily.second, daily.second, existing) &&
            existing.sourceGeneration == source_generation)
        {
            continue;
        }
        SummaryData summary{};
        std::uint64_t source_count = 0;
        if (build_day_summary(daily.first, daily.second, summary, source_count))
        {
            WriteSummaryFileAtomic(
                DaySummaryPath(m_historyDir, daily.second),
                SummaryKind::Day,
                daily.second,
                daily.second,
                source_count,
                source_generation,
                summary);
        }
    }

    const auto combine = [](SummaryData& target, const SummaryData& source) {
        for (const auto& entry : source.byId)
        {
            AddAmount(target.byId[entry.first], entry.second);
        }
        AddAmount(target.total, source.total);
        target.sourceGeneration ^= source.sourceGeneration + 0x9e3779b97f4a7c15ULL +
            (target.sourceGeneration << 6) + (target.sourceGeneration >> 2);
    };

    const auto read_day_summary = [&](const SYSTEMTIME& date, SummaryData& summary) {
        return TryReadSummaryFile(
            DaySummaryPath(m_historyDir, date),
            SummaryKind::Day,
            date,
            date,
            summary);
    };

    std::set<std::wstring> seen_weeks;
    std::set<std::wstring> seen_months;
    for (const auto& daily : daily_files)
    {
        SYSTEMTIME month_start{};
        SYSTEMTIME month_end{};
        GetMonthRange(daily.second, month_start, month_end);
        if (IsBeforeDate(month_end, today) && seen_months.insert(FormatDateKey(month_start).substr(0, 7)).second)
        {
            SummaryData month_summary{};
            bool complete = true;
            std::uint64_t source_count = 0;
            SYSTEMTIME date = month_start;
            while (ToFileTimeValue(date) <= ToFileTimeValue(month_end))
            {
                SummaryData day_summary{};
                if (!read_day_summary(date, day_summary))
                {
                    complete = false;
                    break;
                }
                combine(month_summary, day_summary);
                ++source_count;
                AddDays(date, 1);
            }
            const auto summary_path = MonthSummaryPath(m_historyDir, month_start);
            SummaryData existing{};
            if (TryReadSummaryFile(summary_path, SummaryKind::Month, month_start, month_end, existing) &&
                existing.sourceCount == source_count &&
                existing.sourceGeneration == month_summary.sourceGeneration)
            {
                continue;
            }
            if (complete)
            {
                WriteSummaryFileAtomic(
                    summary_path,
                    SummaryKind::Month,
                    month_start,
                    month_end,
                    source_count,
                    month_summary.sourceGeneration,
                    month_summary);
            }
        }

        SYSTEMTIME monday{};
        SYSTEMTIME sunday{};
        GetIsoWeek(daily.second, monday, sunday);
        const auto week_key = FormatDateKey(monday);
        if (IsBeforeDate(sunday, today) && seen_weeks.insert(week_key).second)
        {
            SummaryData week_summary{};
            bool complete = true;
            std::uint64_t source_count = 0;
            SYSTEMTIME date = monday;
            while (ToFileTimeValue(date) <= ToFileTimeValue(sunday))
            {
                SummaryData day_summary{};
                if (!read_day_summary(date, day_summary))
                {
                    complete = false;
                    break;
                }
                combine(week_summary, day_summary);
                ++source_count;
                AddDays(date, 1);
            }
            const auto summary_path = WeekSummaryPath(m_historyDir, monday);
            SummaryData existing{};
            if (TryReadSummaryFile(summary_path, SummaryKind::Week, monday, sunday, existing) &&
                existing.sourceCount == source_count &&
                existing.sourceGeneration == week_summary.sourceGeneration)
            {
                continue;
            }
            if (complete)
            {
                WriteSummaryFileAtomic(
                    summary_path,
                    SummaryKind::Week,
                    monday,
                    sunday,
                    source_count,
                    week_summary.sourceGeneration,
                    week_summary);
            }
        }
    }

    for (const auto year : history_years)
    {
        for (unsigned short month = 1; month <= 12; month = static_cast<unsigned short>(month + 3))
        {
            SYSTEMTIME quarter_start{};
            quarter_start.wYear = static_cast<WORD>(year);
            quarter_start.wMonth = month;
            quarter_start.wDay = 1;
            SYSTEMTIME quarter_end{};
            const SYSTEMTIME quarter_date = quarter_start;
            GetQuarterRange(quarter_date, quarter_start, quarter_end);
            if (!IsBeforeDate(quarter_end, today))
            {
                continue;
            }
            SummaryData quarter_summary{};
            bool complete = true;
            std::uint64_t source_count = 0;
            for (unsigned short child_month = month; child_month <= month + 2; ++child_month)
            {
                SYSTEMTIME month_date{};
                month_date.wYear = static_cast<WORD>(year);
                month_date.wMonth = child_month;
                month_date.wDay = 1;
                SYSTEMTIME month_end{};
                GetMonthRange(month_date, month_date, month_end);
                SummaryData month_summary{};
                if (!TryReadSummaryFile(
                        MonthSummaryPath(m_historyDir, month_date),
                        SummaryKind::Month,
                        month_date,
                        month_end,
                        month_summary))
                {
                    complete = false;
                    break;
                }
                combine(quarter_summary, month_summary);
                ++source_count;
            }
            const auto summary_path = QuarterSummaryPath(m_historyDir, quarter_start);
            SummaryData existing{};
            if (TryReadSummaryFile(summary_path, SummaryKind::Quarter, quarter_start, quarter_end, existing) &&
                existing.sourceCount == source_count &&
                existing.sourceGeneration == quarter_summary.sourceGeneration)
            {
                continue;
            }
            if (complete)
            {
                WriteSummaryFileAtomic(
                    summary_path,
                    SummaryKind::Quarter,
                    quarter_start,
                    quarter_end,
                    source_count,
                    quarter_summary.sourceGeneration,
                    quarter_summary);
            }
        }
    }
    return true;
}

CHistoryTrafficStore::TrafficAmount CHistoryTrafficStore::LoadBucketDay(const SYSTEMTIME& date)
{
    m_bucketDay = FormatDateKey(date);
    m_bucketByApp.clear();
    m_bucketTimeRangeByKey.clear();
    InvalidateRangeCache();
    TrafficAmount loaded_total{};
    m_currentDayHealthy = true;
    LoadHistoryFile(DailyHistoryPath(m_historyDir, date).wstring(), loaded_total);
    return loaded_total;
}

void CHistoryTrafficStore::RotateBucketDay(const std::wstring& minute)
{
    // The preceding minute is durable before rotation. Reload on clock rollback too.
    if (minute.compare(0, 10, m_bucketDay) == 0) return;
    SYSTEMTIME date{};
    if (TryParseDateKey(minute.substr(0, 10), date)) LoadBucketDay(date);
}

void CHistoryTrafficStore::Load()
{
    SYSTEMTIME today{};
    GetLocalTime(&today);
    const auto loaded_total = LoadBucketDay(today);
    if (!m_hasPersistedAllTime)
    {
        m_cachedAllTimeTotal = loaded_total;
        m_allTimeCacheValid = true;
    }
    LoadCheckpoint();
    if (m_checkpointReadFailed) { m_checkpointBlocked = true; return; }
    std::wstring committed_minute;
    std::uint64_t committed_id{};
    const bool bad_marker = std::filesystem::exists(m_checkpointCommitPath) &&
        !ReadCommittedMinute(m_checkpointCommitPath, committed_minute, &committed_id);
    const bool missing_pending = m_statePendingCommit > committed_id && m_currentCommitId < m_statePendingCommit;
    if (m_checkpointBlocked || bad_marker || missing_pending)
    {
        // Retire the cumulative cache first: it may include the rejected pending
        // bytes. Never replay a checkpoint when its commit identity is unknown.
        if (!Utils::QuarantineHistoryFile(m_stateFilePath) ||
            !Utils::QuarantineHistoryFile(m_checkpointFilePath) ||
            (bad_marker && !Utils::QuarantineHistoryFile(m_checkpointCommitPath)))
        { m_checkpointBlocked = true; return; }
        m_currentMinuteKey.clear();
        m_currentMinuteTotals.clear();
        m_currentCommitId = 0;
        m_currentEngine = {};
        m_checkpointBlocked = m_legacyCheckpoint = false;
        m_hasPersistedAllTime = false;
        m_cachedAllTimeTotal = {};
    }

    // Older builds could remove the committed checkpoint before publishing state.
    const bool stale_state = m_statePendingCommit && m_statePendingCommit <= committed_id && !m_currentCommitId;
    if (!m_hasPersistedAllTime || m_allTimeRecoveryFormat < kCurrentAllTimeRecoveryFormat || stale_state)
    {
        const auto stored_total = CalculateStoredHistoryTotal();
        m_cachedAllTimeTotal.rxBytes = (std::max)(m_cachedAllTimeTotal.rxBytes, stored_total.rxBytes);
        m_cachedAllTimeTotal.txBytes = (std::max)(m_cachedAllTimeTotal.txBytes, stored_total.txBytes);
        m_allTimeCacheValid = true;
        m_hasPersistedAllTime = true;
        m_allTimeRecoveryFormat = m_historyReadHealthy ? kCurrentAllTimeRecoveryFormat : 0;
        if (!SaveState())
        {
            m_stateDirty = true;
            m_writeHealthy = false;
            LogHistoryIoFailure(L"RepairAllTime", m_stateFilePath, GetLastError());
        }
    }
}

CHistoryTrafficStore::TrafficAmount CHistoryTrafficStore::CalculateStoredHistoryTotal() const
{
    TrafficAmount total{};
    if (m_historyDir.empty() || !std::filesystem::exists(m_historyDir))
    {
        return total;
    }

    SYSTEMTIME today{};
    GetLocalTime(&today);
    today.wHour = 0;
    today.wMinute = 0;
    today.wSecond = 0;
    today.wMilliseconds = 0;
    const auto today_key = FormatDateKey(today);

    // The in-memory buckets contain today's committed file plus any pending checkpoint.
    for (const auto& bucket_entry : m_bucketByApp)
    {
        if (bucket_entry.first.size() < 10 || bucket_entry.first.compare(0, 10, today_key) != 0)
        {
            continue;
        }
        for (const auto& app_entry : bucket_entry.second)
        {
            AddAmount(total, app_entry.second);
        }
    }

    std::error_code error;
    for (const auto& year_entry : std::filesystem::directory_iterator(m_historyDir, error))
    {
        if (error || !year_entry.is_directory())
        {
            continue;
        }
        std::uint64_t year = 0;
        const auto year_name = year_entry.path().filename().wstring();
        if (!TryParseUInt64(year_name, year) || year < 1601 || year > 9999)
        {
            continue;
        }

        for (const auto& month_entry : std::filesystem::directory_iterator(year_entry.path(), error))
        {
            if (error || !month_entry.is_directory())
            {
                continue;
            }
            std::uint64_t month = 0;
            const auto month_name = month_entry.path().filename().wstring();
            if (!TryParseUInt64(month_name, month) || month < 1 || month > 12)
            {
                continue;
            }

            std::set<std::uint8_t> archived_days;
            for (const auto& file_entry : std::filesystem::directory_iterator(month_entry.path(), error))
            {
                if (error || !file_entry.is_regular_file() || file_entry.path().extension() != L".tmh")
                {
                    continue;
                }
                TmhMetadata metadata{};
                if (!TryReadTmhMetadata(file_entry.path(), metadata) ||
                    metadata.year != year || metadata.month != month)
                {
                    m_historyReadHealthy = false;
                    continue;
                }
                for (const auto& day : metadata.days)
                {
                    if (archived_days.insert(day.day).second)
                    {
                        total.rxBytes += day.rxTotal;
                        total.txBytes += day.txTotal;
                    }
                }
            }

            for (const auto& file_entry : std::filesystem::directory_iterator(month_entry.path(), error))
            {
                if (error || !file_entry.is_regular_file() || file_entry.path().extension() != L".tsv")
                {
                    continue;
                }
                const auto date_key = file_entry.path().stem().wstring();
                if (date_key.size() != 10)
                {
                    continue;
                }
                SYSTEMTIME date{};
                if (!TryParseDateKey(date_key, date) || IsSameDate(date, today) ||
                    archived_days.find(static_cast<std::uint8_t>(date.wDay)) != archived_days.end())
                {
                    continue;
                }

                SummaryData summary{};
                const auto summary_path = DaySummaryPath(m_historyDir, date);
                if (TryReadSummaryFile(summary_path, SummaryKind::Day, date, date, summary) &&
                    summary.sourceGeneration == GetSourceGeneration(file_entry.path()))
                {
                    AddAmount(total, summary.total);
                    continue;
                }

                std::ifstream input(file_entry.path(), std::ios::binary);
                if (!input.is_open())
                {
                    m_historyReadHealthy = false;
                    continue;
                }
                TrafficAmount day_total{};
                bool valid = true;
                std::wstring line;
                std::wstring current_time_key;
                while (ReadUtf8Line(input, line))
                {
                    if (line.empty()) continue;
                    std::wstring bucket_key;
                    std::wstring app_name;
                    TrafficAmount amount{};
                    if (!TryReadDailyHistoryLine(
                            date_key,
                            line,
                            m_appNameById,
                            current_time_key,
                            bucket_key,
                            app_name,
                            amount))
                    {
                        valid = false;
                        break;
                    }
                    AddAmount(day_total, amount);
                }
                if (valid && input.eof())
                {
                    AddAmount(total, day_total);
                }
                else m_historyReadHealthy = false;
            }
        }
    }
    return total;
}

bool CHistoryTrafficStore::LoadAppDictionary()
{
    m_appIdByName.clear();
    m_appNameById.clear();
    m_nextAppId = 1;
    if (m_appDictionaryPath.empty() || !std::filesystem::exists(m_appDictionaryPath))
    {
        return false;
    }

    std::ifstream input(std::filesystem::path(m_appDictionaryPath), std::ios::binary);
    bool has_current_version = false;
    std::string line;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line.empty())
        {
            continue;
        }
        if (line == "version\t4")
        {
            has_current_version = true;
            continue;
        }
        if (line.rfind("version\t", 0) == 0)
        {
            return false;
        }
        const auto first_tab = line.find('\t');
        const auto second_tab = first_tab == std::string::npos ? std::string::npos : line.find('\t', first_tab + 1);
        if (first_tab == std::string::npos || second_tab == std::string::npos || line.substr(0, first_tab) != "app")
        {
            return false;
        }
        const auto id_text = line.substr(first_tab + 1, second_tab - first_tab - 1);
        std::uint64_t app_id = 0;
        const auto id_wide = Utf8ToWide(id_text);
        auto app_name = Utf8ToWide(line.substr(second_tab + 1));
        if (!TryParseStoredAppId(id_wide, app_id) || app_name.empty() ||
            m_appNameById.find(app_id) != m_appNameById.end() ||
            m_appIdByName.find(app_name) != m_appIdByName.end())
        {
            return false;
        }
        m_appIdByName.emplace(app_name, app_id);
        m_appNameById.emplace(app_id, std::move(app_name));
        if (app_id >= m_nextAppId)
        {
            m_nextAppId = app_id + 1;
        }
    }
    return has_current_version && (static_cast<bool>(input) || input.eof());
}

bool CHistoryTrafficStore::SaveAppDictionary() const
{
    if (m_appDictionaryPath.empty())
    {
        return false;
    }
    std::filesystem::create_directories(std::filesystem::path(m_historyDir));
    const auto temporary = std::filesystem::path(m_appDictionaryPath + L".new");
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        return false;
    }
    output << "version\t4\n";
    std::vector<std::pair<std::uint64_t, std::wstring>> entries;
    entries.reserve(m_appNameById.size());
    for (const auto& entry : m_appNameById)
    {
        entries.emplace_back(entry.first, entry.second);
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    for (const auto& entry : entries)
    {
        const auto utf8_name = WideToUtf8(entry.second);
        if (utf8_name.empty())
        {
            return false;
        }
        output << "app\t" << WideToUtf8(FormatStoredAppId(entry.first)) << '\t' << utf8_name << '\n';
    }
    return FinishAtomicFile(output, temporary, m_appDictionaryPath);
}

std::uint64_t CHistoryTrafficStore::EnsureAppId(const std::wstring& app_name)
{
    const auto found = m_appIdByName.find(app_name);
    if (found != m_appIdByName.end())
    {
        return found->second;
    }
    if (app_name.empty() || m_nextAppId == kInvalidAppId)
    {
        return kInvalidAppId;
    }
    const auto app_id = m_nextAppId++;
    m_appIdByName.emplace(app_name, app_id);
    m_appNameById.emplace(app_id, app_name);
    if (!SaveAppDictionary())
    {
        m_appIdByName.erase(app_name);
        m_appNameById.erase(app_id);
        m_nextAppId = app_id;
        return kInvalidAppId;
    }
    return app_id;
}

void CHistoryTrafficStore::LoadHistoryFile(const std::wstring& path, TrafficAmount& loaded_total)
{
    if (path.empty() || !std::filesystem::exists(path))
    {
        return;
    }

    const auto date_key = std::filesystem::path(path).stem().wstring();
    SYSTEMTIME day_start{};
    SYSTEMTIME day_end{};
    if (!TryParseBucketKey(date_key, day_start, day_end))
    {
        return;
    }

    std::ifstream input{ std::filesystem::path(path), std::ios::binary };
    std::wstring line;
    std::wstring current_time_key;
    while (ReadUtf8Line(input, line))
    {
        if (line.empty()) continue;
        std::wstring bucket_key;
        std::wstring app_name;
        TrafficAmount amount{};
        if (!TryReadDailyHistoryLine(date_key, line, m_appNameById, current_time_key, bucket_key, app_name, amount) ||
            !EnsureBucketTimeRange(bucket_key))
        {
            m_currentDayHealthy = false;
            continue;
        }

        auto& entry = m_bucketByApp[bucket_key][app_name];
        AddAmount(entry, amount);
        AddAmount(loaded_total, amount);
    }
    m_currentDayHealthy &= input.eof();
    m_historyReadHealthy &= m_currentDayHealthy;
}

bool CHistoryTrafficStore::AddMinuteFileTotals(
    const std::wstring& path,
    const DateTimeRange& range,
    std::unordered_map<std::wstring, TrafficAmount>& totals_by_app) const
{
    if (path.empty() || !std::filesystem::exists(path))
    {
        return false;
    }

    const auto date_key = std::filesystem::path(path).stem().wstring();
    SYSTEMTIME day_start{};
    SYSTEMTIME day_end{};
    if (!TryParseBucketKey(date_key, day_start, day_end))
    {
        return false;
    }

    const auto range_start = ToFileTimeValue(range.start);
    const auto range_end = ToFileTimeValue(range.end);
    std::ifstream input{ std::filesystem::path(path), std::ios::binary };
    if (!input.is_open())
    {
        return false;
    }

    std::wstring line;
    std::wstring current_time_key;
    std::unordered_map<std::wstring, TrafficAmount> file_totals;
    std::wstring previous;
    BucketTimeRange bucket_range{};
    while (ReadUtf8Line(input, line))
    {
        if (line.empty()) continue;
        std::wstring bucket_key;
        std::wstring app_name;
        TrafficAmount amount{};
        if (!TryReadDailyHistoryLine(date_key, line, m_appNameById, current_time_key, bucket_key, app_name, amount))
        {
            return false;
        }
        if (previous != bucket_key)
        {
            if (!TryParseBucketTimeRange(bucket_key, bucket_range)) return false;
            previous = bucket_key;
        }
        if (!BucketIntersectsRange(bucket_range, range_start, range_end))
        {
            continue;
        }
        AddAmount(file_totals[app_name], amount);
    }
    if (!input.eof()) return false;
    for (const auto& entry : file_totals) AddAmount(totals_by_app[entry.first], entry.second);
    return true;
}

bool CHistoryTrafficStore::AppendHistoryEntries(
    const std::wstring& bucket_key,
    const std::vector<std::pair<std::wstring, TrafficAmount>>& entries)
{
    if (m_historyDir.empty() || entries.empty())
    {
        return false;
    }

    const auto date_key = GetDateKeyFromMinuteKey(bucket_key);
    const auto time_key = GetTimeKeyFromMinuteKey(bucket_key);
    if (date_key.empty() || time_key.empty())
    {
        return false;
    }

    SYSTEMTIME date{};
    if (!TryParseDateKey(date_key, date))
    {
        return false;
    }
    std::string block;
    bool first_entry = true;
    for (const auto& entry : entries)
    {
        const auto app_id = EnsureAppId(entry.first);
        if (app_id == kInvalidAppId) return false;
        block += WideToUtf8((first_entry ? time_key : std::wstring{}) + L'\t' + FormatStoredAppId(app_id) + L'\t' +
            FormatStoredAppId(entry.second.rxBytes) + L'\t' + FormatStoredAppId(entry.second.txBytes)) + '\n';
        first_entry = false;
    }
    if (block.empty() || block.size() > kMaxAppendBytes) return false;
    const auto packed_date = (static_cast<DWORD>(date.wYear) << 16) | (static_cast<DWORD>(date.wMonth) << 8) | date.wDay;
    SYSTEMTIME minute{};
    if (!TryParseStoredTime(bucket_key, minute)) return false;
    const auto packed_minute = static_cast<DWORD>(minute.wHour) * 60 + minute.wMinute;
    std::error_code error;
    if (std::filesystem::exists(AppendJournalPath(m_historyDir), error))
    {
        RawAppendHeader previous{};
        std::string previous_block;
        if (!ReadAppendJournal(m_historyDir, previous, previous_block) || !RecoverAppend()) return false;
        if (previous.transaction == m_currentCommitId && previous.date == packed_date && previous.minute == packed_minute && previous_block == block) return true;
    }
    const auto file_path = DailyHistoryPath(m_historyDir, date);
    std::filesystem::create_directories(file_path.parent_path());
    RawAppendHeader header{};
    {
        ManagedFile file;
        file.value = CreateFileW(file_path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (file.value == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION identity{};
        LARGE_INTEGER size{};
        if (!GetFileInformationByHandle(file.value, &identity) || !GetFileSizeEx(file.value, &size) || size.QuadPart < 0) return false;
        header.offset = static_cast<std::uint64_t>(size.QuadPart);
        header.volume = identity.dwVolumeSerialNumber; header.indexHigh = identity.nFileIndexHigh; header.indexLow = identity.nFileIndexLow;
        header.date = packed_date; header.minute = packed_minute;
        header.allRx = m_cachedAllTimeTotal.rxBytes; header.allTx = m_cachedAllTimeTotal.txBytes;
        header.transaction = m_currentCommitId;
        header.cutover = m_engine.cutover;
        header.firstEvent = m_currentEngine.firstEvent; header.lastEvent = m_currentEngine.lastEvent;
        header.sources = m_currentEngine.sources; header.confidence = m_currentEngine.confidence;
        if (!AnchorHash(file.value, header.offset, header.anchorHash) || !WriteAppendJournal(m_historyDir, header, block)) return false;
    }
    return RecoverAppend();
}

bool CHistoryTrafficStore::RecoverAppend()
{
    std::error_code error;
    const auto journal = AppendJournalPath(m_historyDir);
    if (!std::filesystem::exists(journal, error)) return !error;
    RawAppendHeader header{};
    std::string block;
    if (!ReadAppendJournal(m_historyDir, header, block) || !CompleteRawAppend(m_historyDir, header, block)) return false;
    const auto original_minute = m_currentMinuteKey;
    const auto original_metadata = m_currentEngine;
    SYSTEMTIME minute{};
    minute.wYear = static_cast<WORD>(header.date >> 16);
    minute.wMonth = static_cast<WORD>((header.date >> 8) & 255);
    minute.wDay = static_cast<WORD>(header.date & 255);
    minute.wHour = static_cast<WORD>(header.minute / 60);
    minute.wMinute = static_cast<WORD>(header.minute % 60);
    m_currentMinuteKey = FormatMinuteTime(minute);
    m_currentEngine = {};
    m_currentEngine.firstEvent = header.firstEvent; m_currentEngine.lastEvent = header.lastEvent;
    m_currentEngine.sources = header.sources; m_currentEngine.confidence = header.confidence;
    const bool metadata_saved = AppendEngineMetadata() &&
        WriteCommittedMinute(m_checkpointCommitPath, m_currentMinuteKey, header.transaction);
    m_currentMinuteKey = original_minute;
    m_currentEngine = original_metadata;
    if (!metadata_saved) return false;
    m_cachedAllTimeTotal.rxBytes = (std::max)(m_cachedAllTimeTotal.rxBytes, header.allRx);
    m_cachedAllTimeTotal.txBytes = (std::max)(m_cachedAllTimeTotal.txBytes, header.allTx);
    m_allTimeCacheValid = m_hasPersistedAllTime = true;
    if (header.cutover) m_engine.cutover = !m_engine.cutover ? header.cutover : (std::min)(m_engine.cutover, header.cutover);
    m_stateDirty = true;
    return DeleteFileW(journal.c_str()) != FALSE;
}

void CHistoryTrafficStore::LoadCheckpoint()
{
    m_currentMinuteKey.clear();
    m_currentMinuteTotals.clear();
    m_currentCommitId = 0;
    m_legacyCheckpoint = m_checkpointBlocked = m_checkpointReadFailed = false;
    m_currentEngine = {};
    if (m_checkpointFilePath.empty() || !std::filesystem::exists(m_checkpointFilePath))
    {
        return;
    }

    std::wstring minute_key;
    TrafficAmount checkpoint_all_time{};
    bool has_all_time = false;
    BucketAppMap entries;
    std::ifstream input{ std::filesystem::path(m_checkpointFilePath), std::ios::binary };
    if (!input) { m_checkpointReadFailed = true; return; }
    std::wstring line;
    std::uint64_t version{};
    std::uint64_t hash = 14695981039346656037ULL, expected_hash{};
    bool has_hash{}, malformed{};
    while (ReadUtf8Line(input, line))
    {
        TabReader stream(line);
        std::wstring type;
        if (!ReadTabField(stream, type))
        {
            continue;
        }
        if (type == L"version" || type == L"transaction" || type == L"minute" || type == L"all_time" || type == L"entry")
            FoldCheckpointLine(hash, line);
        if (type == L"version")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || !TryParseUInt64(value, version);
        }
        else if (type == L"transaction")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || !TryParseUInt64(value, m_currentCommitId);
        }
        else if (type == L"checksum")
        {
            std::wstring value;
            malformed |= has_hash || !ReadTabField(stream, value) || !TryParseUInt64(value, expected_hash);
            has_hash = true;
        }
        else if (type == L"minute")
        {
            malformed |= !ReadTabField(stream, minute_key);
        }
        else if (type == L"all_time")
        {
            has_all_time = ReadDecimalAmount(stream, checkpoint_all_time);
            malformed |= !has_all_time;
        }
        else if (type == L"engine_start")
        {
            std::wstring value;
            std::uint64_t start{};
            if (ReadTabField(stream, value) && TryParseUInt64(value, start) && start)
                m_engine.cutover = !m_engine.cutover ? start : (std::min)(m_engine.cutover, start);
        }
        else if (type == L"engine")
        {
            std::uint64_t values[4]{};
            bool valid = true;
            std::wstring value;
            for (auto& item : values) valid = valid && ReadTabField(stream, value) && TryParseUInt64(value, item);
            if (valid && values[2] <= 3 && values[3] <= 7 && (!values[0] || values[1] >= values[0]))
            {
                m_currentEngine.firstEvent = values[0]; m_currentEngine.lastEvent = values[1];
                m_currentEngine.sources = static_cast<unsigned>(values[2]); m_currentEngine.confidence = static_cast<unsigned>(values[3]);
            }
            else { m_currentEngine.corrupt = true; m_currentEngine.confidence = 4; }
        }
        else if (type == L"entry")
        {
            std::wstring app_id_text;
            TrafficAmount amount{};
            std::uint64_t app_id = 0;
            if (ReadTabField(stream, app_id_text) &&
                TryParseStoredAppId(app_id_text, app_id) &&
                ReadStoredAmount(stream, amount))
            {
                const auto app_it = m_appNameById.find(app_id);
                if (app_it != m_appNameById.end())
                {
                    AddAmount(entries[app_it->second], amount);
                }
                else malformed = true;
            }
            else malformed = true;
        }
    }

    if (input.bad()) { m_checkpointReadFailed = true; return; }
    if (!input.eof() || !version || version > 6 || malformed || ((version >= 6 || has_hash) && (!has_hash || hash != expected_hash)))
    {
        m_checkpointBlocked = true;
        return;
    }
    input.close(); // Release the Windows sharing lock before retiring this checkpoint.
    SYSTEMTIME minute_start{};
    SYSTEMTIME minute_end{};
    if ((entries.empty() && !m_currentEngine.sources && !m_currentEngine.confidence) ||
        !TryParseBucketKey(minute_key, minute_start, minute_end) || minute_key.size() != 16)
    {
        m_checkpointBlocked = true;
        return;
    }
    m_legacyCheckpoint = version < 6;
    if (!m_legacyCheckpoint && (!m_currentCommitId || m_currentCommitId == UINT64_MAX))
    {
        m_checkpointBlocked = true;
        return;
    }
    if (!m_currentEngine.sources && !m_currentEngine.confidence)
        for (const auto& entry : entries) if (entry.first.rfind(L"v2:", 0) == 0)
        {
            m_currentEngine.confidence = 4;
            m_currentEngine.corrupt = true;
            break;
        }

    if (has_all_time)
    {
        if (m_statePendingCommit == m_currentCommitId &&
            (m_cachedAllTimeTotal.rxBytes > checkpoint_all_time.rxBytes || m_cachedAllTimeTotal.txBytes > checkpoint_all_time.txBytes))
        {
            if (!Utils::QuarantineHistoryFile(m_stateFilePath)) { m_checkpointReadFailed = true; return; }
            m_cachedAllTimeTotal = {};
            m_hasPersistedAllTime = false;
        }
        m_cachedAllTimeTotal.rxBytes = (std::max)(m_cachedAllTimeTotal.rxBytes, checkpoint_all_time.rxBytes);
        m_cachedAllTimeTotal.txBytes = (std::max)(m_cachedAllTimeTotal.txBytes, checkpoint_all_time.txBytes);
        m_allTimeCacheValid = true;
    }

    std::wstring committed_minute;
    std::uint64_t committed_id{};
    if (!m_checkpointCommitPath.empty() && std::filesystem::exists(m_checkpointCommitPath))
    {
        if (!ReadCommittedMinute(m_checkpointCommitPath, committed_minute, &committed_id))
        {
            m_checkpointBlocked = true;
            return;
        }
    }
    // Let Load quarantine a missing newer transaction before the stale
    // checkpoint can replace its state file or enter the live minute cache.
    if (m_statePendingCommit > committed_id && m_currentCommitId < m_statePendingCommit) return;
    if (!m_legacyCheckpoint && committed_id > m_currentCommitId)
    {
        ClearCheckpoint();
        m_currentCommitId = 0;
        m_currentEngine = {};
        m_allTimeRecoveryFormat = 0;
        return;
    }
    if ((!m_legacyCheckpoint && committed_id == m_currentCommitId) ||
        (m_legacyCheckpoint && committed_minute == minute_key) ||
        (m_legacyCheckpoint && DailyHistoryEndsWithBlock(m_historyDir, minute_key, m_appNameById, entries)))
    {
        m_currentMinuteKey = minute_key;
        if (m_legacyCheckpoint && !AppendEngineMetadata())
        {
            m_currentMinuteTotals = entries;
            m_writeHealthy = false;
            return;
        }
        m_currentMinuteKey.clear();
        m_currentEngine = {};
        m_currentCommitId = 0;
        SaveCommittedState();
        return;
    }

    m_currentMinuteKey = minute_key;
    m_currentMinuteTotals = entries;
    EnsureBucketTimeRange(minute_key);
    for (const auto& entry : entries)
    {
        AddAmount(m_bucketByApp[minute_key][entry.first], entry.second);
    }
    m_lastCheckpointTick = GetTickCount64();
}

bool CHistoryTrafficStore::EnsureCommitId()
{
    if (m_currentCommitId) return m_currentCommitId != UINT64_MAX;
    std::uint64_t previous{};
    std::wstring minute;
    std::error_code error;
    if (std::filesystem::exists(m_checkpointCommitPath, error) &&
        !ReadCommittedMinute(m_checkpointCommitPath, minute, &previous)) return false;
    if (error || previous == UINT64_MAX) return false;
    m_currentCommitId = (std::max)(Traffic::FileTimeNow(), previous + 1);
    return m_currentCommitId != UINT64_MAX;
}

bool CHistoryTrafficStore::SaveCheckpoint()
{
    if (m_checkpointFilePath.empty() || m_currentMinuteKey.empty() ||
        (m_currentMinuteTotals.empty() && !m_currentEngine.sources && !m_currentEngine.confidence))
    {
        return false;
    }
    if (!EnsureCommitId()) return false;

    std::vector<std::pair<std::uint64_t, TrafficAmount>> stored_entries;
    stored_entries.reserve(m_currentMinuteTotals.size());
    for (const auto& entry : m_currentMinuteTotals)
    {
        const auto app_id = EnsureAppId(entry.first);
        if (app_id == kInvalidAppId)
        {
            return false;
        }
        stored_entries.emplace_back(app_id, entry.second);
    }

    std::filesystem::create_directories(std::filesystem::path(m_historyDir));
    const auto temporary_path = m_checkpointFilePath + L".new";
    std::ofstream output{ std::filesystem::path(temporary_path), std::ios::binary | std::ios::trunc };
    if (!output.is_open())
    {
        return false;
    }
    std::uint64_t hash = 14695981039346656037ULL;
    const auto write = [&](const std::wstring& text) { FoldCheckpointLine(hash, text); WriteUtf8Line(output, text); };
    write(L"version\t6");
    write(L"transaction\t" + std::to_wstring(m_currentCommitId));
    write(L"minute\t" + m_currentMinuteKey);
    write(L"all_time\t" + std::to_wstring(m_cachedAllTimeTotal.rxBytes) + L"\t" + std::to_wstring(m_cachedAllTimeTotal.txBytes));
    if (m_engine.cutover) WriteUtf8Line(output, L"engine_start\t" + std::to_wstring(m_engine.cutover));
    if (m_currentEngine.sources || m_currentEngine.confidence)
        WriteUtf8Line(output, L"engine\t" + std::to_wstring(m_currentEngine.firstEvent) + L"\t" +
            std::to_wstring(m_currentEngine.lastEvent) + L"\t" + std::to_wstring(m_currentEngine.sources) + L"\t" +
            std::to_wstring(m_currentEngine.confidence));
    for (const auto& entry : stored_entries)
    {
        write(L"entry\t" + FormatStoredAppId(entry.first) + L'\t'
            + FormatStoredAppId(entry.second.rxBytes) + L'\t'
            + FormatStoredAppId(entry.second.txBytes));
    }
    WriteUtf8Line(output, L"checksum\t" + std::to_wstring(hash));
    if (!FinishAtomicFile(output, temporary_path, m_checkpointFilePath)) return false;
    m_lastCheckpointTick = GetTickCount64();
    m_checkpointDirty = false;
    m_stateDirty = true;
    m_legacyCheckpoint = false;
    return true;
}

bool CHistoryTrafficStore::FlushCurrentMinute()
{
    if (!RecoverAppend()) return false;
    if (m_currentMinuteKey.empty() ||
        (m_currentMinuteTotals.empty() && !m_currentEngine.sources && !m_currentEngine.confidence))
    {
        m_currentMinuteKey.clear();
        m_currentMinuteTotals.clear();
        m_currentCommitId = 0;
        m_legacyCheckpoint = false;
        m_currentEngine = {};
        if (!m_stateDirty) ClearCheckpoint();
        return true;
    }

    if (!SaveCheckpoint())
    {
        return false;
    }

    std::vector<std::pair<std::wstring, TrafficAmount>> entries;
    entries.reserve(m_currentMinuteTotals.size());
    for (const auto& entry : m_currentMinuteTotals)
    {
        entries.push_back(entry);
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::wstring committed_minute;
    std::uint64_t committed_id{};
    const bool already_appended =
        (ReadCommittedMinute(m_checkpointCommitPath, committed_minute, &committed_id) &&
            committed_minute == m_currentMinuteKey && committed_id == m_currentCommitId);
    // RecoverAppend publishes both the metadata and the commit marker for
    // nonempty minutes. Only a gap-only minute has no raw append journal.
    if (!already_appended && !entries.empty() && !AppendHistoryEntries(m_currentMinuteKey, entries))
    {
        if (!SaveCheckpoint())
        {
            LogHistoryIoFailure(L"SaveCheckpoint", m_checkpointFilePath, GetLastError());
        }
        return false;
    }
    if (!already_appended && entries.empty() && (!AppendEngineMetadata() ||
        !WriteCommittedMinute(m_checkpointCommitPath, m_currentMinuteKey, m_currentCommitId)))
    {
        LogHistoryIoFailure(L"ReplaceMinuteCommit", m_checkpointCommitPath, GetLastError());
        return false;
    }

    m_currentMinuteKey.clear();
    m_currentMinuteTotals.clear();
    m_currentCommitId = 0;
    m_legacyCheckpoint = false;
    m_currentEngine = {};
    m_lastCheckpointTick = 0;
    SaveCommittedState();
    return true;
}

void CHistoryTrafficStore::SaveCommittedState()
{
    // The commit marker prevents replay; keep its cumulative checkpoint until
    // the state file has been durably replaced, including during crash recovery.
    if (!SaveState())
    {
        m_stateDirty = true;
        m_writeHealthy = false;
        LogHistoryIoFailure(L"SaveState", m_stateFilePath, GetLastError());
    }
    else
    {
        m_stateDirty = false;
        m_statePendingCommit = 0;
        ClearCheckpoint();
    }
}

void CHistoryTrafficStore::ClearCheckpoint() const
{
    if (m_checkpointFilePath.empty())
    {
        return;
    }
    std::error_code error;
    std::filesystem::remove(std::filesystem::path(m_checkpointFilePath), error);
}

bool CHistoryTrafficStore::LoadState()
{
    m_pathByApp.clear();
    InvalidateRangeCache();
    m_preferredRange = GetDefaultRange();
    m_displayOptions = {};
    m_savedPlacements[0] = m_savedPlacements[1] = {};
    m_historyMigrationFormat = 0;
    m_allTimeRecoveryFormat = 0;
    m_hasPersistedAllTime = false;
    m_allTimeCacheValid = false;
    m_cachedAllTimeTotal = {};
    m_statePendingCommit = 0;

    if (m_stateFilePath.empty() || !std::filesystem::exists(m_stateFilePath))
    {
        return true;
    }

    std::ifstream input{ std::filesystem::path(m_stateFilePath), std::ios::binary };
    if (!input) return false;
    std::wstring line;
    std::uint64_t hash = 14695981039346656037ULL, expected_hash{}, format{};
    bool requires_hash{}, has_hash{}, malformed{};
    while (ReadUtf8Line(input, line))
    {
        TabReader stream(line);
        std::wstring type;
        if (!ReadTabField(stream, type))
        {
            continue;
        }

        malformed |= has_hash || line.find(L'\0') != std::wstring::npos;
        if (type == L"checksum")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || !TryParseUInt64(value, expected_hash);
            has_hash = true;
            continue;
        }
        FoldCheckpointLine(hash, line);
        if (type == L"state_checksum_version")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || value != L"1";
            requires_hash = true;
        }
        if (type == L"history_format")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || !TryParseUInt64(value, format) || !format || format > 8;
        }
        if (type == L"pending_transaction")
        {
            std::wstring value;
            malformed |= !ReadTabField(stream, value) || !TryParseUInt64(value, m_statePendingCommit);
        }

        if (type == L"language")
        {
            std::wstring text;
            std::uint64_t value{};
            if (ReadTabField(stream, text) && TryParseUInt64(text, value) &&
                value <= static_cast<unsigned>(DisplayLanguage::FollowHost)) m_displayOptions.language = static_cast<DisplayLanguage>(value);
            continue;
        }
        if (type == L"tooltip_rows")
        {
            std::wstring text;
            std::uint64_t rows{};
            if (ReadTabField(stream, text) && TryParseUInt64(text, rows) &&
                rows >= kMinTooltipRows && rows <= kMaxTooltipRows) m_displayOptions.rows = static_cast<int>(rows);
            continue;
        }
        if (type == L"original_names")
        {
            std::wstring value;
            m_displayOptions.originalNames = ReadTabField(stream, value) && value == L"1";
            continue;
        }
        if (type == L"show_tooltip")
        {
            std::wstring value;
            m_displayOptions.showTooltip = !ReadTabField(stream, value) || value != L"0";
            continue;
        }
        if (type == L"keep_logs")
        {
            std::wstring value;
            m_displayOptions.keepLogs = ReadTabField(stream, value) && value == L"1";
            continue;
        }
        if (type == L"hide_anonymous_pids")
        {
            std::wstring value;
            m_displayOptions.hideAnonymousPids = !ReadTabField(stream, value) || value != L"0";
            continue;
        }
        if (type == L"show_widget")
        {
            std::wstring value;
            m_displayOptions.showWidget = !ReadTabField(stream, value) || value != L"0";
            continue;
        }
        if (type == L"widget_topmost")
        {
            std::wstring value;
            m_displayOptions.widgetTopmost = !ReadTabField(stream, value) || value != L"0";
            continue;
        }
        if (type == L"widget_transparency")
        {
            std::wstring text;
            std::uint64_t value{};
            if (ReadTabField(stream, text) && TryParseUInt64(text, value) && value <= kMaxWidgetTransparency)
                m_displayOptions.widgetTransparency = static_cast<int>(value);
            continue;
        }
        if (type == L"widget_background")
        {
            ReadTabField(stream, m_displayOptions.widgetBackground);
            continue;
        }
        if (type == L"detail_placement" || type == L"widget_placement")
        {
            LONG fields[6]{};
            bool valid = true;
            std::wstring field;
            for (auto& value : fields)
            {
                if (!ReadTabField(stream, field)) { valid = false; break; }
                const std::wstring_view text(field);
                const bool negative = !text.empty() && text.front() == L'-';
                std::uint64_t magnitude{};
                if (!TryParseUInt64(text.substr(negative), magnitude) || magnitude > LONG_MAX + std::uint64_t(negative))
                { valid = false; break; }
                const auto number = static_cast<std::int64_t>(magnitude);
                value = static_cast<LONG>(negative ? -number : number);
            }
            const RECT bounds{ fields[0], fields[1], fields[2], fields[3] };
            if (valid && !IsRectEmpty(&bounds) && fields[4] >= 0)
                m_savedPlacements[type == L"widget_placement"] = { bounds, static_cast<DWORD>(fields[4]), fields[5] };
            continue;
        }
        if (type == L"engine_start")
        {
            std::wstring value;
            if (ReadTabField(stream, value)) TryParseUInt64(value, m_engine.cutover);
            continue;
        }

        if (type == L"history_migration_format" || type == L"all_time_recovery_format")
        {
            std::wstring value_text;
            std::uint64_t value{};
            auto& target = type == L"history_migration_format" ? m_historyMigrationFormat : m_allTimeRecoveryFormat;
            target = ReadTabField(stream, value_text) && TryParseUInt64(value_text, value) && value <= INT_MAX ?
                static_cast<int>(value) : 0;
            continue;
        }

        if (type == L"range_start")
        {
            std::wstring value_text;
            if (ReadTabField(stream, value_text))
            {
                TryParseStoredTime(value_text, m_preferredRange.start);
            }
            continue;
        }

        if (type == L"range_end")
        {
            std::wstring value_text;
            if (ReadTabField(stream, value_text))
            {
                TryParseStoredTime(value_text, m_preferredRange.end);
            }
            continue;
        }

        if (type == L"path")
        {
            std::wstring app_name;
            std::wstring exe_path;
            if (ReadTabField(stream, app_name) && ReadTabField(stream, exe_path) && !app_name.empty() && !exe_path.empty())
            {
                m_pathByApp[app_name] = exe_path;
            }
            continue;
        }

        if (type == L"all_time")
        {
            TrafficAmount amount{};
            if (ReadDecimalAmount(stream, amount))
            {
                m_cachedAllTimeTotal = amount;
                m_allTimeCacheValid = true;
                m_hasPersistedAllTime = true;
            }
            continue;
        }

    }

    if (input.bad()) return false;
    const bool invalid = !input.eof() || !format || malformed ||
        ((requires_hash || has_hash) && (!has_hash || hash != expected_hash));
    input.close();
    if (invalid)
    {
        if (!Utils::QuarantineHistoryFile(m_stateFilePath)) return false;
        m_engine = {};
        return LoadState();
    }
    m_preferredRange = NormalizeRange(m_preferredRange);
    return true;
}

bool CHistoryTrafficStore::SaveState() const
{
    if (m_stateFilePath.empty())
    {
        return false;
    }

    const auto normalized = NormalizeRange(m_preferredRange);
    const auto temporary_path = m_stateFilePath + L".new";
    std::ofstream output{ std::filesystem::path(temporary_path), std::ios::binary | std::ios::trunc };
    if (!output.is_open())
    {
        return false;
    }
    std::uint64_t hash = 14695981039346656037ULL;
    const auto write = [&](const std::wstring& text) { FoldCheckpointLine(hash, text); WriteUtf8Line(output, text); };
    write(L"history_format\t8");
    write(L"state_checksum_version\t1");
    write(L"history_archive_format\t2");
    if (!m_currentMinuteKey.empty()) write(L"pending_transaction\t" + std::to_wstring(m_currentCommitId));
    if (m_engine.cutover)
    {
        write(L"engine_version\t2");
        write(L"engine_start\t" + std::to_wstring(m_engine.cutover));
        write(L"engine_source\tETW\tEStats-qualified");
    }
    if (m_historyMigrationFormat > 0)
    {
        write(L"history_migration_format\t" + std::to_wstring(m_historyMigrationFormat));
    }
    if (m_allTimeRecoveryFormat > 0 && m_historyReadHealthy)
    {
        write(L"all_time_recovery_format\t" + std::to_wstring(m_allTimeRecoveryFormat));
    }
    write(L"language\t" + std::to_wstring(static_cast<int>(m_displayOptions.language)));
    write(L"tooltip_rows\t" + std::to_wstring(m_displayOptions.rows));
    if (m_displayOptions.originalNames) write(L"original_names\t1");
    if (!m_displayOptions.showTooltip) write(L"show_tooltip\t0");
    if (m_displayOptions.keepLogs) write(L"keep_logs\t1");
    if (!m_displayOptions.hideAnonymousPids) write(L"hide_anonymous_pids\t0");
    if (!m_displayOptions.showWidget) write(L"show_widget\t0");
    if (!m_displayOptions.widgetTopmost) write(L"widget_topmost\t0");
    if (m_displayOptions.widgetTransparency)
        write(L"widget_transparency\t" + std::to_wstring(m_displayOptions.widgetTransparency));
    if (!m_displayOptions.widgetBackground.empty())
        write(L"widget_background\t" + SanitizeTsvField(m_displayOptions.widgetBackground));
    for (const bool widget : { false, true })
    {
        const auto& placement = m_savedPlacements[widget];
        const auto& bounds = placement.normal;
        if (IsRectEmpty(&bounds)) continue;
        std::wstring fields = widget ? L"widget_placement" : L"detail_placement";
        for (const LONG value : { bounds.left, bounds.top, bounds.right, bounds.bottom,
            static_cast<LONG>(placement.flags), static_cast<LONG>(placement.quickRange) })
        {
            fields += L'\t';
            fields += std::to_wstring(value);
        }
        write(fields);
    }
    write(L"range_start\t" + FormatMinuteTime(normalized.start));
    write(L"range_end\t" + FormatMinuteTime(normalized.end));
    if (m_allTimeCacheValid)
    {
        write(L"all_time\t" + std::to_wstring(m_cachedAllTimeTotal.rxBytes) + L"\t" + std::to_wstring(m_cachedAllTimeTotal.txBytes));
    }
    for (const auto& entry : m_pathByApp)
    {
        if (!entry.first.empty() && !entry.second.empty())
        {
            write(L"path\t" + SanitizeTsvField(entry.first) + L"\t" + SanitizeTsvField(entry.second));
        }
    }
    WriteUtf8Line(output, L"checksum\t" + std::to_wstring(hash));
    return FinishAtomicFile(output, temporary_path, m_stateFilePath);
}

CHistoryTrafficStore::DateTimeRange CHistoryTrafficStore::GetDefaultRange()
{
    DateTimeRange range{};
    GetLocalTime(&range.end);
    range.start = range.end;
    range.start.wHour = 0;
    range.start.wMinute = 0;
    range.start.wSecond = 0;
    range.start.wMilliseconds = 0;
    range.end.wSecond = 0;
    range.end.wMilliseconds = 0;
    return range;
}

CHistoryTrafficStore::DateTimeRange CHistoryTrafficStore::NormalizeRange(const DateTimeRange& range)
{
    DateTimeRange normalized = range;
    NormalizeSystemTime(normalized.start);
    NormalizeSystemTime(normalized.end);

    if (ToFileTimeValue(normalized.start) > ToFileTimeValue(normalized.end))
    {
        normalized.end = normalized.start;
    }

    return normalized;
}

std::wstring CHistoryTrafficStore::GetCurrentMinuteKey()
{
    SYSTEMTIME local_time{};
    GetLocalTime(&local_time);
    return FormatMinuteTime(local_time);
}

std::wstring CHistoryTrafficStore::FormatMinuteTime(const SYSTEMTIME& time)
{
    return Utils::FormatDateTime(time);
}

std::wstring CHistoryTrafficStore::GetDateKeyFromMinuteKey(const std::wstring& bucket_key)
{
    if (bucket_key.size() < 10)
    {
        return {};
    }

    return bucket_key.substr(0, 10);
}

std::wstring CHistoryTrafficStore::GetTimeKeyFromMinuteKey(const std::wstring& bucket_key)
{
    if (bucket_key.size() < 16)
    {
        return {};
    }

    return bucket_key.substr(11, 5);
}

bool CHistoryTrafficStore::TryParseStoredTime(const std::wstring& text, SYSTEMTIME& time)
{
    SYSTEMTIME parsed{};
    if (text.size() != 16 || text[10] != L' ' || text[13] != L':' || !TryParseDateKey(text.substr(0, 10), parsed))
    {
        return false;
    }
    std::uint64_t hour{}, minute{};
    const std::wstring_view fields(text);
    if (!TryParseUInt64(fields.substr(11, 2), hour) || !TryParseUInt64(fields.substr(14, 2), minute) || hour > 23 || minute > 59)
        return false;
    parsed.wHour = static_cast<WORD>(hour);
    parsed.wMinute = static_cast<WORD>(minute);
    time = parsed;
    return true;
}

bool CHistoryTrafficStore::TryParseBucketKey(const std::wstring& bucket_key, SYSTEMTIME& bucket_start, SYSTEMTIME& bucket_end)
{
    bucket_start = {};
    bucket_end = {};

    if (bucket_key.size() == 10)
    {
        if (!TryParseDateKey(bucket_key, bucket_start))
        {
            return false;
        }

        bucket_end = bucket_start;
        bucket_start.wHour = 0;
        bucket_start.wMinute = 0;
        bucket_end.wHour = 23;
        bucket_end.wMinute = 59;
    }
    else
    {
        if (!TryParseStoredTime(bucket_key, bucket_start))
        {
            return false;
        }

        bucket_end = bucket_start;
    }

    NormalizeSystemTime(bucket_start);
    NormalizeSystemTime(bucket_end);
    return true;
}

bool CHistoryTrafficStore::TryParseBucketTimeRange(const std::wstring& bucket_key, BucketTimeRange& range)
{
    SYSTEMTIME bucket_start{};
    SYSTEMTIME bucket_end{};
    if (!TryParseBucketKey(bucket_key, bucket_start, bucket_end))
    {
        return false;
    }

    const auto start_value = ToFileTimeValue(bucket_start);
    const auto end_value = ToFileTimeValue(bucket_end);
    if (start_value == 0 || end_value == 0)
    {
        return false;
    }

    range.start = start_value;
    range.end = end_value;
    return true;
}

void CHistoryTrafficStore::NormalizeSystemTime(SYSTEMTIME& time)
{
    time.wSecond = 0;
    time.wMilliseconds = 0;
}

bool CHistoryTrafficStore::IsSameRange(const DateTimeRange& left, const DateTimeRange& right)
{
    return ToFileTimeValue(left.start) == ToFileTimeValue(right.start) &&
           ToFileTimeValue(left.end) == ToFileTimeValue(right.end);
}

bool CHistoryTrafficStore::EnsureBucketTimeRange(const std::wstring& bucket_key) const
{
    if (m_bucketTimeRangeByKey.find(bucket_key) != m_bucketTimeRangeByKey.end())
    {
        return true;
    }

    BucketTimeRange range{};
    if (!TryParseBucketTimeRange(bucket_key, range))
    {
        return false;
    }

    m_bucketTimeRangeByKey.emplace(bucket_key, range);
    return true;
}

void CHistoryTrafficStore::InvalidateRangeCache() const
{
    m_rangeCacheValid = false;
    m_cachedRangeApps.clear();
    m_cachedRangeTotal = {};
}

void CHistoryTrafficStore::InvalidateCaches()
{
    InvalidateRangeCache();
    m_allTimeCacheValid = false;
    m_cachedAllTimeTotal = {};
}

ULONGLONG CHistoryTrafficStore::ToFileTimeValue(const SYSTEMTIME& time)
{
    FILETIME file_time{};
    SYSTEMTIME local = time;
    if (SystemTimeToFileTime(&local, &file_time) == FALSE)
    {
        return 0;
    }

    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return value.QuadPart;
}

bool CHistoryTrafficStore::BucketIntersectsRange(const BucketTimeRange& bucket_range, ULONGLONG range_start, ULONGLONG range_end)
{
    return bucket_range.end >= range_start && bucket_range.start <= range_end;
}
