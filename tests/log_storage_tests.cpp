#include "standalone/diagnostics/log_storage.h"
#include "test_check.h"
#include <string>

int main() {
    using namespace shared_engine::standalone;
    for (const auto* name : {L"shared-engine-1-0000000000000000.log",
                             L"shared-engine-perf-4294967295-0123456789abcdef.log",
                             L"shared-engine-crash-256-0123456789abcdef.dmp",
                             L"shared-engine-crash-256-0123456789abcdef.log"}) {
        CHECK(ClassifyDiagnosticFile(name) == DiagnosticFile::Raw);
        const auto archive = std::wstring(name) + L".cab";
        CHECK(ClassifyDiagnosticFile(archive) == DiagnosticFile::Archive);
        CHECK(ClassifyDiagnosticFile(archive + L".cab") == DiagnosticFile::Unrelated);
    }
    for (const auto* name : {L"", L"notes.log", L"shared-engine-1.log.cab",
                             L"shared-engine-1-0123456789abcdef.dmp",
                             L"shared-engine-crash-1-0123456789abcdef.dmp.part",
                             L"shared-engine-perf-123-0123456789abcdef.dmp.cab",
                             L"shared-engine---0123456789abcdef.log",
                             L"shared-engine-123-0123456789abcdeg.log.cab",
                             L"shared-engine-123-0123456789abcdef.log.tmp"}) {
        CHECK(ClassifyDiagnosticFile(name) == DiagnosticFile::Unrelated);
    }

    LogStorage usage;
    CHECK(usage.Count(DiagnosticFile::Unrelated, UINT64_MAX));
    CHECK(usage.files == 0 && usage.TotalBytes() == 0 && !usage.Warning());
    CHECK(usage.Count(DiagnosticFile::Raw, 1));
    CHECK(usage.Count(DiagnosticFile::Archive, 512ull * 1024 * 1024 - 2));
    CHECK(!usage.Warning());
    CHECK(usage.Count(DiagnosticFile::Raw, 1));
    CHECK(usage.Warning() && usage.files == 3 && usage.rawBytes == 2);
    CHECK(usage.Count(DiagnosticFile::Archive, 1ull << 33));
    CHECK(usage.Warning() && usage.TotalBytes() == LogStorage::WarningBytes + (1ull << 33));
    const auto previous = usage.TotalBytes();
    CHECK(!usage.Count(DiagnosticFile::Raw, UINT64_MAX));
    CHECK(usage.TotalBytes() == previous && usage.files == 4);
}
