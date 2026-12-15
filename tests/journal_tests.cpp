#include "runtime/runtime_state.h"
#include "host/host_hooks.h"
#include "test_check.h"
#include <array>
#include <string>
#include <thread>
#include <unordered_set>

namespace {
HANDLE file = INVALID_HANDLE_VALUE;
std::atomic<unsigned> attempts{0};

HANDLE OpenFixture(HMODULE, const wchar_t*) noexcept {
    return ++attempts == 1 ? INVALID_HANDLE_VALUE : file;
}
} // namespace

namespace shared_engine {
const HostConfig& GetHostConfig() {
    static const HostConfig config = [] {
        HostConfig value{};
        value.openProcessLog = OpenFixture;
        value.timestampLogEvents = true;
        return value;
    }();
    return config;
}
} // namespace shared_engine

int main() {
    using namespace shared_engine;
    const auto name = L"journal-test-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    file = CreateFileW(name.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr, CREATE_NEW,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    OpenJournal();
    CHECK(attempts == 1);
    static constexpr int records = 64;
    std::array<std::thread, 8> writers;
    for (std::size_t i = 0; i < writers.size(); ++i) {
        writers[i] = std::thread([i] {
            OpenJournal();
            for (int j = 0; j < records; ++j) {
                const auto message = std::to_string(i) + "-" + std::to_string(j) + std::string(1200, 'x');
                Log(message.c_str());
            }
        });
    }
    for (auto& writer : writers) writer.join();
    CHECK(attempts == 2);
    CHECK(!verboseLogging.load());
    LogVerbose("suppressed");
    verboseLogging.store(true);
    LogVerbose("verbose_ok");
    TryLog("done");
    const DWORD size = GetFileSize(file, nullptr);
    CHECK(size != INVALID_FILE_SIZE);
    CHECK(SetFilePointer(file, 0, nullptr, FILE_BEGIN) == 0);
    std::string content(size, '\0');
    DWORD read = 0;
    CHECK(ReadFile(file, content.data(), size, &read, nullptr) && read == size);
    CHECK(CloseHandle(file));

    std::unordered_set<std::string> lines;
    for (std::size_t offset = 0; offset < content.size();) {
        const auto end = content.find("\r\n", offset);
        CHECK(end != std::string::npos && end >= offset + 29);
        const auto timestamp = end - 29;
        CHECK(content.compare(timestamp, 5, " utc=") == 0 && content[end - 1] == 'Z');
        CHECK(lines.insert(content.substr(offset, timestamp - offset)).second);
        offset = end + 2;
    }
    CHECK(content.find("fixture_revision utc=") == 0);
    CHECK(lines.count("done") == 1);
    CHECK(lines.count("suppressed") == 0);
    CHECK(lines.count("verbose_ok") == 1);
    CHECK(lines.size() == writers.size() * records + 3);
    for (std::size_t i = 0; i < writers.size(); ++i) {
        for (int j = 0; j < records; ++j) {
            CHECK(lines.count(std::to_string(i) + "-" + std::to_string(j) + std::string(1200, 'x')) == 1);
        }
    }
}
