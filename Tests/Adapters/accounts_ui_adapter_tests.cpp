#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"

#include <cstdlib>
#include <iostream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace single_window::adapters::presentation::dofus {

namespace {

using core::sessions::SessionKey;
constexpr SessionKey a{{1u}, {1u}, {1u}};
constexpr SessionKey b{{1u}, {2u}, {2u}};
int failures = 0;

#define CHECK(expr) do { if (!(expr)) { ++failures; std::cerr << "FAIL: " #expr "\n"; } } while (false)

struct FakeTabs {
    int current = 0;
    int releases = 0;
    int failed_tab = 0;
    bool fail_handle = false;
    int objects[3]{};
};

}  // namespace

struct AccountsUiAdapterProbe {
    static void CheckInheritedTextInput() {
        DofusUiBindings api{};
        static int leaf, parent;
        api.ve_get_panel = api.ipanel_get_focus_ctrl = api.focus_ctrl_get_focused = &leaf;
        api.runtime_invoke = [](const void*, void* node, void**, void**) -> void* { return node; };
        api.object_get_class = [](void* node) { return node; };
        api.class_get_name = [](const void* cls) { return cls == &parent ? "TextField" : "CustomEditor"; };
        api.class_get_parent = [](void* cls) -> void* { return cls == &leaf ? &parent : nullptr; };
        CHECK(IsTextInputFocusedInPanel(api, &leaf));
        api.class_get_parent = [](void*) -> void* { return nullptr; };
        CHECK(!IsTextInputFocusedInPanel(api, &leaf));
    }

    static void CheckDocumentNames() {
        DofusUiBindings api{};
        int token = 0;
        api.ve_get_name = &token;
        api.runtime_invoke = [](const void*, void* node, void**, void**) -> void* { return node; };
        api.string_length = [](void* node) {
            return static_cast<std::int32_t>(std::char_traits<char16_t>::length(static_cast<char16_t*>(node)));
        };
        api.string_chars = [](void* node) -> const char16_t* { return static_cast<char16_t*>(node); };
        char16_t renamed[] = u"renamed_document_anchor";
        char16_t other[] = u"renamed_document_anch\u00f6r";
        char16_t unnamed[] = u"";
        CHECK(FindElementByName(api, renamed, "renamed_document_anchor") == renamed);
        CHECK(FindElementByName(api, other, "renamed_document_anch?r") == nullptr);
        CHECK(FindElementByName(api, unnamed, "") == nullptr);
    }

    static void CheckAmbiguousMethod() {
        static int methods[2]{};
        DofusUiBindings api{};
        api.class_get_method = [](void*, const char*, int) -> const void* { return &methods[0]; };
        api.class_get_methods = [](void*, void** iter) -> const void* {
            if (*iter == &methods[1]) return nullptr;
            *iter = *iter ? &methods[1] : &methods[0];
            return *iter;
        };
        api.method_get_name = [](const void*) { return "fixture_setter"; };
        api.method_get_param_count = [](const void*) -> std::uint32_t { return 1u; };
        CHECK(FindMethodInHierarchy(api, methods, "fixture_setter", 1) == nullptr);
        api.method_get_name = [](const void* item) { return item == methods ? "previous" : "renamed"; };
        CHECK(FindMethodInHierarchy(api, methods, "renamed", 1) == &methods[1]);
        CHECK(FindMethodInHierarchy(api, methods, "renamed", 0) == nullptr);
    }

#ifdef _WIN32
    static void CheckWindowInput() {
        DofusAccountsUiAdapter adapter;
        // Call the adapter directly. No desktop window or input is created.
        static int forwarded = 0;
        WNDPROC sink = [](HWND, UINT, WPARAM, LPARAM) -> LRESULT { ++forwarded; return 42; };
        adapter.orig_wndproc_ = reinterpret_cast<void*>(sink);
        for (int cycle = 0; cycle < 20; ++cycle) {
            adapter.input_ready_ = true;
            adapter.queued_events_.has_key_down = true;
            adapter.capturing_shortcut_mirror_ = true;
            CHECK(adapter.HandleWindowMessage(nullptr, WM_IME_STARTCOMPOSITION, 0, 0) == 42);
            CHECK(!adapter.queued_events_.has_key_down);
            CHECK(adapter.HandleWindowMessage(nullptr, WM_KEYDOWN, 'A', 0) == 42);
            CHECK(!adapter.queued_events_.has_key_down);
            CHECK(adapter.HandleWindowMessage(nullptr, WM_IME_ENDCOMPOSITION, 0, 0) == 42);
            adapter.middle_down_key_ = a;
            adapter.queued_events_.select_key = b;
            CHECK(adapter.HandleWindowMessage(nullptr, WM_KILLFOCUS, 0, 0) == 42);
            CHECK(!adapter.input_ready_ && !adapter.queued_events_.select_key.IsValid());
            CHECK(!adapter.middle_down_key_.IsValid());
            CHECK(adapter.HandleWindowMessage(nullptr, WM_SETFOCUS, 0, 0) == 42);
            CHECK(!adapter.input_ready_);
            const auto focus = adapter.TakeWindowFocus();
            CHECK(focus.lost_since_poll && focus.focused);
            CHECK(!adapter.TakeWindowFocus().lost_since_poll);
        }
        CHECK(forwarded == 100);
    }

    static void CheckActivationClickAfterOsFocusLoss() {
        HWND desktop = GetDesktopWindow();
        RECT cr{};
        if (!desktop || !GetClientRect(desktop, &cr) || cr.right <= 10 || cr.bottom <= 10) return;

        DofusAccountsUiAdapter adapter;
        WNDPROC sink = [](HWND, UINT, WPARAM, LPARAM) -> LRESULT { return 42; };
        adapter.orig_wndproc_ = reinterpret_cast<void*>(sink);
        const float rw = static_cast<float>(cr.right);
        const float rh = static_cast<float>(cr.bottom);
        const LPARAM btn_pos = MAKELPARAM(cr.right / 4, cr.bottom / 4);
        const LPARAM tab_pos = MAKELPARAM((cr.right * 3) / 4, cr.bottom / 4);
        const UnityRect btn_rect{rw * 0.20f, rh * 0.20f, rw * 0.10f, rh * 0.10f};
        const UnityRect tab_rect{rw * 0.70f, rh * 0.20f, rw * 0.10f, rh * 0.10f};

        auto seed_layout = [&]() {
            adapter.mounted_layout_.valid = true;
            adapter.mounted_layout_.root_rect = {0.0f, 0.0f, rw, rh};
            adapter.mounted_layout_.hits = {
                {DofusAccountsUiAdapter::HitKind::GameMenuButton, {}, 1u, btn_rect},
                {DofusAccountsUiAdapter::HitKind::WidgetTab, b, 2u, tab_rect},
            };
        };

        // Lose OS focus and poll the unfocused frame (simulating window sitting in background).
        seed_layout();
        adapter.input_ready_ = true;
        CHECK(adapter.HandleWindowMessage(desktop, WM_KILLFOCUS, 0, 0) == 42);
        CHECK(!adapter.input_ready_);
        CHECK(adapter.TakeWindowFocus().lost_since_poll);
        adapter.RevokeTransientInput();

        // While still unfocused, stray clicks must NOT trigger menu open.
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONDOWN, MK_LBUTTON, btn_pos) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONUP, 0, btn_pos) == 42);
        CHECK(!adapter.queued_events_.toggle_menu);

        // Activation click on unfocused window: WM_SETFOCUS -> WM_LBUTTONDOWN -> WM_LBUTTONUP
        // before the next Unity Tick() MUST open the Accounts menu on the first click.
        CHECK(adapter.HandleWindowMessage(desktop, WM_SETFOCUS, 0, 0) == 42);
        CHECK(!adapter.input_ready_);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONDOWN, MK_LBUTTON, btn_pos) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONUP, 0, btn_pos) == 42);
        CHECK(adapter.queued_events_.toggle_menu);
        adapter.queued_events_ = {};

        // Closing session B while unfocused removes its cached tab hit so activation click ignores it.
        adapter.OnSessionClosed(b, 0u);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONDOWN, MK_LBUTTON, tab_pos) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONUP, 0, tab_pos) == 42);
        CHECK(!adapter.queued_events_.select_key.IsValid());

        // Window resize or explicit layout invalidation blocks stale activation clicks until next Tick().
        seed_layout();
        CHECK(adapter.HandleWindowMessage(desktop, WM_SIZE, 0, 0) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONDOWN, MK_LBUTTON, btn_pos) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONUP, 0, btn_pos) == 42);
        CHECK(!adapter.queued_events_.toggle_menu);

        seed_layout();
        adapter.InvalidateMountedLayout();
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONDOWN, MK_LBUTTON, btn_pos) == 42);
        CHECK(adapter.HandleWindowMessage(desktop, WM_LBUTTONUP, 0, btn_pos) == 42);
        CHECK(!adapter.queued_events_.toggle_menu);
    }
#endif

    static void CheckSharedMenuTextures() {
        using namespace core::sessions;
        SessionRegistry registry(HostIncarnation{10u});
        PortraitAssetProvider provider;
        shared_assets::loading::SharedAssetHost assets(registry, provider);
        DofusAccountsUiAdapter adapter;
        adapter.shared_assets_ = &assets;
        adapter.portrait_provider_ = &provider;
        static int released = 0;
        static bool missing = false;
        int texture = 0;
        provider.BindRuntime(
            [&](std::uint64_t id) { return id == kShowcaseAssetGlow ? &texture : nullptr; },
            [](void* value, bool) { return reinterpret_cast<std::uintptr_t>(value); },
            [](std::uintptr_t handle) { return missing ? nullptr : reinterpret_cast<void*>(handle); },
            [](std::uintptr_t) { ++released; });
        for (int cycle = 0; cycle < 20; ++cycle) {
            const auto one = registry.BeginOpen(OwnerTag{1u}).key;
            const auto two = registry.BeginOpen(OwnerTag{2u}).key;
            CHECK(registry.Publish(one) == TransitionStatus::Applied);
            CHECK(registry.Publish(two) == TransitionStatus::Applied);
            const auto before = provider.LoadsStarted();
            CHECK(adapter.ResolveSharedTexture(kShowcaseAssetGlow, one, 1u) == &texture);
            CHECK(adapter.ResolveSharedTexture(kShowcaseAssetGlow, two, 2u) == &texture);
            CHECK(provider.LoadsStarted() == before + 1u);
            CHECK(registry.Close(one) == CloseStatus::ClosedPhysically);
            adapter.OnSessionClosed(one, 3u);
            CHECK(provider.ActiveHandleCount() == 1u);
            adapter.CloseMenuWindow(4u);
            CHECK(provider.ActiveHandleCount() == 0u);
            CHECK(released == 2 * cycle + 1);
            CHECK(assets.HostLedger().duplicate_release_attempts == 0u);

            missing = true;
            CHECK(adapter.ResolveSharedTexture(kShowcaseAssetGlow, two, 5u) == nullptr);
            CHECK(provider.ActiveHandleCount() == 0u);
            missing = false;
            adapter.CloseMenuWindow(6u);
            CHECK(registry.Close(two) == CloseStatus::ClosedPhysically);
            CHECK(assets.HostLedger().IsDrained() && assets.Releases().PendingCount() == 0u);
        }
        CHECK(released == 40);
        provider.ClearRuntime();
    }

    static void CheckAmbiguousDocument() {
        DofusAccountsUiAdapter adapter;
        static int reads = 0;
        adapter.initialized_ = true;
        adapter.b_.gchandle_get_target = [](std::uintptr_t handle) -> void* {
            ++reads;
            return reinterpret_cast<void*>(handle);
        };
        adapter.b_.runtime_invoke = [](const void*, void*, void**, void**) -> void* { return nullptr; };
        DofusUiFrameInput input{};
        input.active_session = a;
        input.slot_count = 2u;
        input.slots[0].key = a;
        input.slots[1].key = b;
        input.slots[0].active = input.slots[1].active = true;
        input.slots[0].ui_doc_gchandle = input.slots[1].ui_doc_gchandle = 7u;
        adapter.queued_events_.close_key = b;
        adapter.Tick(input);
        CHECK(reads == 0);
        CHECK(!adapter.queued_events_.close_key.IsValid());
        input.slots[1].active = false;
        CHECK(input.ActiveDocument() == 0u);
        input.slots[1].ui_doc_gchandle = 8u;
        CHECK(input.ActiveDocument() == 7u);
        ++input.active_session.generation.value;
        CHECK(input.ActiveDocument() == 0u);
        input.active_session = a;
        input.slot_count = input.slots.size() + 1u;
        CHECK(input.ActiveDocument() == 0u);
    }

    static void CheckPartialRebuild() {
        DofusAccountsUiAdapter adapter;
        static FakeTabs tabs;
        auto& api = adapter.b_;
        api.runtime_invoke = [](const void*, void*, void**, void**) -> void* { return nullptr; };
        api.string_new = [](const char*) -> void* { return nullptr; };
        api.object_new = [](void*) -> void* {
            const auto index = ++tabs.current;
            return index == tabs.failed_tab && !tabs.fail_handle ? nullptr : &tabs.objects[index];
        };
        api.gchandle_new = [](void* value, bool) -> std::uintptr_t {
            if (tabs.fail_handle && tabs.current == tabs.failed_tab) return 0u;
            return reinterpret_cast<std::uintptr_t>(value);
        };
        api.gchandle_get_target = [](std::uintptr_t handle) { return reinterpret_cast<void*>(handle); };
        api.gchandle_free = [](std::uintptr_t) { ++tabs.releases; };
        adapter.widget_tabs_row_gch_ = reinterpret_cast<std::uintptr_t>(&tabs.objects[0]);
        adapter.rendered_accounts_.resize(2u);
        adapter.rendered_accounts_[0].key = a;
        adapter.rendered_accounts_[1].key = b;
        int acquired = 1;
        for (int cycle = 0; cycle < 20; ++cycle) {
            tabs.current = 0;
            tabs.failed_tab = cycle % 3;
            tabs.fail_handle = cycle % 2 != 0;
            adapter.RebuildWidgetTabs({}, nullptr);
            adapter.CollectHitTargets();
            const auto& hits = adapter.scratch_hits_;
            CHECK(hits.size() == (tabs.failed_tab ? 1u : 2u));
            for (const auto& hit : hits) {
                ++acquired;
                const auto* element = api.gchandle_get_target(hit.ve_gchandle);
                CHECK(hit.key == (element == &tabs.objects[1] ? a : b));
            }
        }
        adapter.DetachWidget();
        adapter.CollectHitTargets();
        CHECK(adapter.scratch_hits_.empty());
        CHECK(tabs.releases == acquired);
    }

    static void CheckInputRevocation() {
        DofusAccountsUiAdapter adapter;
        adapter.queued_events_.close_key = b;
        adapter.queued_events_.select_key = a;
        adapter.queued_events_.has_key_down = true;
        adapter.queued_events_.wheel_delta = 1;
        adapter.capturing_shortcut_mirror_ = true;
        adapter.hits_.push_back({DofusAccountsUiAdapter::HitKind::WidgetTab, b, 1u, {}});
        adapter.RevokeTransientInput();
        CHECK(!adapter.queued_events_.close_key.IsValid());
        CHECK(!adapter.queued_events_.select_key.IsValid());
        CHECK(!adapter.queued_events_.has_key_down && adapter.queued_events_.wheel_delta == 0);
        CHECK(!adapter.capturing_shortcut_mirror_);
        CHECK(adapter.hits_.empty());
    }

    static void CheckTabRetirement() {
        DofusAccountsUiAdapter adapter;
        using Kind = DofusAccountsUiAdapter::HitKind;
        adapter.hits_ = {{Kind::WidgetTab, a, 1u, {}}, {Kind::MenuCardSelect, a, 2u, {}},
                         {Kind::WidgetTab, b, 3u, {}}};
        adapter.queued_events_.close_key = a;
        adapter.queued_events_.select_key = b;
        adapter.OnSessionClosed(a, 0u);
        CHECK(adapter.hits_.size() == 1u && adapter.hits_.front().key == b);
        CHECK(!adapter.queued_events_.close_key.IsValid());
        CHECK(adapter.queued_events_.select_key == b);
    }

    static void CheckMiddleClickOwnership() {
        DofusAccountsUiAdapter adapter;
        auto replacement = a;
        ++replacement.generation.value;
        adapter.HandleMiddleButtonLocked(true, a);
        adapter.HandleMiddleButtonLocked(false, replacement);
        CHECK(!adapter.queued_events_.close_key.IsValid());
        adapter.HandleMiddleButtonLocked(true, b);
        adapter.RevokeTransientInput();
        adapter.HandleMiddleButtonLocked(false, b);
        CHECK(!adapter.queued_events_.close_key.IsValid());
        adapter.HandleMiddleButtonLocked(true, b);
        adapter.HandleMiddleButtonLocked(false, b);
        CHECK(adapter.queued_events_.close_key == b);
    }

    static void CheckMenuFingerprintStableAcrossLookRefresh() {
        DofusAccountsUiAdapter adapter;
        adapter.rendered_accounts_.resize(2u);
        adapter.rendered_accounts_[0].key = a;
        adapter.rendered_accounts_[0].in_game = true;
        adapter.rendered_accounts_[0].breed_id = 10;
        adapter.rendered_accounts_[0].label = "PlayerA";
        adapter.rendered_accounts_[0].look_gchandle = 0u;

        adapter.rendered_accounts_[1].key = b;
        adapter.rendered_accounts_[1].in_game = true;
        adapter.rendered_accounts_[1].breed_id = 7;
        adapter.rendered_accounts_[1].label = "PlayerB";
        adapter.rendered_accounts_[1].look_gchandle = 1001u;

        const std::uint64_t fp_no_look = adapter.ComputeMenuFingerprint();
        adapter.rendered_accounts_[0].look_gchandle = 2001u;
        const std::uint64_t fp_with_look = adapter.ComputeMenuFingerprint();
        CHECK(fp_no_look != fp_with_look);

        // Replacing look_gchandle on map change (another non-zero handle) must keep the
        // menu fingerprint stable so 3D cards are not torn down and rebuilt.
        adapter.rendered_accounts_[0].look_gchandle = 9001u;
        adapter.rendered_accounts_[1].look_gchandle = 9002u;
        CHECK(adapter.ComputeMenuFingerprint() == fp_with_look);
    }
};

}  // namespace single_window::adapters::presentation::dofus

int main() {
    using namespace single_window::adapters::presentation::dofus;
#ifdef _WIN32
    AccountsUiAdapterProbe::CheckWindowInput();
    AccountsUiAdapterProbe::CheckActivationClickAfterOsFocusLoss();
#endif
    AccountsUiAdapterProbe::CheckPartialRebuild();
    AccountsUiAdapterProbe::CheckAmbiguousMethod();
    AccountsUiAdapterProbe::CheckDocumentNames();
    AccountsUiAdapterProbe::CheckInheritedTextInput();
    AccountsUiAdapterProbe::CheckAmbiguousDocument();
    AccountsUiAdapterProbe::CheckInputRevocation();
    AccountsUiAdapterProbe::CheckTabRetirement();
    AccountsUiAdapterProbe::CheckMiddleClickOwnership();
    AccountsUiAdapterProbe::CheckMenuFingerprintStableAcrossLookRefresh();
    AccountsUiAdapterProbe::CheckSharedMenuTextures();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
