#include "presentation/renderers/d3d12_completion.h"
#include "test_check.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <thread>

int main() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    ComPtr<IDXGIAdapter> adapter;
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))));
    ComPtr<ID3D12Fence> gate;
    ComPtr<ID3D12Fence> done;
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&done))));

    // Hold the software queue behind a CPU-controlled gate, independent of GPU speed.
    shared_engine::D3D12Completion completion;
    CHECK(SUCCEEDED(queue->Wait(gate.Get(), 1)));
    completion.BeginSubmission();
    CHECK(completion.Signal(*queue.Get(), *done.Get()));
    CHECK(!completion.CanRelease(*queue.Get(), *done.Get()));
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(event);
    CHECK(SUCCEEDED(done->SetEventOnCompletion(completion.LastSignal(), event)));
    CHECK(SUCCEEDED(gate->Signal(1)));
    CHECK(WaitForSingleObject(event, 5000) == WAIT_OBJECT_0);
    CloseHandle(event);
    CHECK(done->GetCompletedValue() == completion.LastSignal());
    CHECK(completion.CanRelease(*queue.Get(), *done.Get()));

    // Independent presenters may close concurrently while their shared queue is
    // blocked. Each thread owns exactly one completion state and one fence.
    constexpr unsigned count = 8;
    std::array<std::thread, count> closing;
    std::atomic<unsigned> waiting{0};
    CHECK(SUCCEEDED(queue->Wait(gate.Get(), 2)));
    for (auto& worker : closing) {
        worker = std::thread([&] {
            ComPtr<ID3D12Fence> pending;
            CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&pending))));
            shared_engine::D3D12Completion state;
            state.BeginSubmission();
            CHECK(!state.CanRelease(*queue.Get(), *pending.Get()));
            CHECK(state.LastSignal() == 1);
            HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            CHECK(ready);
            CHECK(SUCCEEDED(pending->SetEventOnCompletion(state.LastSignal(), ready)));
            CHECK(!state.CanRelease(*queue.Get(), *pending.Get()));
            ++waiting;
            CHECK(WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0);
            CHECK(CloseHandle(ready));
            CHECK(pending->GetCompletedValue() == 1);
            CHECK(state.CanRelease(*queue.Get(), *pending.Get()));
        });
    }
    while (waiting.load() != count) std::this_thread::yield();
    CHECK(SUCCEEDED(gate->Signal(2)));
    for (auto& worker : closing) worker.join();
}
