// ==WindhawkMod==
// @id native-audio-router
// @name Native Audio Router (physical pointer test)
// @description Choose a Windows output device from each Quick Settings mixer row
// @description:zh-CN 在任务栏原生音量合成器中选择逐应用输出设备
// @version 0.0.22
// @author KKKKeybird
// @github https://github.com/KKKKeybird
// @homepage https://github.com/KKKKeybird/native-audio-router
// @architecture x86-64
// @include ShellHost.exe
// @compilerOptions -lruntimeobject -loleaut32 -lole32 -lgdi32 -ldwmapi -lversion -lshcore
// @license MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Native Audio Router

Adds an output-device menu to application volume rows in Windows 11 Quick
Settings. Use a row's arrow to select a device or follow the system default.
Each pick is the same per-application output setting as Settings > System >
Sound > Volume mixer: Windows saves it for the current user, and it keeps
working after the mod is disabled or removed.

The mod does not route audio and keeps no copy of the selection. It only adds
a shortcut to the Windows setting, so there is nothing to restore on unload.
To change a choice, use the same arrow or the Volume mixer page; choose
"Default" there to follow the system default again. Apps that retain their
original audio stream may need playback restarted.

![Output device menu in Windows 11 Quick Settings](https://raw.githubusercontent.com/KKKKeybird/native-audio-router/main/docs/images/taskbar-output-menu.png)

This diagnostic build targets Windows 11 x64.

## 中文

在任务栏快捷设置的「声音输出」页中，为应用音量行加入设备菜单。通过行尾
箭头选择设备或跟随系统默认。每次选择写入的就是 Windows 自身的逐应用输出
设置（与「设置 > 系统 > 声音 > 音量合成器」相同），由 Windows 按当前用户
保存，模块停用或移除后仍然有效。

模块不接管音频，也不另存一份选择状态，只是为 Windows 设置提供一个等价的
快捷入口，因此卸载时没有需要还原的内容。要修改选择，用同一个箭头，或到
「设置 > 系统 > 声音 > 音量合成器」操作；在那里选择「默认」即可重新跟随
系统默认。部分应用需要重新开始播放，才能切换现有音频流。

此诊断版面向 Windows 11 x64。

See the [project repository](https://github.com/KKKKeybird/native-audio-router)
for source and test status.

### Issue #1 physical pointer test (0.0.22)

This test keeps the native MenuFlyout. When XAML misses the visible first
item and hits its displaced position, a transparent input surface uses
visible row bounds for pointer selection. Native keyboard selection stays enabled.

Use the output menu as usual. This build automatically writes
`trace.log` and small pixel snapshots to the `menu-diagnostics-0.0.22` folder in
Windhawk's mod storage, even with Windhawk debug logging turned off.
The fallback folder is `%TEMP%\native-audio-router-menu-diagnostics-0.0.22`.
The same menu session number correlates Win32 mouse messages, XAML pointer
events, native geometry checks, item clicks, and output selection readback.
It takes a snapshot when the menu first appears and up to two more when the
pointer pauses at different positions. A red marker shows the pointer.

The text log includes the snapshot's exact screen bounds and file path. It
rotates at 2 MiB and keeps one previous file. The build cycles through 24
snapshot files. Cursor sampling stops after 30 seconds or when the menu closes.
Files stay on this computer. Images may contain device labels and nearby
desktop content. Review them before sharing.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- disableMenuPixelSnapshots: false
  $name: Disable pixel snapshots
  $description: Keep collecting automatic text logs without saving screenshots.
*/
// ==/WindhawkModSettings==

#include <windows.h>
#include <dwmapi.h>
#include <unknwn.h>
#include <mmdeviceapi.h>
#include <shellscalingapi.h>
#include <windhawk_utils.h>

#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.Devices.Input.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Data.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Input.h>

#include <functional>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>
#include <optional>
#include <vector>

// Windhawk's MinGW headers hide this declaration at the default NTDDI level.
STDAPI GetDpiForMonitor(HMONITOR monitor, MONITOR_DPI_TYPE type, UINT* x, UINT* y);

namespace {

namespace X = winrt::Windows::UI::Xaml;
namespace C = X::Controls;
namespace F = winrt::Windows::Foundation;
namespace Core = winrt::Windows::UI::Core;

const std::filesystem::path& DiagnosticDirectory() {
    [[clang::no_destroy]] static const auto directory = [] {
        wchar_t storage[1024]{};
        const size_t length = Wh_GetModStoragePath(storage, ARRAYSIZE(storage));
        if (length && length < ARRAYSIZE(storage)) {
            auto path = std::filesystem::path(storage) / L"menu-diagnostics-0.0.22";
            std::error_code error;
            std::filesystem::create_directories(path, error);
            if (!error) return path;
        }
        const DWORD tempLength = GetTempPathW(ARRAYSIZE(storage), storage);
        if (!tempLength || tempLength >= ARRAYSIZE(storage)) return std::filesystem::path{};
        auto path = std::filesystem::path(storage) / L"native-audio-router-menu-diagnostics-0.0.22";
        std::error_code error;
        std::filesystem::create_directories(path, error);
        return error ? std::filesystem::path{} : path;
    }();
    return directory;
}

void WriteDiagnostic(int line, PCWSTR format, ...) noexcept {
    try {
        wchar_t message[2048]{};
        va_list args;
        va_start(args, format);
        const int formatted = std::vswprintf(message, ARRAYSIZE(message), format, args);
        va_end(args);
        if (formatted < 0) return;
        char utf8[8192]{};
        const int length = WideCharToMultiByte(CP_UTF8, 0, message, formatted,
                                               utf8, sizeof(utf8), nullptr, nullptr);
        if (!length) return;

        const auto& directory = DiagnosticDirectory();
        if (directory.empty()) return;
        [[clang::no_destroy]] static std::mutex fileMutex;
        std::lock_guard lock(fileMutex);
        const auto path = directory / L"trace.log";
        std::error_code error;
        if (const auto size = std::filesystem::file_size(path, error); !error && size >= 2 * 1024 * 1024) {
            const auto previous = directory / L"trace.previous.log";
            if (!MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
        }
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        char stamp[128]{};
        std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ pid=%lu tid=%lu line=%d ",
                      utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                      utc.wMilliseconds, GetCurrentProcessId(), GetCurrentThreadId(), line);
        std::ofstream file(path, std::ios::binary | std::ios::app);
        file << stamp;
        file.write(utf8, length);
        file << '\n';
    } catch (...) {
        // Diagnostics must never interrupt ShellHost.
    }
}

#define Trace(...) WriteDiagnostic(__LINE__, __VA_ARGS__)

HRESULT (WINAPI* originalTemplate)(void*);
HRESULT (WINAPI* originalFocus)(void*, void*);
void (WINAPI* originalLoaded)(void*, void*, void*);
decltype(&LoadLibraryExW) originalLoadLibraryExW;
std::atomic_bool stopping{};
std::atomic_bool watchReady{};
std::atomic_bool hookAttempted{};
std::mutex hookInstallLock;
std::mutex dispatcherLock;
[[clang::no_destroy]] Core::CoreDispatcher dispatcher{nullptr};
std::atomic_uint64_t endpointGeneration{1};
[[clang::no_destroy]] winrt::com_ptr<IMMDeviceEnumerator> endpointEnumerator;
[[clang::no_destroy]] winrt::com_ptr<IMMNotificationClient> endpointNotifications;
bool endpointWatchAttempted{};

struct EndpointNotifications : winrt::implements<EndpointNotifications, IMMNotificationClient> {
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override {
        return Invalidate();
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override { return Invalidate(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) noexcept override { return Invalidate(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole, LPCWSTR) noexcept override {
        return flow == eRender ? Invalidate() : S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override {
        return Invalidate();
    }

    static HRESULT Invalidate() noexcept {
        ++endpointGeneration;
        return S_OK;
    }
};

enum class MenuRequest { None, Warm, Open };

struct PointerSurface {
    C::Primitives::Popup popup{nullptr};
    C::Grid grid{nullptr};
    X::FrameworkElement presenter{nullptr};
    C::ScrollViewer scroll{nullptr};
    X::UIElement::PointerMoved_revoker moved;
    X::UIElement::PointerPressed_revoker pressed;
    X::UIElement::PointerReleased_revoker released;
    X::UIElement::PointerExited_revoker exited;
    X::UIElement::PointerCanceled_revoker canceled;
    X::UIElement::PointerCaptureLost_revoker lost;
    X::UIElement::PointerWheelChanged_revoker wheel;
    int hover{-1}, down{-1};
    unsigned id{};
};

struct InputLayerTrace {
    struct Observer {
        X::UIElement element;
        X::RoutedEvent event;
        F::IInspectable handler;
    };
    std::vector<Observer> observers;
    HHOOK hook{};
    unsigned session{};
    unsigned packets{};
    HWND host{};
};

std::atomic_uint inputSessions{};
thread_local InputLayerTrace* activeInputTrace{};

LRESULT CALLBACK ObserveMouseMessage(int code, WPARAM message, LPARAM data) noexcept {
    auto* trace = activeInputTrace;
    if (code == HC_ACTION && trace && !stopping && data && trace->packets < 64 &&
        (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK ||
         message == WM_NCLBUTTONDOWN || message == WM_NCLBUTTONUP || message == WM_NCLBUTTONDBLCLK)) {
        ++trace->packets;
        const auto& hit = *reinterpret_cast<const MOUSEHOOKSTRUCT*>(data);
        POINT physical{};
        const bool known = GetPhysicalCursorPos(&physical);
        Trace(L"Input layers: menu=%u Win32 message=0x%04X messageTime=%ld receiver=%p hitTest=%u screen=(%ld,%ld) physicalValid=%d physical=(%ld,%ld)",
              trace->session, static_cast<unsigned>(message), GetMessageTime(), hit.hwnd, hit.wHitTestCode,
              hit.pt.x, hit.pt.y, known, physical.x, physical.y);
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void StopInputTrace(InputLayerTrace& trace) noexcept {
    if (activeInputTrace == &trace) activeInputTrace = nullptr;
    if (trace.hook) {
        if (!UnhookWindowsHookEx(trace.hook)) Trace(L"Input layers: mouse observer removal failed error=%lu", GetLastError());
        trace.hook = nullptr;
    }
    for (auto& entry : trace.observers) {
        try {
            entry.element.RemoveHandler(entry.event, entry.handler);
        } catch (...) {
            Trace(L"Input layers: XAML observer removal failed hr=0x%08X",
                  static_cast<unsigned>(winrt::to_hresult().value));
        }
    }
    trace.observers.clear();
    if (trace.session) {
        Trace(L"Input layers: menu=%u observers stopped, win32Packets=%u", trace.session, trace.packets);
        trace.session = 0;
    }
}

void ObserveXamlPointer(InputLayerTrace& trace, const X::UIElement& element, int itemIndex, bool pressed) {
    const auto event = pressed ? X::UIElement::PointerPressedEvent() : X::UIElement::PointerReleasedEvent();
    const auto session = trace.session;
    const auto host = trace.host;
    const auto handler = winrt::box_value(X::Input::PointerEventHandler(
        [session, host, itemIndex, pressed](const F::IInspectable& sender, const X::Input::PointerRoutedEventArgs& args) {
            if (stopping) return;
            try {
                const auto element = sender.as<X::UIElement>();
                const auto local = args.GetCurrentPoint(element);
                const auto point = local.Position();
                const auto root = args.GetCurrentPoint(nullptr).Position();
                const auto source = args.OriginalSource();
                const auto rootInfo = element.XamlRoot();
                POINT physical{}, origin{};
                RECT client{};
                const bool known = GetPhysicalCursorPos(&physical);
                const double scale = rootInfo ? rootInfo.RasterizationScale() : 0;
                const auto rootSize = rootInfo ? rootInfo.Size() : F::Size{};
                const bool comparable = known && host && scale > 0 &&
                    GetClientRect(host, &client) && ClientToScreen(host, &origin) &&
                    std::abs(client.right - rootSize.Width * scale) <= 2 &&
                    std::abs(client.bottom - rootSize.Height * scale) <= 2;
                const auto bounds = element.ActualSize();
                Trace(L"Input layers: menu=%u XAML %ls item=%d handled=%d pointerId=%u source=%ls messageTime=%ld eventRootDIP=(%.2f,%.2f) itemDIP=(%.2f,%.2f) itemSize=(%.2f,%.2f) physicalValid=%d physical=(%ld,%ld) hostComparisonValid=%d hostDeltaDIP=(%.2f,%.2f)",
                      session, pressed ? L"pressed" : L"released", itemIndex, args.Handled(),
                      local.PointerId(), source ? winrt::get_class_name(source).c_str() : L"", GetMessageTime(),
                      root.X, root.Y, point.X, point.Y, bounds.x, bounds.y, known, physical.x, physical.y,
                      comparable, comparable ? root.X - (physical.x - origin.x) / scale : 0.0,
                      comparable ? root.Y - (physical.y - origin.y) / scale : 0.0);
            } catch (...) {
                Trace(L"Input layers: menu=%u XAML observer failed hr=0x%08X", session,
                      static_cast<unsigned>(winrt::to_hresult().value));
            }
        }));
    trace.observers.push_back({element, event, handler});
    try {
        element.AddHandler(event, handler, true);
    } catch (...) {
        trace.observers.pop_back();
        throw;
    }
}

void StartInputTrace(InputLayerTrace& trace, const C::Button& anchor,
                     const std::vector<X::FrameworkElement>& items) noexcept {
    trace.session = ++inputSessions;
    try {
        POINT cursor{};
        if (GetPhysicalCursorPos(&cursor)) trace.host = GetAncestor(WindowFromPhysicalPoint(cursor), GA_ROOT);
        DWORD process{};
        if (!trace.host || !GetWindowThreadProcessId(trace.host, &process) || process != GetCurrentProcessId()) {
            trace.host = nullptr;
        }
        if (!activeInputTrace) {
            trace.hook = SetWindowsHookExW(WH_MOUSE, ObserveMouseMessage, nullptr, GetCurrentThreadId());
            if (trace.hook) activeInputTrace = &trace;
            else Trace(L"Input layers: menu=%u Win32 observer unavailable error=%lu", trace.session, GetLastError());
        }
        if (const auto root = anchor.XamlRoot()) {
            if (const auto content = root.Content()) {
                ObserveXamlPointer(trace, content, -1, true);
                ObserveXamlPointer(trace, content, -1, false);
            }
        }
        for (size_t i = 0; i < std::min<size_t>(items.size(), 32); ++i) {
            ObserveXamlPointer(trace, items[i], static_cast<int>(i), true);
            ObserveXamlPointer(trace, items[i], static_cast<int>(i), false);
        }
        Trace(L"Input layers: menu=%u host=%p win32Observer=%d xamlObservers=%zu",
              trace.session, trace.host, trace.hook != nullptr, trace.observers.size());
    } catch (...) {
        Trace(L"Input layers: menu=%u observer initialization failed hr=0x%08X", trace.session,
              static_cast<unsigned>(winrt::to_hresult().value));
    }
}

struct MenuDiagnostics {
    InputLayerTrace input;
    X::DispatcherTimer timer{nullptr};
    winrt::event_token tick{};
    winrt::event_token closed{};
    std::vector<X::UIElement::PointerEntered_revoker> enters;
    std::optional<POINT> lastCursor;
    std::optional<POINT> lastImageCursor;
    ULONGLONG cursorMovedAt{};
    ULONGLONG deadline{};
    bool loggedLayout{};
    bool capturePixels{};
    unsigned images{};
    std::optional<PointerSurface> surface;
    winrt::weak_ref<F::IInspectable> readbackModel;
    int32_t readbackItem{};
    ULONGLONG readbackAt{};
};

struct Row {
    winrt::weak_ref<C::Grid> grid;
    winrt::weak_ref<C::Slider> slider;
    C::ColumnDefinition column{nullptr};
    C::Button button{nullptr};
    C::MenuFlyout menu{nullptr};
    winrt::event_token click{};
    std::vector<std::pair<C::ToggleMenuFlyoutItem, winrt::event_token>> itemClicks;
    X::DispatcherTimer refresh{nullptr};
    winrt::event_token tick{};
    ULONGLONG deadline{};
    MenuRequest request{MenuRequest::None};
    winrt::weak_ref<F::IInspectable> requestModel;
    MenuDiagnostics diagnostics;
    C::Primitives::FlyoutBase::Closing_revoker closing;
    ULONGLONG retainUntil{};
    int32_t checkedIndex{-1};
    std::function<void(int,bool)> choose;
};

struct Mixer {
    winrt::weak_ref<X::FrameworkElement> element;
    std::vector<std::pair<winrt::weak_ref<C::ListViewBase>, winrt::event_token>> containerEvents;
};

struct Selection {
    int32_t index;
    std::vector<winrt::hstring> names;
};

struct CachedOutputs {
    winrt::weak_ref<F::IInspectable> model;
    uint64_t generation;
    Selection selection;
};

struct Pending {
    winrt::weak_ref<F::IInspectable> model;
    winrt::hstring applied;
    ULONGLONG verifyUntil{};
};

[[clang::no_destroy]] std::list<Row> rows;
std::vector<Mixer> mixers;
std::vector<Pending> pendingSelections;
std::vector<CachedOutputs> outputCache;

void StartEndpointWatch() {
    if (endpointWatchAttempted) return;
    endpointWatchAttempted = true;
    try {
        winrt::com_ptr<IMMDeviceEnumerator> enumerator;
        winrt::check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                             CLSCTX_INPROC_SERVER, IID_PPV_ARGS(enumerator.put())));
        auto notifications = winrt::make<EndpointNotifications>();
        winrt::check_hresult(enumerator->RegisterEndpointNotificationCallback(notifications.get()));
        endpointEnumerator = std::move(enumerator);
        endpointNotifications = std::move(notifications);
        Trace(L"Audio endpoint change notifications registered");
    } catch (...) {
        Trace(L"Endpoint notifications unavailable, device cache disabled (0x%08X)",
               static_cast<unsigned>(winrt::to_hresult().value));
    }
}

X::Data::ICustomProperty Property(const F::IInspectable& model, const wchar_t* name) {
    if (!model) return nullptr;
    const auto properties = model.try_as<X::Data::ICustomPropertyProvider>();
    return properties ? properties.GetCustomProperty(name) : nullptr;
}

F::IInspectable Model(const C::Slider& slider) {
    auto node = X::Media::VisualTreeHelper::GetParent(slider);
    C::ListViewItem item{nullptr};
    while (node) {
        if (!item) item = node.try_as<C::ListViewItem>();
        if (const auto list = node.try_as<C::ListViewBase>(); list && item) {
            const auto model = list.ItemFromContainer(item);
            if (model && model != X::DependencyProperty::UnsetValue() &&
                winrt::get_class_name(model) == L"ControlCenter.QuickActionViewModel") {
                return model;
            }
            return nullptr;
        }
        node = X::Media::VisualTreeHelper::GetParent(node);
    }
    return nullptr;
}

std::optional<uint32_t> ReadSelectedIndex(const F::IInspectable& model) {
    const auto selected = Property(model, L"SelectedOutput");
    if (!selected || !selected.CanRead()) return std::nullopt;
    const auto value = selected.GetValue(model).try_as<F::IPropertyValue>();
    if (!value || value.Type() != F::PropertyType::UInt32) return std::nullopt;
    return value.GetUInt32();
}

std::optional<Selection> ReadSelection(const F::IInspectable& model) {
    const auto options = Property(model, L"PossibleOutputs");
    // On this native model, QuickActionDataProperty::CanWrite always returns
    // false. Its SetValue implementation still forwards SelectedOutput to
    // the Windows setting item. This applies only to the checked model class.
    if (!options || !options.CanRead()) return std::nullopt;
    const auto list = options.GetValue(model).try_as<X::Interop::IBindableVector>();
    if (!list) return std::nullopt;
    const auto index = ReadSelectedIndex(model);
    const auto count = list.Size();
    if (!index || count > 128 || *index >= count) return std::nullopt;
    Selection state{static_cast<int32_t>(*index), {}};
    state.names.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        auto name = winrt::unbox_value_or<winrt::hstring>(list.GetAt(i), L"");
        if (name.empty()) return std::nullopt;
        state.names.push_back(std::move(name));
    }
    return state;
}

bool UniqueName(const Selection& state, const winrt::hstring& name) {
    return std::ranges::count(state.names, name) == 1;
}

auto FindPending(const F::IInspectable& model) {
    const auto now = GetTickCount64();
    std::erase_if(pendingSelections, [now](const auto& entry) {
        return !entry.model.get() || (entry.verifyUntil && now >= entry.verifyUntil);
    });
    return std::ranges::find_if(pendingSelections, [&model](const auto& entry) {
        return entry.model.get() == model;
    });
}

void UpdateMenuIndex(const F::IInspectable& model, Selection& selection,
                     std::optional<uint32_t> reported) {
    const auto pending = FindPending(model);
    if (pending != pendingSelections.end() && GetTickCount64() < pending->verifyUntil) {
        const auto requested = std::ranges::find(selection.names, pending->applied);
        if (requested != selection.names.end() && UniqueName(selection, pending->applied)) {
            const auto index = static_cast<uint32_t>(requested - selection.names.begin());
            selection.index = static_cast<int32_t>(index);
            if (reported && *reported == index) {
                 Trace(L"Native output selection confirmed at index %u", index);
                 pendingSelections.erase(pending);
             }
            return;
        }
    }
    if (reported && *reported < selection.names.size()) selection.index = static_cast<int32_t>(*reported);
}

bool Select(const F::IInspectable& model, const Selection& shown, int32_t index) {
    const auto current = ReadSelection(model);
    if (!current) {
        Trace(L"Output selection skipped: cannot read current native device list or selected index");
        return false;
    }
    if (current->names != shown.names) {
        Trace(L"Output selection skipped: device list changed (shown=%zu, current=%zu); reopen menu",
               shown.names.size(), current->names.size());
        std::erase_if(outputCache, [&model](const auto& entry) { return entry.model.get() == model; });
        return false;
    }
    if (index < 0 || static_cast<size_t>(index) >= current->names.size()) {
        Trace(L"Output selection skipped: index %d is out of range", index);
        return false;
    }
    // The old device name may be ambiguous, but only the uniquely named
    // destination is used for the pending selection. Windows owns the index.
    if (!UniqueName(*current, current->names[index])) {
        Trace(L"Output selection skipped: destination name is ambiguous at index %d", index);
        return false;
    }
    auto pending = FindPending(model);
    const auto now = GetTickCount64();
    const auto& reported = current->names[current->index];
    const auto& requested = current->names[index];
    const bool awaiting = pending != pendingSelections.end() && now < pending->verifyUntil;
    if (awaiting ? pending->applied == requested : current->index == index) {
        Trace(L"Output selection skipped: index %d is already selected or pending", index);
        return true;
    }
    const auto property = Property(model, L"SelectedOutput");
    if (!property) {
        Trace(L"Output selection skipped: SelectedOutput property unavailable");
        return false;
    }
    winrt::hstring previous;
    const bool added = pending == pendingSelections.end();
    if (added) {
        pendingSelections.push_back({winrt::make_weak(model), requested, 0});
        pending = pendingSelections.end() - 1;
    } else {
        previous = pending->applied;
        pending->applied = requested;
    }
    try {
        property.SetValue(model, winrt::box_value(static_cast<uint32_t>(index)));
    } catch (...) {
        if (added) {
            pendingSelections.pop_back();
        } else {
            pending->applied = previous;
        }
        throw;
    }
    pending->verifyUntil = GetTickCount64() + 1500;
    Trace(L"Requested native output index %d", index);
    return true;
}

int DpiContextKind(HANDLE context) {
    using AreEqual = BOOL(WINAPI*)(HANDLE, HANDLE);
    static const auto equal = reinterpret_cast<AreEqual>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "AreDpiAwarenessContextsEqual"));
    if (!equal || !context) return 0;
    for (int kind = -1; kind >= -5; --kind) {
        if (equal(context, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(kind)))) return kind;
    }
    return 0;
}

void LogHitWindow(PCWSTR label, HWND window, bool detailed = false) {
    if (!window) {
        Trace(L"Menu probe: %ls: no window", label);
        return;
    }
    wchar_t className[128]{};
    GetClassNameW(window, className, ARRAYSIZE(className));
    RECT rect{};
    const bool hasRect = GetWindowRect(window, &rect);
    DWORD process{};
    GetWindowThreadProcessId(window, &process);
    using GetWindowDpi = UINT(WINAPI*)(HWND);
    static const auto getWindowDpi = reinterpret_cast<GetWindowDpi>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    Trace(L"Menu probe: %ls HWND=%p root=%p class=%ls ShellHost=%d dpi=%u rectValid=%d windowRect=(%ld,%ld)-(%ld,%ld)",
           label, window, GetAncestor(window, GA_ROOT), className,
           static_cast<int>(process == GetCurrentProcessId()), getWindowDpi ? getWindowDpi(window) : 0,
           static_cast<int>(hasRect), rect.left, rect.top, rect.right, rect.bottom);
    if (!detailed) return;
    using GetContext = HANDLE(WINAPI*)(HWND);
    static const auto getContext = reinterpret_cast<GetContext>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowDpiAwarenessContext"));
    RECT frame{}, client{};
    const HRESULT frameResult = DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                                      &frame, sizeof(frame));
    const bool hasClient = GetClientRect(window, &client);
    POINT origin{};
    const bool hasOrigin = ClientToScreen(window, &origin);
    Trace(L"Menu probe: HWND=%p parent=%p owner=%p threadDpiContextOfWindow=%d style=0x%08X exStyle=0x%08X monitor=%p DWMPhysicalHr=0x%08X physicalFrame=(%ld,%ld)-(%ld,%ld) clientValid=%d clientSize=(%ld,%ld) clientOriginValid=%d clientScreen=(%ld,%ld)",
           window, GetAncestor(window, GA_PARENT), GetWindow(window, GW_OWNER),
           getContext ? DpiContextKind(getContext(window)) : 0,
           static_cast<unsigned>(GetWindowLongPtrW(window, GWL_STYLE)),
           static_cast<unsigned>(GetWindowLongPtrW(window, GWL_EXSTYLE)),
           MonitorFromWindow(window, MONITOR_DEFAULTTONULL), static_cast<unsigned>(frameResult),
           frame.left, frame.top, frame.right, frame.bottom,
           static_cast<int>(hasClient), client.right, client.bottom, static_cast<int>(hasOrigin), origin.x, origin.y);
}

void LogComponentVersion(PCWSTR label, HMODULE module) {
    wchar_t path[1024]{};
    if (!module || !GetModuleFileNameW(module, path, ARRAYSIZE(path))) {
        Trace(L"Menu probe: %ls not loaded or module path unavailable", label);
        return;
    }
    const DWORD length = GetFileVersionInfoSizeW(path, nullptr);
    std::vector<BYTE> data(length);
    void* value{};
    UINT valueSize{};
    if (!length || !GetFileVersionInfoW(path, 0, length, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", &value, &valueSize) ||
        valueSize < sizeof(VS_FIXEDFILEINFO)) {
        Trace(L"Menu probe: %ls file version unavailable", label);
        return;
    }
    const auto& version = *static_cast<const VS_FIXEDFILEINFO*>(value);
    Trace(L"Menu probe: %ls file version=%u.%u.%u.%u", label,
           HIWORD(version.dwFileVersionMS), LOWORD(version.dwFileVersionMS),
           HIWORD(version.dwFileVersionLS), LOWORD(version.dwFileVersionLS));
}

void LogMenuEnvironment() {
    using ThreadContext = HANDLE(WINAPI*)();
    static const auto getThreadContext = reinterpret_cast<ThreadContext>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetThreadDpiAwarenessContext"));
    constexpr PCWSTR versionKey = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t build[32]{}, displayVersion[32]{};
    DWORD buildSize = sizeof(build);
    DWORD displaySize = sizeof(displayVersion);
    DWORD ubr{}, ubrSize = sizeof(ubr);
    RegGetValueW(HKEY_LOCAL_MACHINE, versionKey, L"CurrentBuildNumber", RRF_RT_REG_SZ,
                 nullptr, build, &buildSize);
    RegGetValueW(HKEY_LOCAL_MACHINE, versionKey, L"DisplayVersion", RRF_RT_REG_SZ,
                 nullptr, displayVersion, &displaySize);
    const auto ubrStatus = RegGetValueW(HKEY_LOCAL_MACHINE, versionKey, L"UBR", RRF_RT_REG_DWORD,
                                        nullptr, &ubr, &ubrSize);
    Trace(L"Menu probe: Windows=%ls build=%ls UBR=%lu UBRstatus=%ld threadDpiContext=%d remoteSession=%d",
           displayVersion, build, ubr, ubrStatus, getThreadContext ? DpiContextKind(getThreadContext()) : 0,
           GetSystemMetrics(SM_REMOTESESSION));
    LogComponentVersion(L"ShellHost.exe", GetModuleHandleW(nullptr));
    LogComponentVersion(L"ControlCenter.dll", GetModuleHandleW(L"ControlCenter.dll"));
    LogComponentVersion(L"Windows.UI.Xaml.dll", GetModuleHandleW(L"Windows.UI.Xaml.dll"));
    Trace(L"Menu probe: resolved mixer hooks template=%d focus=%d loaded=%d",
           static_cast<int>(originalTemplate != nullptr), static_cast<int>(originalFocus != nullptr),
           static_cast<int>(originalLoaded != nullptr));
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return TRUE;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        const bool hasPhysicalMode = EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode);
        UINT dpiX{}, dpiY{};
        const HRESULT dpiResult = GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
        Trace(L"Menu probe: monitor=%p primary=%d reportedRect=(%ld,%ld)-(%ld,%ld) work=(%ld,%ld)-(%ld,%ld) physicalModeValid=%d physicalOrigin=(%ld,%ld) physicalSize=(%lu,%lu) rotation=%lu dpiHr=0x%08X effectiveDpi=(%u,%u)",
               monitor, static_cast<int>((info.dwFlags & MONITORINFOF_PRIMARY) != 0),
               info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom,
               info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom,
               static_cast<int>(hasPhysicalMode), mode.dmPosition.x, mode.dmPosition.y,
               mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayOrientation,
               static_cast<unsigned>(dpiResult), dpiX, dpiY);
        return TRUE;
    }, 0);
}

void LogMenuCursor(PCWSTR reason) {
    POINT physical{}, logical{};
    if (!GetPhysicalCursorPos(&physical)) {
        Trace(L"Menu probe: %ls: GetPhysicalCursorPos failed: %lu", reason, GetLastError());
        return;
    }
    const bool hasLogical = GetCursorPos(&logical);
    MONITORINFO monitor{sizeof(MONITORINFO)};
    const HMONITOR handle = MonitorFromPoint(physical, MONITOR_DEFAULTTONULL);
    const bool hasMonitor = handle && GetMonitorInfoW(handle, &monitor);
    Trace(L"Menu probe: %ls cursorPhysical=(%ld,%ld) cursorLogicalValid=%d cursorLogical=(%ld,%ld) monitorValid=%d primary=%d monitor=(%ld,%ld)-(%ld,%ld) work=(%ld,%ld)-(%ld,%ld)",
           reason, physical.x, physical.y, static_cast<int>(hasLogical), logical.x, logical.y,
           static_cast<int>(hasMonitor), static_cast<int>((monitor.dwFlags & MONITORINFOF_PRIMARY) != 0),
           monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right, monitor.rcMonitor.bottom,
           monitor.rcWork.left, monitor.rcWork.top, monitor.rcWork.right, monitor.rcWork.bottom);
    const auto hit = WindowFromPhysicalPoint(physical);
    LogHitWindow(L"window under physical cursor", hit, wcscmp(reason, L"sample") != 0);
    if (hasLogical && wcscmp(reason, L"sample") != 0) {
        const auto logicalHit = WindowFromPoint(logical);
        Trace(L"Menu probe: logical hit HWND=%p sameAsPhysical=%d", logicalHit,
               static_cast<int>(logicalHit == hit));
    }
}

void SaveMenuPixelSnapshot(POINT cursor, unsigned number) {
    using SetThreadDpi = HANDLE(WINAPI*)(HANDLE);
    static const auto setThreadDpi = reinterpret_cast<SetThreadDpi>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
    // -4 is DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2.
    const HANDLE previousDpi = setThreadDpi ? setThreadDpi(reinterpret_cast<HANDLE>(-4)) : nullptr;
    if (!previousDpi) {
        Trace(L"Menu probe: snapshot skipped, physical-pixel DPI context unavailable");
        return;
    }
    struct RestoreDpiContext {
        SetThreadDpi set;
        HANDLE previous;
        ~RestoreDpiContext() { set(previous); }
    } restoreDpi{setThreadDpi, previousDpi};
    constexpr LONG halfWidth = 192;
    constexpr LONG halfHeight = 120;
    const auto monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONULL);
    MONITORINFO monitorInfo{sizeof(MONITORINFO)};
    if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo)) {
        Trace(L"Menu probe: snapshot skipped, cursor monitor unavailable");
        return;
    }
    const auto& display = monitorInfo.rcMonitor;
    const RECT crop{std::max(display.left, cursor.x - halfWidth),
                    std::max(display.top, cursor.y - halfHeight),
                    std::min(display.right, cursor.x + halfWidth),
                    std::min(display.bottom, cursor.y + halfHeight)};
    const LONG width = crop.right - crop.left;
    const LONG height = crop.bottom - crop.top;
    if (width <= 0 || height <= 0) return;

    std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    info.bmiHeader.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(pixels.front()));

    HDC screen = GetDC(nullptr);
    if (!screen) {
        Trace(L"Menu probe: snapshot could not get the screen DC");
        return;
    }
    HDC memory = CreateCompatibleDC(screen);
    void* bits{};
    HBITMAP bitmap = memory ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0)
                            : nullptr;
    HGDIOBJ previous = bitmap ? SelectObject(memory, bitmap) : nullptr;
    const bool selected = previous && previous != HGDI_ERROR;
    const bool captured = selected &&
        BitBlt(memory, 0, 0, width, height, screen, crop.left, crop.top, SRCCOPY | CAPTUREBLT) &&
        GdiFlush();
    const DWORD captureError = captured ? ERROR_SUCCESS : GetLastError();
    if (captured) std::copy_n(static_cast<const uint32_t*>(bits), pixels.size(), pixels.begin());
    if (selected) SelectObject(memory, previous);
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    if (!captured) {
        Trace(L"Menu probe: screen pixel capture failed (Win32 error %lu)", captureError);
        return;
    }

    const LONG x = cursor.x - crop.left;
    const LONG y = cursor.y - crop.top;
    for (LONG offset : {-8L, -7L, -6L, -5L, 5L, 6L, 7L, 8L}) {
        if (x + offset >= 0 && x + offset < width) pixels[static_cast<size_t>(y) * width + x + offset] = 0x00FF3333;
        if (y + offset >= 0 && y + offset < height) pixels[static_cast<size_t>(y + offset) * width + x] = 0x00FF3333;
    }

    const auto& folder = DiagnosticDirectory();
    if (folder.empty()) {
        Trace(L"Menu probe: could not resolve snapshot storage");
        return;
    }
    static std::atomic_uint nextSnapshot{};
    const auto path = folder / (L"menu-" + std::to_wstring(nextSnapshot.fetch_add(1) % 24) + L".bmp");
    BITMAPFILEHEADER header{};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + info.bmiHeader.biSizeImage;
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    file.write(reinterpret_cast<const char*>(pixels.data()), info.bmiHeader.biSizeImage);
    file.close();
    Trace(L"Menu probe: snapshot %u rectPhysical=(%ld,%ld)-(%ld,%ld) cursorPhysical=(%ld,%ld) cursorInImage=(%ld,%ld) file=%ls",
           number, crop.left, crop.top, crop.right, crop.bottom, cursor.x, cursor.y, x, y, path.c_str());
}

void LogElementBounds(PCWSTR label, int index, const X::FrameworkElement& element) {
    const auto size = element.ActualSize();
    const auto bounds = element.TransformToVisual(nullptr).TransformBounds({0, 0, size.x, size.y});
    const auto root = element.XamlRoot();
    Trace(L"Menu probe: %ls index=%d XAML DIP rect=(%.2f,%.2f %.2fx%.2f) scale=%.3f",
           label, index, bounds.X, bounds.Y, bounds.Width, bounds.Height,
           root ? root.RasterizationScale() : 0.0);
    const auto peer = X::Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(element);
    if (peer) {
        const auto screen = peer.GetBoundingRectangle();
        Trace(L"Menu probe: %ls index=%d UIA screen rect=(%.2f,%.2f %.2fx%.2f)",
               label, index, screen.X, screen.Y, screen.Width, screen.Height);
    } else {
        Trace(L"Menu probe: %ls index=%d has no automation peer", label, index);
    }
}

void LogMenuLayout(const Row& row) {
    const auto root = row.button.XamlRoot();
    if (!root) return;
    const auto size = root.Size();
    Trace(L"Menu probe: root DIP size=%.2fx%.2f scale=%.3f monitorCount=%d remoteSession=%d",
           size.Width, size.Height, root.RasterizationScale(),
           GetSystemMetrics(SM_CMONITORS), GetSystemMetrics(SM_REMOTESESSION));
    LogHitWindow(L"foreground window", GetForegroundWindow(), true);
    DWORD windowBudget = 24;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM context) -> BOOL {
        auto& remaining = *reinterpret_cast<DWORD*>(context);
        if (IsWindowVisible(window)) {
            LogHitWindow(L"visible ShellHost UI-thread window", window, true);
            --remaining;
        }
        return remaining != 0;
    }, reinterpret_cast<LPARAM>(&windowBudget));
    LogElementBounds(L"anchor", -1, row.button);
    if (const auto content = root.Content().try_as<X::FrameworkElement>()) {
        LogElementBounds(L"root content", -1, content);
    }
    const auto popups = X::Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(root);
    Trace(L"Menu probe: open popups in anchor root=%u", popups.Size());
    for (uint32_t i = 0; i < std::min(popups.Size(), 12u); ++i) {
        const auto popup = popups.GetAt(i);
        Trace(L"Menu probe: root popup index=%u open=%d offsetDip=(%.2f,%.2f)",
               i, static_cast<int>(popup.IsOpen()), popup.HorizontalOffset(), popup.VerticalOffset());
        if (const auto bounds = popup.try_as<C::Primitives::IPopup3>()) {
            Trace(L"Menu probe: root popup index=%u requestedConstraint=%d actualConstraint=%d",
                   i, static_cast<int>(bounds.ShouldConstrainToRootBounds()),
                   static_cast<int>(bounds.IsConstrainedToRootBounds()));
        }
        if (const auto child = popup.Child().try_as<X::FrameworkElement>()) {
            Trace(L"Menu probe: root popup index=%u childClass=%ls", i, winrt::get_class_name(child).c_str());
            LogElementBounds(L"popup child", static_cast<int>(i), child);
        }
    }
    for (size_t i = 0; i < std::min<size_t>(row.itemClicks.size(), 32); ++i) {
        const auto& item = row.itemClicks[i].first;
        const auto parent = X::Media::VisualTreeHelper::GetParent(item);
        if (i == 0 && parent) {
            auto node = parent;
            for (unsigned depth = 0; node && depth < 10; ++depth) {
                Trace(L"Menu probe: first item ancestor depth=%u class=%ls",
                       depth + 1, winrt::get_class_name(node).c_str());
                node = X::Media::VisualTreeHelper::GetParent(node);
            }
        }
        Trace(L"Menu probe: item index=%zu sameRootAsAnchor=%d enabled=%d",
               i, static_cast<int>(item.XamlRoot() == root), static_cast<int>(item.IsEnabled()));
        LogElementBounds(L"item", static_cast<int>(i), item);
    }
}

F::Rect LayoutBounds(const X::FrameworkElement& element) {
    const auto size = element.ActualSize();
    return element.TransformToVisual(nullptr).TransformBounds({0, 0, size.x, size.y});
}

std::optional<F::Rect> AutomationBounds(const X::FrameworkElement& element) {
    const auto peer = X::Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(element);
    if (!peer) return std::nullopt;
    const auto bounds = peer.GetBoundingRectangle();
    if (bounds.Width <= 0 || bounds.Height <= 0) return std::nullopt;
    return bounds;
}

struct Drift { double x, y; };

std::optional<Drift> MeasureDrift(const C::Button& anchor, const X::FrameworkElement& presenter) {
    const auto a = LayoutBounds(anchor), p = LayoutBounds(presenter);
    const auto u = AutomationBounds(anchor), v = AutomationBounds(presenter);
    if (!u || !v || a.Width <= 0 || a.Height <= 0 || p.Width <= 0 || p.Height <= 0) return {};
    const double scale = u->Width / a.Width;
    if (!std::isfinite(scale) || scale <= 0 || std::abs(u->Height / scale - a.Height) > 2 ||
        std::abs(v->Width / scale - p.Width) > 3 || std::abs(v->Height / scale - p.Height) > 3) return {};
    return Drift{(v->X - u->X) / scale - (p.X - a.X), (v->Y - u->Y) / scale - (p.Y - a.Y)};
}

bool IsDuplicateOffset(double x, double y, Drift d) {
    return std::isfinite(x) && std::isfinite(y) && x >= 0 && y >= 0 &&
           (x >= 24 || y >= 24) && std::abs(d.x - x) <= 3 && std::abs(d.y - y) <= 3;
}

// Query the XAML subtree without moving the pointer or invoking a command.
// A subtree query need not follow the full popup light-dismiss path.
int ProbeItem(const Row& row, const X::FrameworkElement& presenter, double dx, double dy) noexcept {
    try {
        if (row.itemClicks.empty()) return -1;
        const auto item = row.itemClicks.front().first;
        const auto b = LayoutBounds(item);
        const F::Point pt{float(b.X + b.Width / 2 + dx), float(b.Y + b.Height / 2 + dy)};
        for (auto hit : X::Media::VisualTreeHelper::FindElementsInHostCoordinates(pt, presenter)) {
            for (int i = 0; hit && i < 16; ++i) {
                if (hit == item) return 1;
                if (hit == presenter) break;
                hit = X::Media::VisualTreeHelper::GetParent(hit).try_as<X::UIElement>();
            }
        }
        return 0;
    } catch (...) { return -1; }
}

bool Contains(F::Rect r, F::Point p) {
    return p.X >= r.X && p.Y >= r.Y && p.X < r.X + r.Width && p.Y < r.Y + r.Height;
}

int VisibleItem(Row& row, F::Point p) {
    auto& layer = *row.diagnostics.surface;
    if (!Contains(LayoutBounds(layer.presenter), p)) return -2;
    if (layer.scroll && !Contains(LayoutBounds(layer.scroll), p)) return -1;
    for (size_t i = 0; i < row.itemClicks.size(); ++i) {
        auto& item = row.itemClicks[i].first;
        if (item.IsLoaded() && item.IsEnabled() && item.Visibility() == X::Visibility::Visible &&
            Contains(LayoutBounds(item), p)) return static_cast<int>(i);
    }
    return -1;
}

void Hover(Row& row, int target, bool force = false) {
    auto& layer = *row.diagnostics.surface;
    if (target < 0) target = -1;
    if (target == layer.hover && !force) return;
    const int previous = std::exchange(layer.hover, target);
    if (previous >= 0 && previous != target)
        X::VisualStateManager::GoToState(row.itemClicks.at(previous).first, L"Normal", true);
    if (target >= 0) {
        const bool changed = X::VisualStateManager::GoToState(row.itemClicks.at(target).first,
            layer.down == target ? L"Pressed" : L"PointerOver", true);
        Trace(L"Physical: menu=%u hover=%d visual=%d", row.diagnostics.input.session, target, changed);
    }
}

void RemoveSurface(Row& row) noexcept {
    auto& probe = row.diagnostics;
    if (!probe.surface) return;
    try { Hover(row, -1); } catch (...) {}
    auto popup = probe.surface->popup;
    probe.surface.reset();
    try { if (popup) popup.IsOpen(false); } catch (...) { Trace(L"Physical: close failed"); }
}

enum class Phase { Move, Down, Up, Exit, Cancel, Wheel };

bool DispatchPhysical(Row& row, Phase phase, unsigned id, F::Point point) {
    auto& layer = *row.diagnostics.surface;
    if (layer.id && layer.id != id) return false;
    if (phase == Phase::Up && !layer.id) return false;
    if (phase == Phase::Cancel && !layer.id) return false;
    if (phase == Phase::Cancel || phase == Phase::Exit) {
        layer.down = -1;
        layer.id = 0;
        Hover(row, -1);
        return false;
    }
    const int index = VisibleItem(row, point);
    if (phase == Phase::Down || phase == Phase::Up)
        Trace(L"Physical: menu=%u %ls root=(%.1f,%.1f) item=%d", row.diagnostics.input.session,
              phase == Phase::Down ? L"down" : L"up", point.X, point.Y, index);
    if (phase == Phase::Down) {
        if (index == -2) {
            row.retainUntil = 0;
            row.menu.Hide();
            return false;
        }
        layer.down = index;
        layer.id = id;
        Hover(row, index, true);
        return index >= 0;
    }
    if (phase == Phase::Up) {
        const bool select = index >= 0 && layer.down == index && layer.id == id;
        layer.id = 0;
        layer.down = -1;
        Hover(row, index, true);
        if (select && row.choose) {
            auto choose = row.choose;
            choose(index, true);
        }
    } else Hover(row, index);
    return false;
}

void SurfaceEvent(const F::IInspectable& sender, const X::Input::PointerRoutedEventArgs& args,
                  Phase phase) noexcept {
    try {
        if (stopping) return;
        auto grid = sender.as<C::Grid>();
        auto it = std::ranges::find_if(rows, [&](auto& r) {
            return r.diagnostics.surface && r.diagnostics.surface->grid == grid;
        });
        if (it == rows.end()) return;
        auto& row = *it;
        auto& layer = *row.diagnostics.surface;
        const auto pointer = args.Pointer();
        const auto id = pointer.PointerId();
        args.Handled(true);
        if (phase == Phase::Cancel || phase == Phase::Exit) {
            DispatchPhysical(row, phase, id, {});
            return;
        }
        const auto sample = args.GetCurrentPoint(nullptr);
        auto point = sample.Position();
        if (pointer.PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Mouse) {
            if (phase == Phase::Down && !sample.Properties().IsLeftButtonPressed()) return;
            if (phase == Phase::Up && sample.Properties().IsLeftButtonPressed()) return;
            const HWND host = row.diagnostics.input.host;
            POINT origin{}, cursor{};
            RECT client{};
            const auto root = grid.XamlRoot();
            const auto scale = root.RasterizationScale();
            const auto size = root.Size();
            if (host && scale > 0 && GetPhysicalCursorPos(&cursor) && ClientToScreen(host, &origin) &&
                GetClientRect(host, &client) && std::abs(client.right - size.Width * scale) <= 2 &&
                std::abs(client.bottom - size.Height * scale) <= 2) {
                const F::Point physical{float((cursor.x-origin.x)/scale), float((cursor.y-origin.y)/scale)};
                // Preserve the event-time position if the mouse moved while the event was queued.
                if (phase == Phase::Move || (std::abs(point.X-physical.X)<1 && std::abs(point.Y-physical.Y)<1))
                    point = physical;
            }
        }
        if (phase == Phase::Wheel) {
            if (layer.scroll && Contains(LayoutBounds(layer.presenter), point)) {
                const double y = std::clamp(layer.scroll.VerticalOffset() -
                    sample.Properties().MouseWheelDelta() * 0.8, 0., layer.scroll.ScrollableHeight());
                Hover(row,-1);
                layer.scroll.ChangeView(nullptr, winrt::box_value(y).as<F::IReference<double>>(), nullptr, true);
            }
            return;
        }
        if (DispatchPhysical(row, phase, id, point) && !grid.CapturePointer(pointer))
            Trace(L"Physical: capture unavailable");
    } catch (...) { Trace(L"Physical: event failed hr=0x%08X", unsigned(winrt::to_hresult().value)); }
}

void TryCorrectPlacement(Row& row) {
    if (row.itemClicks.empty()) return;
    const auto anchorRoot = row.button.XamlRoot();
    if (!anchorRoot) return;
    auto visual = row.itemClicks.front().first.as<X::DependencyObject>();
    for (int depth = 0; visual && depth < 16; ++depth) {
        if (visual.try_as<C::MenuFlyoutPresenter>()) break;
        visual = X::Media::VisualTreeHelper::GetParent(visual);
    }
    const auto presenter = visual.try_as<C::MenuFlyoutPresenter>();
    if (!presenter) return;

    for (const auto& popup : X::Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(anchorRoot)) {
        if (!popup.IsOpen() || popup.Child() != presenter) continue;
        const double x = popup.HorizontalOffset(), y = popup.VerticalOffset();
        auto& probe = row.diagnostics;
        const auto d = MeasureDrift(row.button, presenter);
        if (!d) {
            Trace(L"Layout: menu=%u no comparable geometry", probe.input.session);
            return;
        }
        const int visible = ProbeItem(row, presenter, 0, 0);
        const int shifted = ProbeItem(row, presenter, x, y);
        Trace(L"Layout: menu=%u offset=(%.2f,%.2f) drift=(%.2f,%.2f) firstVisible=%d firstShifted=%d",
              probe.input.session, x, y, d->x, d->y, visible, shifted);
        if (!IsDuplicateOffset(x,y,*d) || visible != 0 || shifted != 1 || probe.surface) return;
        if (!popup.IsConstrainedToRootBounds()) return;
        try {
            auto& layer = probe.surface.emplace();
            layer.presenter = presenter;
            auto node = row.itemClicks.front().first.as<X::DependencyObject>();
            for (int i = 0; node && i < 16 && node != presenter; ++i) {
                if ((layer.scroll = node.try_as<C::ScrollViewer>())) break;
                node = X::Media::VisualTreeHelper::GetParent(node);
            }
            layer.grid = C::Grid();
            auto grid = layer.grid;
            grid.Width(anchorRoot.Size().Width);
            grid.Height(anchorRoot.Size().Height);
            grid.Background(X::Media::SolidColorBrush(winrt::Windows::UI::Color{0,0,0,0}));
            grid.AllowFocusOnInteraction(false);
            auto handler = [](Phase phase) {
                return [phase](auto&& sender, auto&& args) { SurfaceEvent(sender,args,phase); };
            };
            layer.moved = grid.PointerMoved(winrt::auto_revoke,handler(Phase::Move));
            layer.pressed = grid.PointerPressed(winrt::auto_revoke,handler(Phase::Down));
            layer.released = grid.PointerReleased(winrt::auto_revoke,handler(Phase::Up));
            layer.exited = grid.PointerExited(winrt::auto_revoke,handler(Phase::Exit));
            layer.canceled = grid.PointerCanceled(winrt::auto_revoke,handler(Phase::Cancel));
            layer.lost = grid.PointerCaptureLost(winrt::auto_revoke,handler(Phase::Cancel));
            layer.wheel = grid.PointerWheelChanged(winrt::auto_revoke,handler(Phase::Wheel));
            layer.popup = C::Primitives::Popup();
            layer.popup.XamlRoot(anchorRoot);
            layer.popup.ShouldConstrainToRootBounds(true);
            layer.popup.IsLightDismissEnabled(false);
            layer.popup.Child(grid);
            layer.popup.IsOpen(true);
            if (!layer.popup.IsOpen() || !popup.IsOpen()) {
                RemoveSurface(row);
                Trace(L"Physical: popup activation failed");
                return;
            }
            Trace(L"Physical: menu=%u input surface opened",probe.input.session);
        } catch (...) {
            RemoveSurface(row);
            throw;
        }
        return;
    }
}

void StopMenuDiagnostics(Row& row) {
    auto& probe = row.diagnostics;
    if (!probe.timer) return;
    if (probe.readbackAt) {
        Trace(L"Input layers: menu=%u delayed output readback canceled (menu closed or removed)",
              probe.input.session);
    }
    probe.timer.Stop();
    probe.timer.Tick(probe.tick);
    StopInputTrace(probe.input);
    row.menu.Closed(probe.closed);
    RemoveSurface(row);
    probe = {};
}

void StartMenuDiagnostics(Row& row) {
    auto& probe = row.diagnostics;
    X::DispatcherTimer timer;
    timer.Interval(std::chrono::milliseconds(250));
    const auto closed = row.menu.Closed([](const F::IInspectable& sender, const F::IInspectable&) {
        const auto menu = sender.try_as<C::MenuFlyout>();
        const auto row = std::ranges::find_if(rows, [&](const auto& entry) { return entry.menu == menu; });
        if (row == rows.end()) return;
        LogMenuCursor(L"closed");
        StopMenuDiagnostics(*row);
    });
    probe.timer = timer;
    probe.closed = closed;
    probe.deadline = GetTickCount64() + 30000;
    probe.capturePixels = Wh_GetIntSetting(L"disableMenuPixelSnapshots") == 0;
    POINT initialCursor{};
    if (probe.capturePixels && GetPhysicalCursorPos(&initialCursor)) probe.lastImageCursor = initialCursor;
    try {
        probe.tick = timer.Tick([](const F::IInspectable& sender, const F::IInspectable&) {
            const auto timer = sender.try_as<X::DispatcherTimer>();
            const auto row = std::ranges::find_if(rows, [&](const auto& entry) {
                return entry.diagnostics.timer == timer;
            });
            if (row == rows.end() || stopping) return;
            auto& probe = row->diagnostics;
            try {
                if (probe.readbackAt && GetTickCount64() >= probe.readbackAt) {
                    probe.readbackAt = 0;
                    try {
                        const auto model = probe.readbackModel.get();
                        const auto selection = model ? ReadSelectedIndex(model) : std::nullopt;
                        Trace(L"Input layers: menu=%u delayed output readback item=%d nativeReadbackValid=%d nativeIndex=%u",
                              probe.input.session, probe.readbackItem, selection.has_value(),
                              selection.value_or(0));
                    } catch (...) {
                        Trace(L"Input layers: menu=%u delayed output readback failed hr=0x%08X",
                              probe.input.session, static_cast<unsigned>(winrt::to_hresult().value));
                    }
                }
                if (GetTickCount64() >= probe.deadline) {
                    timer.Stop();
                    StopInputTrace(probe.input);
                    Trace(L"Menu probe: 30-second cursor sampling finished");
                    return;
                }
                POINT cursor{};
                if (GetPhysicalCursorPos(&cursor)) {
                    const auto now = GetTickCount64();
                    if (!probe.lastCursor || cursor.x != probe.lastCursor->x ||
                        cursor.y != probe.lastCursor->y) {
                        probe.lastCursor = cursor;
                        probe.cursorMovedAt = now;
                        LogMenuCursor(L"sample");
                    }
                    if (probe.capturePixels && probe.images < 2 &&
                        now - probe.cursorMovedAt >= 400 &&
                        (!probe.lastImageCursor || std::abs(cursor.x - probe.lastImageCursor->x) >= 12 ||
                         std::abs(cursor.y - probe.lastImageCursor->y) >= 12)) {
                        probe.lastImageCursor = cursor;
                        try {
                            LogMenuCursor(L"snapshot");
                            SaveMenuPixelSnapshot(cursor, ++probe.images);
                        } catch (...) {
                            Trace(L"Menu probe: snapshot save failed (0x%08X)",
                                   static_cast<unsigned>(winrt::to_hresult().value));
                        }
                    }
                }
                if (!probe.loggedLayout && !row->itemClicks.empty() &&
                    row->itemClicks.front().first.ActualHeight() > 0) {
                    probe.loggedLayout = true;
                    if (probe.capturePixels && probe.lastCursor) {
                        try {
                            SaveMenuPixelSnapshot(*probe.lastCursor, 0);
                        } catch (...) {
                            Trace(L"Menu probe: initial snapshot save failed (0x%08X)",
                                  static_cast<unsigned>(winrt::to_hresult().value));
                        }
                    }
                    try {
                        LogMenuLayout(*row);
                        TryCorrectPlacement(*row);
                    } catch (...) {
                        Trace(L"Menu probe: layout read failed (0x%08X)",
                               static_cast<unsigned>(winrt::to_hresult().value));
                    }
                }
            } catch (...) {
                timer.Stop();
                Trace(L"Menu probe: cursor sampling failed (0x%08X)",
                       static_cast<unsigned>(winrt::to_hresult().value));
            }
        });
        for (size_t i = 0; i < row.itemClicks.size(); ++i) {
            const auto& item = row.itemClicks[i].first;
            probe.enters.push_back(item.PointerEntered(winrt::auto_revoke,
                [i](const F::IInspectable& sender, const X::Input::PointerRoutedEventArgs& args) {
                    try {
                        const auto item = sender.try_as<X::UIElement>();
                        const auto local = args.GetCurrentPoint(item).Position();
                        const auto root = args.GetCurrentPoint(nullptr).Position();
                        Trace(L"Menu probe: pointer entered item index=%zu eventItemDIP=(%.2f,%.2f) eventRootDIP=(%.2f,%.2f)",
                               i, local.X, local.Y, root.X, root.Y);
                        if (const auto element = item.try_as<X::FrameworkElement>()) {
                            LogElementBounds(L"hovered item", static_cast<int>(i), element);
                        }
                        LogMenuCursor(L"pointer entered");
                    } catch (...) {
                        Trace(L"Menu probe: pointer event read failed (0x%08X)",
                               static_cast<unsigned>(winrt::to_hresult().value));
                    }
                }));
        }
        std::vector<X::FrameworkElement> items;
        for (const auto& [item, token] : row.itemClicks) items.push_back(item);
        StartInputTrace(probe.input, row.button, items);
        timer.Start();
    } catch (...) {
        StopMenuDiagnostics(row);
        throw;
    }
}

void ClearMenu(Row& row) {
    row.retainUntil = 0;
    StopMenuDiagnostics(row);
    for (const auto& [item, token] : row.itemClicks) item.Click(token);
    row.choose = {};
    row.itemClicks.clear();
    row.menu.Items().Clear();
}

void ShowMenu(Row& row, const C::Slider& slider, const F::IInspectable& model,
              const Selection& shown) {
    ClearMenu(row);
    row.checkedIndex = shown.index;
    const auto& menu = row.menu;
    row.choose = [weakSlider = winrt::make_weak(slider), weakModel = winrt::make_weak(model),
                                       weakMenu = winrt::make_weak(menu), snapshot = shown](int i, bool physical) {
            if (stopping) {
                Trace(L"Output selection skipped: module is stopping");
                return;
            }
            try {
                const auto menu = weakMenu.get();
                const auto row = std::ranges::find_if(rows, [&](const auto& entry) { return entry.menu == menu; });
                if (row == rows.end()) return;
                const auto session = row->diagnostics.input.session;
                Trace(L"Input layers: menu=%u item invoked physical=%d index=%d messageTime=%ld",
                      session, physical, i, GetMessageTime());
                LogMenuCursor(L"item click");
                row->retainUntil = physical ? 0 : GetTickCount64() + 50;
                const auto currentSlider = weakSlider.get();
                const auto currentModel = currentSlider && currentSlider.IsLoaded() ? Model(currentSlider) : nullptr;
                const auto shownModel = weakModel.get();
                if (currentModel && shownModel && currentModel == shownModel) {
                    try {
                        const bool accepted = Select(currentModel, snapshot, i);
                        if (accepted) {
                            row->checkedIndex = i;
                            if (session) {
                                row->diagnostics.readbackModel = winrt::make_weak(currentModel);
                                row->diagnostics.readbackItem = i;
                                row->diagnostics.readbackAt = GetTickCount64() + 1500;
                            }
                        }
                        const auto reported = ReadSelectedIndex(currentModel);
                        Trace(L"Input layers: menu=%u output request item=%d accepted=%d nativeReadbackValid=%d nativeIndex=%u",
                              session, i, accepted, reported.has_value(), reported.value_or(0));
                    } catch (...) {
                        Trace(L"Input layers: menu=%u output request or readback failed hr=0x%08X",
                              session, static_cast<unsigned>(winrt::to_hresult().value));
                    }
                } else {
                    Trace(L"Input layers: menu=%u output request skipped, original row model unavailable or changed",
                          session);
                }
                for (size_t j = 0; j < row->itemClicks.size(); ++j) {
                    row->itemClicks[j].first.IsChecked(j == static_cast<size_t>(row->checkedIndex));
                }
                Trace(L"Input layers: menu=%u checkmark index=%d", session, row->checkedIndex);
                row->retainUntil = physical ? 0 : GetTickCount64() + 50;
            } catch (...) {
                Trace(L"Native output selection failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
            }
        };
    for (int32_t i = 0; i < static_cast<int32_t>(shown.names.size()); ++i) {
        C::ToggleMenuFlyoutItem item;
        item.Text(shown.names[i]);
        item.IsChecked(i == shown.index);
        const bool enabled = UniqueName(shown, shown.names[i]);
        item.IsEnabled(enabled);
        if (!enabled) {
            Trace(L"Output menu item disabled: duplicate device name at index %d", i);
        }
        const auto token = item.Click([weakMenu = winrt::make_weak(menu), i](auto&&,auto&&) {
            const auto menu = weakMenu.get();
            auto it = std::ranges::find_if(rows, [&](auto& r){return r.menu == menu;});
            if (it == rows.end() || !it->choose || stopping || !menu) return;
            auto choose = it->choose;
            choose(i, false);
        });
        row.itemClicks.emplace_back(item, token);
        menu.Items().Append(item);
    }
    Trace(L"Native output menu opened with %zu options, selected index %d",
           shown.names.size(), shown.index);
    {
        try {
            LogMenuEnvironment();
            const auto outputs = Property(model, L"PossibleOutputs");
            const auto selected = Property(model, L"SelectedOutput");
            Trace(L"Menu probe: modelClass=%ls PossibleOutputs=%d readable=%d SelectedOutput=%d readable=%d writableFlag=%d",
                   winrt::get_class_name(model).c_str(), static_cast<int>(!!outputs),
                   static_cast<int>(outputs && outputs.CanRead()), static_cast<int>(!!selected),
                   static_cast<int>(selected && selected.CanRead()),
                   static_cast<int>(selected && selected.CanWrite()));
        } catch (...) {
            Trace(L"Menu probe: environment read failed (0x%08X)",
                   static_cast<unsigned>(winrt::to_hresult().value));
        }
    }
    row.menu.ShowAt(row.button);
    {
        try {
            if (const auto bounds = row.menu.try_as<C::Primitives::IFlyoutBase6>()) {
                Trace(L"Output menu constrained to XAML root: %d (requested=%d supported=1)",
                       static_cast<int>(bounds.IsConstrainedToRootBounds()),
                       static_cast<int>(bounds.ShouldConstrainToRootBounds()));
            } else {
                Trace(L"Menu probe: IFlyoutBase6 unavailable (supported=0)");
            }
        } catch (...) {
            Trace(L"Menu probe: could not read constraint state (0x%08X)",
                   static_cast<unsigned>(winrt::to_hresult().value));
        }
        try {
            LogMenuCursor(L"opened");
            StartMenuDiagnostics(row);
        } catch (...) {
            Trace(L"Menu probe: could not start diagnostics (0x%08X)",
                   static_cast<unsigned>(winrt::to_hresult().value));
        }
    }
}

void StopRequest(Row& row) {
    row.refresh.Stop();
    row.request = MenuRequest::None;
    row.requestModel = {};
}

void RequestMenu(Row& row, const F::IInspectable& model, MenuRequest request) {
    row.request = request;
    row.requestModel = winrt::make_weak(model);
    row.deadline = GetTickCount64() + 1800;
}

void UpdateMenuRequest(Row& row) {
    const auto slider = row.slider.get();
    const auto model = row.requestModel.get();
    const bool opening = row.request == MenuRequest::Open;
    if (!slider || !model ||
        (opening && row.button.FocusState() == X::FocusState::Unfocused)) {
        StopRequest(row);
        return;
    }
    // A template hook can find the row before XAML finishes loading it.
    if (!slider.IsLoaded()) {
        if (GetTickCount64() >= row.deadline) StopRequest(row);
        return;
    }
    const auto currentModel = Model(slider);
    if (currentModel != model) {
        if (currentModel || GetTickCount64() >= row.deadline) StopRequest(row);
        return;
    }

    const auto generation = endpointGeneration.load();
    auto selection = ReadSelection(model);
    const bool expired = GetTickCount64() >= row.deadline;
    if (generation != endpointGeneration.load() ||
        (!expired && (!selection || selection->names.size() == 1))) {
        if (expired) StopRequest(row);
        return;
    }
    StopRequest(row);
    if (!selection) return;

    if (endpointEnumerator) {
        std::erase_if(outputCache, [&model, generation](const auto& entry) {
            const auto previous = entry.model.get();
            return !previous || previous == model || entry.generation != generation;
        });
        outputCache.push_back({winrt::make_weak(model), generation, *selection});
    }
    if (opening) {
        UpdateMenuIndex(model, *selection, static_cast<uint32_t>(selection->index));
        ShowMenu(row, slider, model, *selection);
    }
}

template <typename Collection, typename Item>
void Remove(const Collection& collection, const Item& item) {
    uint32_t index{};
    if (collection.IndexOf(item, index)) collection.RemoveAt(index);
}

void RemoveRow(Row& row) {
    row.refresh.Tick(row.tick);
    row.button.Click(row.click);
    try {
        row.refresh.Stop();
        ClearMenu(row);
        row.menu.Hide();
    } catch (...) {
        Trace(L"Detached row menu could not be closed (0x%08X)",
               static_cast<unsigned>(winrt::to_hresult().value));
    }
    if (const auto grid = row.grid.get()) {
        Remove(grid.Children(), row.button);
        Remove(grid.ColumnDefinitions(), row.column);
    }
}

void AddRow(const C::Slider& slider) {
    const auto grid = X::Media::VisualTreeHelper::GetParent(slider).try_as<C::Grid>();
    if (!grid || grid.ColumnDefinitions().Size() == 0) return;
    const auto existing = std::ranges::find_if(rows, [&grid](const auto& row) { return row.grid.get() == grid; });
    if (existing != rows.end()) {
        existing->slider = winrt::make_weak(slider);
        return;
    }
    const auto model = Model(slider);
    if (!model) return;
    C::Button button;
    C::ColumnDefinition column;
    C::MenuFlyout menu;
    // Keep the menu in the Quick Settings XAML root for pointer input.
    try {
        if (const auto bounds = menu.try_as<C::Primitives::IFlyoutBase6>()) {
            bounds.ShouldConstrainToRootBounds(true);
        }
    } catch (...) {
        Trace(L"Menu probe: could not request in-root flyout (0x%08X)",
               static_cast<unsigned>(winrt::to_hresult().value));
    }
    X::DispatcherTimer refresh;
    refresh.Interval(std::chrono::milliseconds(150));
    C::FontIcon icon;
    icon.FontFamily(X::Media::FontFamily(L"Segoe Fluent Icons"));
    icon.Glyph(L"\uE70D");
    icon.FontSize(10);
    button.Content(icon);
    button.Padding({3, 0, 3, 0});
    button.MinWidth(24);
    button.MinHeight(24);
    button.Background(X::Media::SolidColorBrush(winrt::Windows::UI::Colors::Transparent()));
    button.BorderThickness({0, 0, 0, 0});
    button.VerticalAlignment(X::VerticalAlignment::Center);
    const wchar_t* title = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE
                               ? L"输出设备" : L"Output device";
    X::Automation::AutomationProperties::SetName(button, title);
    C::ToolTipService::SetToolTip(button, winrt::box_value(title));
    const auto click = button.Click([](auto&& sender, auto&&) {
        if (stopping) return;
        try {
            const auto clicked = sender.template try_as<C::Button>();
            const auto row = std::ranges::find_if(rows, [&clicked](const auto& candidate) {
                return candidate.button == clicked;
            });
            if (row == rows.end()) return;
            const auto slider = row->slider.get();
            const auto model = slider ? Model(slider) : nullptr;
            for (auto& entry : rows) {
                if (entry.request == MenuRequest::Open) StopRequest(entry);
            }
            StopRequest(*row);
            if (!model) return;

            const auto generation = endpointGeneration.load();
            const auto cached = std::ranges::find_if(outputCache, [&model, generation](const auto& entry) {
                return entry.generation == generation && entry.model.get() == model;
            });
            if (cached != outputCache.end()) {
                const auto pending = FindPending(model);
                const bool awaiting = pending != pendingSelections.end() && GetTickCount64() < pending->verifyUntil;
                const auto selected = awaiting ? std::nullopt : ReadSelectedIndex(model);
                if ((awaiting || (selected && *selected < cached->selection.names.size())) &&
                    generation == endpointGeneration.load()) {
                    UpdateMenuIndex(model, cached->selection, selected);
                    Trace(L"Reused cached output list");
                    ShowMenu(*row, slider, model, cached->selection);
                    return;
                }
            }
            RequestMenu(*row, model, MenuRequest::Open);
            row->refresh.Interval(std::chrono::milliseconds(150));
            row->refresh.Start();
        } catch (...) {
            Trace(L"Output menu failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });
    const auto tick = refresh.Tick([](auto&& sender, auto&&) {
        if (stopping) return;
        const auto source = sender.template try_as<X::DispatcherTimer>();
        if (!source) return;
        const auto row = std::ranges::find_if(rows, [&source](const auto& entry) {
            return entry.refresh == source;
        });
        if (row == rows.end() || row->request == MenuRequest::None) return;
        try {
            UpdateMenuRequest(*row);
        } catch (...) {
            StopRequest(*row);
            Trace(L"Output menu refresh failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });
    auto closing = menu.as<C::Primitives::FlyoutBase>().Closing(winrt::auto_revoke,
        [](const C::Primitives::FlyoutBase& sender, const C::Primitives::FlyoutBaseClosingEventArgs& args) {
            if (stopping) return;
            const auto menu = sender.try_as<C::MenuFlyout>();
            const auto row = std::ranges::find_if(rows, [&](const auto& entry) { return entry.menu == menu; });
            if (row == rows.end()) return;
            // The stock item requests dismissal synchronously after raising Click.
            const auto until = std::exchange(row->retainUntil, 0);
            if (until && GetTickCount64() <= until) {
                args.Cancel(true);
                Trace(L"Native menu kept open after item click");
            }
        });

    const auto columns = grid.ColumnDefinitions();
    column.Width({0, X::GridUnitType::Auto});
    C::Grid::SetColumn(button, static_cast<int>(columns.Size()));
    C::Grid::SetRow(button, C::Grid::GetRow(slider));
    rows.push_back({winrt::make_weak(grid), winrt::make_weak(slider), column, button,
                    menu, click, {}, refresh, tick, 0, MenuRequest::None, {}, {}, std::move(closing)});
    try {
        columns.Append(column);
        grid.Children().Append(button);
        if (endpointEnumerator) {
            const auto generation = endpointGeneration.load();
            if (std::ranges::none_of(outputCache, [&model, generation](const auto& entry) {
                    return entry.generation == generation && entry.model.get() == model;
                })) {
                RequestMenu(rows.back(), model, MenuRequest::Warm);
                refresh.Interval(std::chrono::milliseconds(80 + 30 * std::min<size_t>(rows.size(), 10)));
                refresh.Start();
            }
        }
    } catch (...) {
        RemoveRow(rows.back());
        rows.pop_back();
        throw;
    }
    Trace(L"Added native output menu to AppVolumeLevel row");
}

void Scan(const X::FrameworkElement& mixer) {
    // A XAML change made during discovery can synchronously raise focus.
    static thread_local bool scanning = false;
    if (scanning) return;
    scanning = true;
    struct ResetScan {
        bool& active;
        ~ResetScan() { active = false; }
    } reset{scanning};

    std::erase_if(rows, [](auto& row) {
        if (row.grid.get()) return false;
        RemoveRow(row);
        return true;
    });
    std::vector<X::DependencyObject> pending{mixer};
    for (size_t budget = 1024; budget && !pending.empty(); --budget) {
        auto node = std::move(pending.back());
        pending.pop_back();
        if (const auto list = node.try_as<C::ListViewBase>(); list) {
            const auto watchedMixer = std::ranges::find_if(mixers, [&mixer](const auto& entry) {
                return entry.element.get() == mixer;
            });
            if (watchedMixer != mixers.end() &&
                std::ranges::none_of(watchedMixer->containerEvents, [&list](const auto& entry) {
                    return entry.first.get() == list;
                })) {
                const auto weakMixer = winrt::make_weak(mixer);
                const auto token = list.ContainerContentChanging([weakMixer](auto&&, auto&&) {
                    if (stopping) return;
                    try {
                        if (const auto current = weakMixer.get(); current && current.IsLoaded()) Scan(current);
                    } catch (...) {
                        Trace(L"Mixer container scan failed (0x%08X)",
                               static_cast<unsigned>(winrt::to_hresult().value));
                    }
                });
                watchedMixer->containerEvents.emplace_back(winrt::make_weak(list), token);
            }
        }
        if (const auto slider = node.try_as<C::Slider>(); slider && slider.Name() == L"AppVolumeLevel") {
            AddRow(slider);
        }
        for (int i = X::Media::VisualTreeHelper::GetChildrenCount(node);
             i > 0 && pending.size() < budget; --i) {
            pending.push_back(X::Media::VisualTreeHelper::GetChild(node, i - 1));
        }
    }
}

void Discover(void* object) noexcept {
    if (!object || stopping) return;
    try {
        X::FrameworkElement mixer{nullptr};
        if (FAILED(static_cast<IUnknown*>(object)->QueryInterface(
                winrt::guid_of<X::FrameworkElement>(), winrt::put_abi(mixer))) || !mixer) return;
        {
            std::lock_guard lock(dispatcherLock);
            if (stopping) return;
            if (!dispatcher) dispatcher = mixer.Dispatcher();
            if (!dispatcher || !dispatcher.HasThreadAccess()) return;
        }
        StartEndpointWatch();
        std::erase_if(mixers, [](auto& entry) {
            if (entry.element.get()) return false;
            for (const auto& [weakList, token] : entry.containerEvents) {
                if (const auto list = weakList.get()) list.ContainerContentChanging(token);
            }
            return true;
        });
        if (std::ranges::none_of(mixers, [&mixer](const auto& entry) {
                return entry.element.get() == mixer;
            })) {
            mixers.push_back({winrt::make_weak(mixer), {}});
        }
        Scan(mixer);
    } catch (...) {
        Trace(L"Mixer hook failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
    }
}

HRESULT WINAPI OnTemplate(void* object) {
    const auto hr = originalTemplate(object);
    if (SUCCEEDED(hr)) Discover(object);
    return hr;
}

HRESULT WINAPI OnFocus(void* object, void* args) {
    const auto hr = originalFocus(object, args);
    if (SUCCEEDED(hr)) Discover(object);
    return hr;
}

void WINAPI OnLoaded(void* object, void* sender, void* args) {
    // The matched MS x64 symbol takes two nontrivial C++/WinRT values by
    // value. The calls pass pointers to their temporaries. Retain the sender
    // before the original can destroy the temporary.
    winrt::com_ptr<IUnknown> retained;
    if (!stopping && sender) retained.copy_from(*static_cast<IUnknown**>(sender));
    originalLoaded(object, sender, args);
    if (retained) Discover(retained.get());
}

void Teardown() {
    if (endpointEnumerator) {
        const auto result = endpointEnumerator->UnregisterEndpointNotificationCallback(endpointNotifications.get());
        if (FAILED(result)) {
            Trace(L"Could not unregister endpoint notifications (0x%08X)", static_cast<unsigned>(result));
        }
        endpointEnumerator = nullptr;
        endpointNotifications = nullptr;
    }
    std::vector<CachedOutputs>().swap(outputCache);
    for (auto& mixer : mixers) {
        for (const auto& [weakList, token] : mixer.containerEvents) {
            if (const auto list = weakList.get()) list.ContainerContentChanging(token);
        }
        std::vector<std::pair<winrt::weak_ref<C::ListViewBase>, winrt::event_token>>().swap(
            mixer.containerEvents);
    }
    std::vector<Mixer>().swap(mixers);
    for (auto& row : rows) {
        try {
            RemoveRow(row);
        } catch (...) {
            Trace(L"Could not detach a mixer row (0x%08X)",
                   static_cast<unsigned>(winrt::to_hresult().value));
        }
    }
    rows.clear();
    std::vector<Pending>().swap(pendingSelections);
    std::lock_guard lock(dispatcherLock);
    dispatcher = nullptr;
}

bool HookControlCenter(HMODULE module) {
    const WindhawkUtils::SYMBOL_HOOK controlCenterDllHooks[]{
        {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::VolumeMixerList,struct winrt::Windows::UI::Xaml::IFrameworkElementOverrides>::OnApplyTemplate(void))"},
         &originalTemplate, OnTemplate, true},
        {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::VolumeMixerList,struct winrt::Windows::UI::Xaml::Controls::IControlOverrides>::OnGotFocus(void *))"},
         &originalFocus, OnFocus, true},
        {{LR"(public: void __cdecl winrt::ControlCenter::implementation::VolumeMixerList::OnVolumeMixerListLoaded(struct winrt::Windows::Foundation::IInspectable,struct winrt::Windows::UI::Xaml::RoutedEventArgs))"},
         &originalLoaded, OnLoaded},
    };
    const bool resolved = WindhawkUtils::HookSymbols(module, controlCenterDllHooks,
                                                    ARRAYSIZE(controlCenterDllHooks));
    Trace(L"ControlCenter mixer hooks resolved: %d", resolved);
    return resolved;
}

void TryLateHook() noexcept {
    if (!watchReady || stopping || hookAttempted) return;
    const auto module = GetModuleHandleW(L"ControlCenter.dll");
    if (!module || hookAttempted.exchange(true)) return;
    try {
        std::lock_guard lock(hookInstallLock);
        if (stopping) return;
        if (HookControlCenter(module) && !Wh_ApplyHookOperations()) {
            Trace(L"Could not apply late ControlCenter hooks");
        }
    } catch (...) {
        Trace(L"Late ControlCenter initialization failed (0x%08X)",
               static_cast<unsigned>(winrt::to_hresult().value));
    }
}

HMODULE WINAPI OnLoadLibraryExW(LPCWSTR fileName, HANDLE file, DWORD flags) {
    const auto result = originalLoadLibraryExW(fileName, file, flags);
    if (result) {
        const auto error = GetLastError();
        TryLateHook();
        SetLastError(error);
    }
    return result;
}

}  // namespace

BOOL Wh_ModInit() {
    Trace(L"Native Audio Router %ls physical pointer test started", WH_MOD_VERSION);
    Trace(L"Automatic pixel snapshots enabled=%d", Wh_GetIntSetting(L"disableMenuPixelSnapshots") == 0);
    if (const auto module = GetModuleHandleW(L"ControlCenter.dll")) {
        hookAttempted = true;
        return HookControlCenter(module);
    }
    const auto kernelBase = GetModuleHandleW(L"kernelbase.dll");
    if (!kernelBase) return FALSE;
    const auto load = reinterpret_cast<decltype(originalLoadLibraryExW)>(
        GetProcAddress(kernelBase, "LoadLibraryExW"));
    return load && WindhawkUtils::SetFunctionHook(load, OnLoadLibraryExW, &originalLoadLibraryExW);
}

void Wh_ModAfterInit() {
    watchReady = true;
    TryLateHook();
}

void Wh_ModBeforeUninit() {
    stopping = true;
    {
        std::lock_guard lock(hookInstallLock);
    }
    Core::CoreDispatcher ui{nullptr};
    {
        std::lock_guard lock(dispatcherLock);
        ui = dispatcher;
    }
    if (!ui) return;
    try {
        if (ui.HasThreadAccess()) {
            Teardown();
        } else {
            ui.RunAsync(Core::CoreDispatcherPriority::High, [] { Teardown(); }).get();
        }
    } catch (...) {
        Trace(L"Mixer teardown failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
    }
}
