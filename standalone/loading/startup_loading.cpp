#include "startup_loading.h"
#include "startup_loading_resource.h"
#include "runtime/runtime_state.h"
#include "standalone/host/background_surface.h"
#include <objbase.h>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace shared_engine::standalone {
namespace {

constexpr DWORD ViewTimeoutMs = 180000;
constexpr DWORD ViewPollMs = 80;
constexpr DWORD MinimumFrameworkRelease = 461808; // .NET Framework 4.7.2.

enum class View { Missing, Created, Visible };

bool LoadingUnavailable(const char* stage, DWORD code = GetLastError()) noexcept {
    char message[128]{};
    _snprintf_s(message, sizeof(message), _TRUNCATE, "loader=unavailable stage=%s code=0x%08lx", stage, code);
    Log(message);
    return false;
}

View ReadView(const wchar_t* windowClass, DWORD enginePid, int slot) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, windowClass, nullptr)) != nullptr) {
        DWORD owner = 0;
        // The view stores its numeric slot in GWLP_USERDATA when it is created.
        if (GetWindowThreadProcessId(window, &owner) && owner == enginePid
            && GetWindowLongPtrW(window, GWLP_USERDATA) == slot) {
            return IsWindowVisible(window) ? View::Visible : View::Created;
        }
    }
    return View::Missing;
}

hot_attach::Handle FileHandle(HANDLE value) {
    return hot_attach::Handle(value == INVALID_HANDLE_VALUE ? nullptr : value);
}

bool MatchesResource(HANDLE file, const std::uint8_t* resource, DWORD size) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart != size) return false;
    std::uint8_t chunk[8192];
    for (DWORD offset = 0; offset < size;) {
        const DWORD remaining = size - offset;
        const DWORD count = remaining < sizeof(chunk) ? remaining : static_cast<DWORD>(sizeof(chunk));
        DWORD read = 0;
        if (!ReadFile(file, chunk, count, &read, nullptr) || read != count
            || std::memcmp(chunk, resource + offset, count) != 0) return false;
        offset += read;
    }
    return true;
}

} // namespace

StartupLoadingWindow::StartupLoadingWindow(HINSTANCE module, const wchar_t* executable) noexcept {
    try {
        if (!Start(module, executable)) Close();
    } catch (...) {
        LoadingUnavailable("initialization", ERROR_GEN_FAILURE);
        Close();
    }
}

StartupLoadingWindow::~StartupLoadingWindow() { Close(); }

bool StartupLoadingWindow::Start(HINSTANCE module, const wchar_t* executable) {
    DWORD release = 0;
    DWORD releaseSize = sizeof(release);
    const LONG framework = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\NET Framework Setup\\NDP\\v4\\Full",
                                        L"Release", RRF_RT_REG_DWORD, nullptr, &release, &releaseSize);
    if (framework == ERROR_FILE_NOT_FOUND || framework == ERROR_PATH_NOT_FOUND
        || (framework == ERROR_SUCCESS && release < MinimumFrameworkRelease)) {
        return LoadingUnavailable("framework_4_7_2", release);
    }

    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(SHARED_LOADING_RESOURCE), RT_RCDATA);
    if (!resource) return LoadingUnavailable("resource_lookup");
    const DWORD size = SizeofResource(module, resource);
    if (!size) return LoadingUnavailable("resource_size");
    const HGLOBAL data = LoadResource(module, resource);
    if (!data) return LoadingUnavailable("resource_load");
    const auto* image = static_cast<const std::uint8_t*>(LockResource(data));
    if (!image) return LoadingUnavailable("resource_lock", ERROR_INVALID_DATA);

    wchar_t temporary[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, temporary);
    if (!length) return LoadingUnavailable("temp_path");
    if (length >= MAX_PATH) return LoadingUnavailable("temp_path", ERROR_FILENAME_EXCED_RANGE);
    GUID id{};
    wchar_t tag[40]{};
    const HRESULT guidStatus = CoCreateGuid(&id);
    if (FAILED(guidStatus)) return LoadingUnavailable("temp_name", static_cast<DWORD>(guidStatus));
    if (!StringFromGUID2(id, tag, static_cast<int>(std::size(tag)))) {
        return LoadingUnavailable("temp_name", ERROR_INVALID_DATA);
    }
    std::wstring directory = std::wstring(temporary, length) + L"DofusLoading-" + tag;
    if (!CreateDirectoryW(directory.c_str(), nullptr)) return LoadingUnavailable("temp_directory");
    directory_ = std::move(directory);
    directoryLock_ = FileHandle(CreateFileW(directory_.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (!directoryLock_ || !GetFileInformationByHandleEx(directoryLock_.get(), FileAttributeTagInfo, &attributes, sizeof(attributes))) {
        return LoadingUnavailable("temp_directory_lock");
    }
    if (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        return LoadingUnavailable("temp_directory_lock", ERROR_REPARSE_TAG_INVALID);
    }

    std::wstring file = directory_ + L"\\SharedLoading.exe";
    {
        const auto output = FileHandle(CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!output) return LoadingUnavailable("image_create");
        file_ = std::move(file);
        DWORD written = 0;
        if (!WriteFile(output.get(), image, size, &written, nullptr)) return LoadingUnavailable("image_write");
        if (written != size) return LoadingUnavailable("image_write", ERROR_WRITE_FAULT);
    }
    // Keep the verified image locked against writes or replacement until the OS opens it.
    const auto lockedImage = FileHandle(CreateFileW(file_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!lockedImage) return LoadingUnavailable("image_open");
    if (!MatchesResource(lockedImage.get(), image, size)) return LoadingUnavailable("image_validate", ERROR_INVALID_DATA);

    const std::wstring mappingName = std::wstring(L"Local\\DofusLoading-") + tag;
    SetLastError(ERROR_SUCCESS);
    mapping_.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LONG), mappingName.c_str()));
    if (!mapping_ || GetLastError() == ERROR_ALREADY_EXISTS) return LoadingUnavailable("state_mapping");
    state_ = static_cast<volatile LONG*>(MapViewOfFile(mapping_.get(), FILE_MAP_WRITE, 0, 0, sizeof(LONG)));
    if (!state_) return LoadingUnavailable("state_view");
    SetPhase(Phase::Starting);

    const auto appendArgument = [](std::wstring& out, std::wstring_view value) {
        if (!out.empty()) out.push_back(L' ');
        out.push_back(L'"');
        std::size_t slashes = 0;
        for (const wchar_t c : value) {
            if (c == L'\\') {
                ++slashes;
                continue;
            }
            if (c == L'"') {
                out.append(slashes * 2 + 1, L'\\');
                out.push_back(L'"');
            } else {
                out.append(slashes, L'\\');
                out.push_back(c);
            }
            slashes = 0;
        }
        out.append(slashes * 2, L'\\');
        out.push_back(L'"');
    };
    std::wstring command;
    appendArgument(command, file_);
    appendArgument(command, executable);
    command.push_back(L' ');
    command.append(std::to_wstring(GetCurrentProcessId()));
    appendArgument(command, mappingName);
    std::wstring environment = background_host::BuildNoAccountEnvironment();
    if (environment.empty()) return LoadingUnavailable("environment", ERROR_INVALID_DATA);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(file_.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT,
                        environment.data(), directory_.c_str(), &startup, &process)) {
        return LoadingUnavailable("process_start");
    }
    CloseHandle(process.hThread);
    process_.reset(process.hProcess);
    return true;
}

void StartupLoadingWindow::SetPhase(Phase phase) noexcept {
    phase_ = phase;
    if (state_) InterlockedExchange(state_, static_cast<LONG>(phase));
}

void StartupLoadingWindow::ObserveLocalView(const wchar_t* viewClass, int slot) noexcept {
    if (!process_ || !viewClass || slot < 1) return;
    localViewClass_ = viewClass;
    localSlot_ = slot;
    cancel_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!cancel_) {
        LoadingUnavailable("monitor_event");
        Close();
        return;
    }
    observer_.reset(CreateThread(nullptr, 0, MonitorLocalView, this, 0, nullptr));
    if (!observer_) {
        LoadingUnavailable("monitor_thread");
        Close();
    }
}

DWORD WINAPI StartupLoadingWindow::MonitorLocalView(void* self) noexcept {
    auto& loading = *static_cast<StartupLoadingWindow*>(self);
    loading.MonitorView();
    loading.CloseRunner();
    return 0;
}

void StartupLoadingWindow::MonitorView() noexcept {
    const DWORD pid = GetCurrentProcessId();
    const HANDLE waits[]{cancel_.get(), process_.get()};
    const ULONGLONG deadline = GetTickCount64() + ViewTimeoutMs;
    while (GetTickCount64() < deadline) {
        if (phase_ == Phase::Starting && background_host::HasReadySurface(pid)) SetPhase(Phase::EngineReady);
        const View view = ReadView(localViewClass_, pid, localSlot_);
        if (view == View::Visible) {
            SetPhase(Phase::ViewVisible);
            return;
        }
        if (view == View::Created && phase_ == Phase::EngineReady) SetPhase(Phase::ViewCreated);
        const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, ViewPollMs);
        if (wait == WAIT_OBJECT_0 + 1) {
            DWORD status = 0;
            if (GetExitCodeProcess(process_.get(), &status)) LoadingUnavailable("process_exit", status);
            return;
        }
        if (wait == WAIT_FAILED) LoadingUnavailable("monitor_wait");
        if (wait != WAIT_TIMEOUT) return;
    }
    LoadingUnavailable("first_view_timeout", ERROR_TIMEOUT);
}

void StartupLoadingWindow::Close() noexcept {
    if (observer_) {
        SetEvent(cancel_.get());
        WaitForSingleObject(observer_.get(), INFINITE);
        observer_.reset();
        cancel_.reset();
    }
    CloseRunner();
}

void StartupLoadingWindow::CloseRunner() noexcept {
    // Let the copied loader finish its animation after a successful launch.
    if (phase_ != Phase::ViewVisible) SetPhase(Phase::Cancelled);
    if (process_) {
        if (WaitForSingleObject(process_.get(), 1500) == WAIT_TIMEOUT) {
            TerminateProcess(process_.get(), ERROR_TIMEOUT);
            WaitForSingleObject(process_.get(), 500);
        }
        process_.reset();
    }
    if (state_) {
        UnmapViewOfFile(const_cast<LONG*>(state_));
        state_ = nullptr;
    }
    mapping_.reset();
    if (!file_.empty()) {
        DeleteFileW(file_.c_str());
        file_.clear();
    }
    directoryLock_.reset();
    if (!directory_.empty()) {
        RemoveDirectoryW(directory_.c_str());
        directory_.clear();
    }
}

} // namespace shared_engine::standalone
