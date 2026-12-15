#include "standalone/diagnostics/log_archive.h"
#include "test_check.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

void WriteFixture(const fs::path& path, const std::string& data) {
    std::ofstream output(path, std::ios::binary);
    output << data;
    output.close();
    CHECK(output.good());
}

void VerifyBackgroundReport(const fs::path& root) {
    const auto active = root / L"shared-engine-61-0123456789abcdef.log";
    const HANDLE writer = CreateFileW(active.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(writer != INVALID_HANDLE_VALUE);
    shared_engine::standalone::ScheduleLogArchives(nullptr, root.c_str(), writer);
    CHECK(CloseHandle(writer));
    // The worker owns an independent handle. Exclusive access means it has finished writing.
    const auto started = GetTickCount64();
    for (;;) {
        const HANDLE reader = CreateFileW(active.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (reader != INVALID_HANDLE_VALUE) {
            char text[512]{};
            DWORD length{};
            CHECK(ReadFile(reader, text, sizeof(text) - 1, &length, nullptr));
            CHECK(CloseHandle(reader));
            const std::string line(text, length);
            CHECK(line.find("diagnostic_storage=ok files=1 total_bytes=0 archive_bytes=0 raw_bytes=0 ") == 0);
            CHECK(line.find(" utc=") != std::string::npos);
            break;
        }
        CHECK(GetLastError() == ERROR_SHARING_VIOLATION && GetTickCount64() - started < 5000);
        Sleep(5);
    }
    CHECK(fs::remove(active));
}

int main() {
    using namespace shared_engine::standalone;
    const auto root = fs::current_path() / (L"archive-test-" + std::to_wstring(GetCurrentProcessId())
                                           + L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    LogStorage measured;
    CHECK(MeasureLogStorage(root.c_str(), measured) && measured.files == 0);
    CHECK(!MeasureLogStorage((root / L"absent").c_str(), measured));
    CHECK(!MeasureLogStorage(nullptr, measured));
    const auto existing = root / L"shared-engine-51-0123456789abcdef.log";
    const auto collision = root / L"shared-engine-51-0123456789abcdef.log.cab";
    const auto tiny = root / L"shared-engine-52-0123456789abcdef.log";
    const auto empty = root / L"shared-engine-53-0123456789abcdef.log";
    const auto unrelated = root / L"notes.log";
    const std::string data(65536, 'q');
    WriteFixture(existing, data);
    WriteFixture(collision, "reserved");
    WriteFixture(tiny, "a");
    WriteFixture(empty, "");
    WriteFixture(unrelated, data);
    std::vector<fs::path> sources;
    for (unsigned i = 100; i < 148; ++i) {
        sources.push_back(root / (L"shared-engine-perf-" + std::to_wstring(i) + L"-0123456789abcdef.log"));
        WriteFixture(sources.back(), data);
    }

    std::thread worker([&] { ArchiveClosedLogs(root.c_str()); });
    ArchiveClosedLogs(root.c_str());
    worker.join();
    // A final pass collects files skipped while the directory was changing.
    ArchiveClosedLogs(root.c_str());
    DWORD before{}, after{};
    CHECK(GetProcessHandleCount(GetCurrentProcess(), &before));
    for (unsigned i = 0; i < 32; ++i) {
        ArchiveClosedLogs(root.c_str());
        CHECK(MeasureLogStorage(root.c_str(), measured));
    }
    CHECK(GetProcessHandleCount(GetCurrentProcess(), &after));
    CHECK(after <= before);
    CHECK(fs::file_size(existing) == data.size() && fs::file_size(collision) == 8);
    CHECK(fs::file_size(tiny) == 1 && fs::file_size(empty) == 0);
    CHECK(fs::file_size(unrelated) == data.size());
    CHECK(measured.files == sources.size() + 4 && measured.rawBytes == data.size() + 1);
    std::uint64_t archived = fs::file_size(collision);
    for (const auto& source : sources) {
        CHECK(!fs::exists(source));
        auto archive = source;
        archive += L".cab";
        const auto size = fs::file_size(archive);
        archived += size;
        CHECK(size > 0 && size < data.size());
        CHECK(fs::remove(archive));
    }
    CHECK(measured.archiveBytes == archived && !measured.Warning());
    const auto report = root / L"diagnostic-test.txt";
    const HANDLE writer = CreateFileW(report.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                                      nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(writer != INVALID_HANDLE_VALUE);
    WriteStorageReport(writer, measured);
    WriteStorageReport(writer, LogStorage{1, LogStorage::WarningBytes - 1, 2});
    CHECK(CloseHandle(writer));
    {
        std::ifstream input(report, std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>{input}, {});
        CHECK(text.find("diagnostic_storage=ok files=52 ") == 0);
        CHECK(text.find("diagnostic_storage=warning files=2 total_bytes=536870912 "
                        "archive_bytes=536870911 raw_bytes=1 warning_bytes=536870912 utc=") != std::string::npos);
    }
    CHECK(fs::remove(report));
    for (const auto* fixture : {&existing, &collision, &empty, &tiny, &unrelated}) CHECK(fs::remove(*fixture));
    CHECK(fs::is_empty(root));
    VerifyBackgroundReport(root);
    CHECK(fs::remove(root));
}
