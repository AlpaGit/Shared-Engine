#include "presentation/window_visibility.h"
#include "sessions/ui_state.h"
#include "world/world_state.h"
#include "test_check.h"
#include <array>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace shared_engine;
std::vector<std::string> records;
int focus = 2;
int forwarded = 0;
int receiver, context, method;
void* expected = nullptr;

void Receive(void* target, void* exception, void* data, const void* operation) {
    CHECK(target == &receiver && exception == expected && data == &context && operation == &method);
    ++forwarded;
}

void Report(void* exception) {
    expected = exception;
    const int before = forwarded;
    AppelSondeExceptionUnity(&receiver, exception, &context, reinterpret_cast<const void*>(&Receive), &method);
    CHECK(forwarded == before + 1);
}
}

namespace shared_engine {
void Log(const char* line) { records.emplace_back(line); }
int SessionFenetrePremierPlan() { return focus; }
bool FenetreSecondaireAuPremierPlan() { return EstSessionSecondaire(focus); }
}

int main() {
    using namespace shared_engine;
    std::array<int, 40> types{};
    mainThread = GetCurrentThreadId();
    api.objectGetClass = [](void* item) { return item; };
    api.classGetName = [](void*) { return "TestException"; };
    Report(&types[0]);
    mondes[1].cree = true;
    Report(nullptr);
    std::thread background([&] { Report(&types[0]); });
    background.join();
    CHECK(records.empty());

    sessionVisuelle = 1;
    Report(&types[0]);
    Report(&types[0]);
    CHECK(records.size() == 1 && records[0] == "exception_probe=TestException session=B focus=C");
    sessionVisuelle = 2;
    Report(&types[0]);
    CHECK(records.size() == 2 && records[1] == "exception_probe=TestException session=C focus=C");
    for (auto& type : types) Report(&type);
    CHECK(records.size() == 32);
    // The per-class cap must not suppress a different type of diagnostic.
    verboseLogging.store(true);
    bool logged = false;
    SignaleAppelHorsContexte("paint", logged);
    CHECK(!logged);
    sessionVisuelle = SESSION_INDETERMINEE;
    focus = 0;
    SignaleAppelHorsContexte("paint", logged);
    CHECK(!logged);
    focus = 1;
    SignaleAppelHorsContexte("paint", logged);
    SignaleAppelHorsContexte("paint", logged);
    CHECK(logged && records.size() == 33 && records.back() == "out_of_context_probe=paint");
}
