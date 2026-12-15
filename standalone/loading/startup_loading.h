#pragma once

#include "host/hot_attach_client.h"
#include <string>

namespace shared_engine::standalone {

class StartupLoadingWindow {
public:
    StartupLoadingWindow(HINSTANCE module, const wchar_t* executable) noexcept;
    ~StartupLoadingWindow();
    StartupLoadingWindow(const StartupLoadingWindow&) = delete;
    StartupLoadingWindow& operator=(const StartupLoadingWindow&) = delete;

    void ObserveLocalView(const wchar_t* viewClass, int slot) noexcept;
    void Close() noexcept;

private:
    // Must match the states read by the WPF loader.
    enum class Phase : LONG { Starting, EngineReady, ViewCreated, ViewVisible, Cancelled };

    bool Start(HINSTANCE module, const wchar_t* executable);
    void SetPhase(Phase phase) noexcept;
    void MonitorView() noexcept;
    void CloseRunner() noexcept;
    static DWORD WINAPI MonitorLocalView(void* self) noexcept;

    std::wstring directory_;
    std::wstring file_;
    hot_attach::Handle directoryLock_;
    hot_attach::Handle mapping_;
    hot_attach::Handle process_;
    hot_attach::Handle cancel_;
    hot_attach::Handle observer_;
    const wchar_t* localViewClass_ = nullptr;
    int localSlot_ = 0;
    volatile LONG* state_ = nullptr;
    Phase phase_ = Phase::Starting;
};

} // namespace shared_engine::standalone
