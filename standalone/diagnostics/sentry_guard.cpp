#include "sentry_guard.h"
#include "runtime/sentry_neutralizer.h"
#include <array>
#include <string_view>

namespace shared_engine::standalone {
namespace {

bool IsAsciiLetter(wchar_t c) noexcept {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

bool EqualsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z') ? static_cast<wchar_t>(a[i] + (L'a' - L'A')) : a[i];
        const wchar_t cb = (b[i] >= L'A' && b[i] <= L'Z') ? static_cast<wchar_t>(b[i] + (L'a' - L'A')) : b[i];
        if (ca != cb) return false;
    }
    return true;
}

bool IsBlockedCrashHelperPath(std::wstring_view path) noexcept {
    while (!path.empty() && (path.front() == L' ' || path.front() == L'\t')) path.remove_prefix(1);
    while (!path.empty() && (path.back() == L' ' || path.back() == L'\t')) path.remove_suffix(1);
    if (path.empty()) return false;

    const auto separator = path.find_last_of(L"/\\");
    auto name = separator == std::wstring_view::npos ? path : path.substr(separator + 1);
    if (separator == std::wstring_view::npos && name.size() >= 2 && IsAsciiLetter(name[0]) && name[1] == L':') {
        name.remove_prefix(2);
    }
    // Account for alternate streams and Win32 path normalization.
    const auto stream = name.find(L':');
    if (stream != std::wstring_view::npos) name = name.substr(0, stream);
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) name.remove_suffix(1);

    constexpr std::array<std::wstring_view, 3> BlockedNames = {
        L"UnityCrashHandler64.exe",
        L"UnityCrashHandler32.exe",
        L"crashpad_handler.exe",
    };
    for (const auto blocked : BlockedNames) {
        if (EqualsAsciiIgnoreCase(name, blocked)) return true;
    }
    return false;
}

std::wstring_view ExtractFirstCommandToken(std::wstring_view commandLine) noexcept {
    while (!commandLine.empty() && (commandLine.front() == L' ' || commandLine.front() == L'\t')) {
        commandLine.remove_prefix(1);
    }
    if (commandLine.empty()) return {};
    if (commandLine.front() == L'"') {
        commandLine.remove_prefix(1);
        const auto closing = commandLine.find(L'"');
        return closing == std::wstring_view::npos ? commandLine : commandLine.substr(0, closing);
    }
    // Unquoted executable paths can contain spaces.
    const auto space = commandLine.find_first_of(L" \t");
    return space == std::wstring_view::npos ? commandLine : commandLine.substr(0, space);
}

bool MatchesUnquotedExePrefix(std::wstring_view commandLine) noexcept {
    while (!commandLine.empty() && (commandLine.front() == L' ' || commandLine.front() == L'\t')) {
        commandLine.remove_prefix(1);
    }
    if (commandLine.empty() || commandLine.front() == L'"') return false;
    for (std::size_t i = 0; i + 4 <= commandLine.size(); ++i) {
        if (!EqualsAsciiIgnoreCase(commandLine.substr(i, 4), L".exe")) continue;
        const std::size_t end = i + 4;
        if (end < commandLine.size() && commandLine[end] != L' ' && commandLine[end] != L'\t' && commandLine[end] != L':') {
            continue;
        }
        if (IsBlockedCrashHelperPath(commandLine.substr(0, end))) return true;
        // Stop at the first executable boundary so arguments cannot affect the match.
        return false;
    }
    return false;
}

} // namespace

bool ShouldBlockCrashHelperProcess(const wchar_t* applicationName, const wchar_t* commandLine) noexcept {
    if (applicationName && *applicationName && IsBlockedCrashHelperPath(applicationName)) {
        return true;
    }
    if (commandLine && *commandLine) {
        const std::wstring_view cmd(commandLine);
        if (IsBlockedCrashHelperPath(ExtractFirstCommandToken(cmd))) return true;
        if (MatchesUnquotedExePrefix(cmd)) return true;
    }
    return false;
}

bool NeutralizeIl2CppMethodPointer(void* methodInfo, std::uintptr_t imageBase,
                                   std::size_t imageSize, void* replacement) noexcept {
    return shared_engine::NeutralizeIl2CppMethodPointerCore(methodInfo, imageBase, imageSize, replacement);
}

void NeutralizeSentry(HMODULE gameAssembly) noexcept {
    shared_engine::NeutralizeManagedSentry(gameAssembly);
}

} // namespace shared_engine::standalone
