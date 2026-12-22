// ==WindhawkMod==
// @id native-audio-router
// @name Native Audio Router (stock XAML menu control)
// @description Issue #1 control using a stock Windows XAML MenuFlyout
// @description:zh-CN 在任务栏原生音量合成器中选择逐应用输出设备
// @version 0.0.19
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
# Issue #1 stock XAML menu control (0.0.19)

Replace the previous test mod's source, compile, and open the Quick Settings
volume mixer. Use any row's arrow to open a stock Windows XAML MenuFlyout.
Hover and click on the five fixed test items. These items only log clicks.
This build does not enumerate audio endpoints or change any audio settings.

Try first with your usual setup and then with the tall Quick Settings mod
disabled. Keep other settings the same and record which run each log covers.
If both runs append to the same log, note the order in which they were run.

The trace and small cursor-centered snapshots are saved automatically in
`menu-diagnostics-0.0.19` in the mod storage directory. The fallback is
`%TEMP%\native-audio-router-menu-diagnostics-0.0.19`. The same menu session
number correlates Win32 mouse messages, XAML pointer events, and item clicks.
Review images before
sharing since they can show nearby desktop content. Files stay on this PC.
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
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Data.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Input.h>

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
#include <memory>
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
namespace System = winrt::Windows::System;
namespace Animation = X::Media::Animation;
namespace UI = winrt::Windows::UI;

constexpr bool kStockProbe = true;
constexpr wchar_t kDiagnosticsFolder[] = L"menu-diagnostics-0.0.19";

const std::filesystem::path& DiagnosticDirectory() {
    [[clang::no_destroy]] static const auto directory = [] {
        wchar_t storage[1024]{};
        const size_t length = Wh_GetModStoragePath(storage, ARRAYSIZE(storage));
        if (length && length < ARRAYSIZE(storage)) {
            auto path = std::filesystem::path(storage) / kDiagnosticsFolder;
            std::error_code error;
            std::filesystem::create_directories(path, error);
            if (!error) return path;
        }
        const DWORD tempLength = GetTempPathW(ARRAYSIZE(storage), storage);
        if (!tempLength || tempLength >= ARRAYSIZE(storage)) return std::filesystem::path{};
        auto path = std::filesystem::path(storage) / (std::wstring(L"native-audio-router-") + kDiagnosticsFolder);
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
    std::vector<X::FrameworkElement> items;
    std::vector<X::UIElement::PointerEntered_revoker> enters;
    std::optional<POINT> lastCursor;
    std::optional<POINT> lastImageCursor;
    ULONGLONG cursorMovedAt{};
    ULONGLONG deadline{};
    bool loggedLayout{};
    bool capturePixels{};
    unsigned images{};
};

struct InlinePicker {
    winrt::weak_ref<C::Grid> host;
    C::Canvas surface{nullptr};
    C::Border frame{nullptr};
    std::vector<C::Button> options;
    std::vector<C::FontIcon> checks;
    std::vector<C::Button::Click_revoker> clicks;
    X::UIElement::PointerPressed_revoker dismiss;
    X::UIElement::PreviewKeyDown_revoker keyDown;
    X::FrameworkElement::Unloaded_revoker unloaded;
    X::FrameworkElement::LayoutUpdated_revoker layout;
    Animation::Storyboard animation{nullptr};
    Animation::Timeline::Completed_revoker animationEnd;
    F::Rect anchor{};
    F::Size hostSize{};
    int32_t selected{-1};
    bool expandsUp{};
    bool closing{};
};

struct Row {
    winrt::weak_ref<C::Grid> grid;
    winrt::weak_ref<C::Slider> slider;
    C::ColumnDefinition column{nullptr};
    C::Button button{nullptr};
    C::MenuFlyout menu{nullptr};
    winrt::event_token click{};
    C::Primitives::FlyoutBase::Opened_revoker stockOpened;
    C::Primitives::FlyoutBase::Closed_revoker stockClosed;
    std::vector<C::ToggleMenuFlyoutItem::Click_revoker> stockClicks;
    std::unique_ptr<InlinePicker> picker;
    X::DispatcherTimer refresh{nullptr};
    winrt::event_token tick{};
    ULONGLONG deadline{};
    MenuRequest request{MenuRequest::None};
    winrt::weak_ref<F::IInspectable> requestModel;
    MenuDiagnostics diagnostics;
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
    if (row.picker) LogElementBounds(L"inline frame", -1, row.picker->frame);
    for (size_t i = 0; i < std::min<size_t>(row.diagnostics.items.size(), 32); ++i) {
        const auto& item = row.diagnostics.items[i];
        const auto parent = X::Media::VisualTreeHelper::GetParent(item);
        if (i == 0 && parent) {
            auto node = parent;
            for (unsigned depth = 0; node && depth < 10; ++depth) {
                Trace(L"Menu probe: first item ancestor depth=%u class=%ls",
                       depth + 1, winrt::get_class_name(node).c_str());
                node = X::Media::VisualTreeHelper::GetParent(node);
            }
        }
        Trace(L"Menu probe: item index=%zu sameRootAsAnchor=%d",
               i, static_cast<int>(item.XamlRoot() == root));
        LogElementBounds(L"item", static_cast<int>(i), item);
    }
}

void StopMenuDiagnostics(Row& row) {
    auto& probe = row.diagnostics;
    if (!probe.timer) return;
    probe.timer.Stop();
    probe.timer.Tick(probe.tick);
    StopInputTrace(probe.input);
    probe = {};
}

void StartMenuDiagnostics(Row& row, std::vector<X::FrameworkElement> items) {
    auto& probe = row.diagnostics;
    X::DispatcherTimer timer;
    timer.Interval(std::chrono::milliseconds(250));
    probe.items = std::move(items);
    probe.timer = timer;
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
                if (!probe.loggedLayout && !probe.items.empty() &&
                    probe.items.front().ActualHeight() > 0) {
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
        for (size_t i = 0; i < probe.items.size(); ++i) {
            const auto& item = probe.items[i];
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
        if constexpr (kStockProbe) StartInputTrace(probe.input, row.button, probe.items);
        timer.Start();
    } catch (...) {
        StopMenuDiagnostics(row);
        throw;
    }
}

auto FindRow(const C::Button& button) {
    return std::ranges::find_if(rows, [&](const auto& row) { return row.button == button; });
}

void InstallStockProbe(Row& row) {
    C::MenuFlyout menu;
    const auto button = winrt::make_weak(row.button);
    if (const auto bounds = menu.try_as<C::Primitives::IFlyoutBase6>()) {
        bounds.ShouldConstrainToRootBounds(true);
    }
    for (int i = 0; i < 5; ++i) {
        C::ToggleMenuFlyoutItem option;
        option.Text(winrt::hstring(L"Test item " + std::to_wstring(i + 1)));
        option.IsChecked(i == 0);
        row.stockClicks.push_back(option.Click(winrt::auto_revoke, [button, i](auto&&, auto&&) {
            try {
                const auto row = FindRow(button.get());
                if (row == rows.end()) return;
                Trace(L"Input layers: menu=%u stock item invoked index=%d messageTime=%ld",
                      row->diagnostics.input.session, i, GetMessageTime());
                LogMenuCursor(L"stock item click");
            } catch (...) {
                Trace(L"Stock probe click logging failed hr=0x%08X",
                      static_cast<unsigned>(winrt::to_hresult().value));
            }
        }));
        menu.Items().Append(option);
    }
    const auto flyout = menu.as<C::Primitives::FlyoutBase>();
    row.stockOpened = flyout.Opened(winrt::auto_revoke, [button](const auto& sender, auto&&) {
        if (stopping) return;
        try {
            const auto row = FindRow(button.get());
            if (row == rows.end()) return;
            StopMenuDiagnostics(*row);
            const auto menu = sender.template as<C::MenuFlyout>();
            std::vector<X::FrameworkElement> items;
            for (const auto& item : menu.Items()) items.push_back(item.template as<X::FrameworkElement>());
            if (const auto bounds = menu.template try_as<C::Primitives::IFlyoutBase6>()) {
                Trace(L"Stock MenuFlyout opened: requestedConstraint=%d actualConstraint=%d",
                       bounds.ShouldConstrainToRootBounds(), bounds.IsConstrainedToRootBounds());
            }
            LogMenuEnvironment();
            LogMenuCursor(L"stock opened");
            StartMenuDiagnostics(*row, std::move(items));
        } catch (...) {
            Trace(L"Stock probe open failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });
    row.stockClosed = flyout.Closed(winrt::auto_revoke, [button](auto&&, auto&&) {
        try {
            if (const auto row = FindRow(button.get()); row != rows.end()) {
                LogMenuCursor(L"stock closed");
                StopMenuDiagnostics(*row);
            }
        } catch (...) {
            Trace(L"Stock probe close failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });
    row.menu = menu;
    row.button.Flyout(menu);
}

void ClosePicker(Row& row, bool focusAnchor) {
    if (!row.picker) return;
    auto picker = std::move(row.picker);
    picker->animationEnd.revoke();
    if (picker->animation) picker->animation.Stop();
    picker->layout.revoke();
    picker->unloaded.revoke();
    picker->keyDown.revoke();
    picker->dismiss.revoke();
    picker->clicks.clear();
    StopMenuDiagnostics(row);
    if (const auto host = picker->host.get()) {
        uint32_t index{};
        if (host.Children().IndexOf(picker->surface, index)) host.Children().RemoveAt(index);
    }
    Trace(L"Inline device picker closed");
    if (focusAnchor && row.button.IsLoaded()) row.button.Focus(X::FocusState::Programmatic);
}

F::Rect BoundsIn(const X::FrameworkElement& element, const X::UIElement& host) {
    const auto size = element.ActualSize();
    return element.TransformToVisual(host).TransformBounds({0, 0, size.x, size.y});
}

bool AnchorMoved(const Row& row) {
    const auto& picker = *row.picker;
    const auto host = picker.host.get();
    if (!host || !row.button.IsLoaded() || !row.button.XamlRoot() ||
        !row.button.XamlRoot().IsHostVisible() || host.XamlRoot() != row.button.XamlRoot()) return true;
    const auto bounds = BoundsIn(row.button, host);
    constexpr float tolerance = 0.5f;
    return std::abs(bounds.X - picker.anchor.X) > tolerance ||
           std::abs(bounds.Y - picker.anchor.Y) > tolerance ||
           std::abs(host.ActualWidth() - picker.hostSize.Width) > tolerance ||
           std::abs(host.ActualHeight() - picker.hostSize.Height) > tolerance;
}

C::Grid FindPickerHost(const C::Button& anchor) {
    C::Grid host{nullptr};
    const auto root = anchor.XamlRoot();
    if (!root || !root.IsHostVisible()) return nullptr;
    for (auto node = X::Media::VisualTreeHelper::GetParent(anchor); node;
         node = X::Media::VisualTreeHelper::GetParent(node)) {
        const auto candidate = node.try_as<C::Grid>();
        if (!candidate || candidate.XamlRoot() != root || candidate.ActualWidth() < 144 ||
            candidate.ActualHeight() < 100) continue;
        const auto bounds = BoundsIn(anchor, candidate);
        if (bounds.X >= -1 && bounds.Y >= -1 && bounds.X < candidate.ActualWidth() &&
            bounds.Y < candidate.ActualHeight()) host = candidate;
    }
    return host;
}

bool PickerUsesDarkTheme(const C::Button& anchor) {
    if (const auto foreground = anchor.Foreground().try_as<X::Media::SolidColorBrush>()) {
        const auto c = foreground.Color();
        return 299 * c.R + 587 * c.G + 114 * c.B >= 128'000;
    }
    return anchor.ActualTheme() == X::ElementTheme::Dark;
}

void SetPickerSelection(InlinePicker& picker, int32_t index) {
    if (picker.selected == index) return;
    if (picker.selected >= 0) {
        picker.checks[picker.selected].Opacity(0);
        X::Automation::AutomationProperties::SetItemStatus(picker.options[picker.selected], L"");
    }
    picker.selected = index;
    picker.checks[index].Opacity(1);
    X::Automation::AutomationProperties::SetItemStatus(picker.options[index],
        PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE ? L"\u5df2\u9009\u62e9" : L"Selected");
    Trace(L"Inline device picker checkmark updated: index=%d", index);
}

void AnimatePicker(Row& row, bool opening) {
    auto& picker = *row.picker;
    if (picker.closing) return;
    if (!UI::ViewManagement::UISettings().AnimationsEnabled()) {
        if (!opening) ClosePicker(row, true);
        return;
    }
    picker.animationEnd.revoke();
    const auto frame = picker.frame;
    const double currentOpacity = frame.Opacity();
    if (picker.animation) picker.animation.Stop();
    picker.closing = !opening;
    if (!opening) frame.IsHitTestVisible(false);
    const X::Duration duration{std::chrono::milliseconds(opening ? 120 : 90), X::DurationType::TimeSpan};
    Animation::Storyboard storyboard;
    Animation::DoubleAnimation fade;
    fade.Duration(duration);
    fade.From(opening ? 0.0 : currentOpacity);
    fade.To(opening ? 1.0 : 0.0);
    Animation::Storyboard::SetTarget(fade, frame);
    Animation::Storyboard::SetTargetProperty(fade, L"Opacity");
    storyboard.Children().Append(fade);
    if (opening) {
        X::Media::TranslateTransform translate;
        frame.RenderTransform(translate);
        Animation::DoubleAnimation slide;
        slide.Duration(duration);
        slide.From(picker.expandsUp ? 4.0 : -4.0);
        slide.To(0.0);
        slide.EnableDependentAnimation(true);
        Animation::CubicEase ease;
        ease.EasingMode(Animation::EasingMode::EaseOut);
        slide.EasingFunction(ease);
        Animation::Storyboard::SetTarget(slide, translate);
        Animation::Storyboard::SetTargetProperty(slide, L"Y");
        storyboard.Children().Append(slide);
    } else {
        picker.animationEnd = storyboard.Completed(winrt::auto_revoke,
            [anchor = winrt::make_weak(row.button)](auto&&, auto&&) {
                try {
                    const auto row = FindRow(anchor.get());
                    if (row != rows.end() && row->picker && row->picker->closing) ClosePicker(*row, true);
                } catch (...) {
                    Trace(L"Inline picker close failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
                }
            });
    }
    picker.animation = storyboard;
    storyboard.Begin();
    Trace(L"Inline picker animation started: opening=%d", opening);
}

void DismissPicker(Row& row) {
    try {
        AnimatePicker(row, false);
    } catch (...) {
        ClosePicker(row, true);
    }
}

void HandlePickerKey(Row& row, const X::Input::KeyRoutedEventArgs& args) {
    using Key = System::VirtualKey;
    const auto key = args.Key();
    if (key == Key::Escape) {
        args.Handled(true);
        DismissPicker(row);
        return;
    }
    if (key != Key::Up && key != Key::Down && key != Key::Home && key != Key::End) return;
    const auto& options = row.picker->options;
    if (options.empty()) return;
    auto focused = std::ranges::find_if(options, [](const auto& option) {
        return option.FocusState() != X::FocusState::Unfocused;
    });
    const bool reverse = key == Key::Up || key == Key::End;
    const auto count = static_cast<int>(options.size());
    int index = key == Key::Home ? -1 : key == Key::End ? count
                               : focused == options.end() ? (reverse ? count : -1)
                                                         : static_cast<int>(focused - options.begin());
    args.Handled(true);
    for (int remaining = count; remaining > 0; --remaining) {
        index = (index + (reverse ? count - 1 : 1)) % count;
        const auto option = options[index];
        if (option.IsEnabled() && option.Focus(X::FocusState::Keyboard)) {
            option.StartBringIntoView();
            return;
        }
    }
}

void ShowMenu(Row& row, const C::Slider& slider, const F::IInspectable& model,
              const Selection& shown) {
    const auto host = FindPickerHost(row.button);
    if (!host || shown.names.empty()) {
        Trace(L"Inline picker unavailable: host=%d options=%zu", static_cast<bool>(host), shown.names.size());
        return;
    }
    for (auto& entry : rows) ClosePicker(entry, false);

    auto picker = std::make_unique<InlinePicker>();
    picker->host = winrt::make_weak(host);
    picker->surface = C::Canvas();
    picker->frame = C::Border();
    picker->anchor = BoundsIn(row.button, host);
    picker->hostSize = {static_cast<float>(host.ActualWidth()), static_cast<float>(host.ActualHeight())};
    const auto [width, height] = picker->hostSize;
    const auto& anchor = picker->anchor;
    constexpr float padding = 4;
    constexpr float gap = 3;
    constexpr float itemHeight = 32;
    const float above = anchor.Y - padding - gap;
    const float below = height - anchor.Y - anchor.Height - padding - gap;
    const auto desiredHeight = std::min(266.0f, static_cast<float>(shown.names.size()) * itemHeight + 10);
    const bool placeAbove = above >= desiredHeight || above > below;
    picker->expandsUp = placeAbove;
    const float menuHeight = std::min(desiredHeight, placeAbove ? above : below);
    if (menuHeight < itemHeight + 10) {
        Trace(L"Inline picker unavailable: insufficient space, above=%.1f below=%.1f", above, below);
        return;
    }
    const float menuWidth = std::min(350.0f, width - padding * 2);
    const float left = std::clamp(anchor.X + anchor.Width - menuWidth, padding, width - padding - menuWidth);
    const float top = placeAbove ? anchor.Y - gap - menuHeight : anchor.Y + anchor.Height + gap;

    auto surface = picker->surface;
    const auto frame = picker->frame;
    surface.Background(X::Media::SolidColorBrush(winrt::Windows::UI::Colors::Transparent()));
    surface.TabFocusNavigation(X::Input::KeyboardNavigationMode::Cycle);
    C::Grid::SetRowSpan(surface, std::max(1u, host.RowDefinitions().Size()));
    C::Grid::SetColumnSpan(surface, std::max(1u, host.ColumnDefinitions().Size()));
    constexpr int maxXamlZIndex = 1'000'000;
    C::Canvas::SetZIndex(surface, maxXamlZIndex);
    C::Canvas::SetLeft(frame, left);
    C::Canvas::SetTop(frame, top);
    frame.Width(menuWidth);
    frame.Height(menuHeight);
    frame.Padding({4, 4, 4, 4});
    frame.BorderThickness({1, 1, 1, 1});
    frame.CornerRadius({8, 8, 8, 8});
    const bool dark = PickerUsesDarkTheme(row.button);
    frame.RequestedTheme(dark ? X::ElementTheme::Dark : X::ElementTheme::Light);
    UI::Color background = dark ? UI::Color{255, 44, 44, 44} : UI::Color{255, 249, 249, 249};
    UI::Color border = dark ? UI::Color{255, 72, 72, 72} : UI::Color{255, 215, 215, 215};
    UI::Color foreground = dark ? UI::Color{255, 255, 255, 255} : UI::Color{255, 27, 27, 27};
    if (UI::ViewManagement::AccessibilitySettings().HighContrast()) {
        const UI::ViewManagement::UISettings settings;
        background = settings.GetColorValue(UI::ViewManagement::UIColorType::Background);
        border = foreground = settings.GetColorValue(UI::ViewManagement::UIColorType::Foreground);
    }
    frame.Background(X::Media::SolidColorBrush(background));
    frame.BorderBrush(X::Media::SolidColorBrush(border));
    const X::Media::SolidColorBrush textBrush(foreground);

    C::ScrollViewer scroll;
    scroll.HorizontalScrollMode(C::ScrollMode::Disabled);
    scroll.HorizontalScrollBarVisibility(C::ScrollBarVisibility::Disabled);
    scroll.VerticalScrollBarVisibility(C::ScrollBarVisibility::Auto);
    C::StackPanel list;
    frame.Child(scroll);
    scroll.Content(list);
    surface.Children().Append(frame);
    const auto anchorRef = winrt::make_weak(row.button);
    const auto weakSlider = winrt::make_weak(slider);
    const auto weakModel = winrt::make_weak(model);
    const auto snapshot = std::make_shared<const Selection>(shown);
    std::vector<X::FrameworkElement> diagnosticItems;
    for (size_t i = 0; i < shown.names.size(); ++i) {
        C::Button option;
        C::TextBlock label;
        label.Text(shown.names[i]);
        label.TextTrimming(X::TextTrimming::CharacterEllipsis);
        label.VerticalAlignment(X::VerticalAlignment::Center);
        C::Grid contents;
        C::ColumnDefinition checkColumn;
        checkColumn.Width({22, X::GridUnitType::Pixel});
        contents.ColumnDefinitions().Append(checkColumn);
        C::ColumnDefinition labelColumn;
        labelColumn.Width({1, X::GridUnitType::Star});
        contents.ColumnDefinitions().Append(labelColumn);
        C::FontIcon check;
        check.FontFamily(X::Media::FontFamily(L"Segoe Fluent Icons"));
        check.Glyph(L"\uE73E");
        check.FontSize(11);
        check.Opacity(0);
        contents.Children().Append(check);
        C::Grid::SetColumn(label, 1);
        contents.Children().Append(label);
        option.Content(contents);
        option.Height(itemHeight);
        option.MinHeight(itemHeight);
        option.Padding({4, 0, 4, 0});
        option.BorderThickness({0, 0, 0, 0});
        option.HorizontalAlignment(X::HorizontalAlignment::Stretch);
        option.HorizontalContentAlignment(X::HorizontalAlignment::Stretch);
        option.Background(X::Media::SolidColorBrush(winrt::Windows::UI::Colors::Transparent()));
        option.Foreground(textBrush);
        option.IsEnabled(UniqueName(shown, shown.names[i]));
        X::Automation::AutomationProperties::SetName(option, shown.names[i]);
        picker->clicks.push_back(option.Click(winrt::auto_revoke,
            [anchorRef, weakSlider, weakModel, snapshot, i](auto&&, auto&&) {
                if (stopping) return;
                try {
                    const auto row = FindRow(anchorRef.get());
                    if (row == rows.end() || !row->picker || row->picker->closing) return;
                    Trace(L"Inline device option clicked: index=%zu", i);
                    LogMenuCursor(L"inline item click");
                    const auto slider = weakSlider.get();
                    const auto model = weakModel.get();
                    if (slider && model && slider.IsLoaded() && Model(slider) == model) {
                        const auto index = static_cast<int32_t>(i);
                        if (Select(model, *snapshot, index) && row->picker) SetPickerSelection(*row->picker, index);
                    } else {
                        Trace(L"Output selection skipped: original row model unavailable or changed");
                    }
                } catch (...) {
                    Trace(L"Inline device selection failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
                }
            }));
        list.Children().Append(option);
        picker->options.push_back(option);
        picker->checks.push_back(check);
        diagnosticItems.push_back(option);
    }
    SetPickerSelection(*picker, shown.index);
    picker->dismiss = surface.PointerPressed(winrt::auto_revoke,
        [anchorRef](auto&&, const X::Input::PointerRoutedEventArgs& args) {
            try {
                const auto row = FindRow(anchorRef.get());
                if (row == rows.end() || !row->picker) return;
                const auto frame = row->picker->frame;
                const auto p = args.GetCurrentPoint(frame).Position();
                if (p.X >= 0 && p.Y >= 0 && p.X < frame.ActualWidth() && p.Y < frame.ActualHeight()) return;
                args.Handled(true);
                DismissPicker(*row);
            } catch (...) {
                Trace(L"Inline picker dismiss failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
            }
        });
    picker->keyDown = surface.PreviewKeyDown(winrt::auto_revoke,
        [anchorRef](auto&&, const X::Input::KeyRoutedEventArgs& args) {
            try {
                const auto row = FindRow(anchorRef.get());
                if (row != rows.end() && row->picker) HandlePickerKey(*row, args);
            } catch (...) {
                Trace(L"Inline picker navigation failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
            }
        });
    picker->unloaded = row.button.Unloaded(winrt::auto_revoke, [anchorRef](auto&&, auto&&) {
        try {
            if (const auto row = FindRow(anchorRef.get()); row != rows.end()) ClosePicker(*row, false);
        } catch (...) {
            Trace(L"Inline picker anchor unload failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });
    picker->layout = row.button.LayoutUpdated(winrt::auto_revoke, [anchorRef](auto&&, auto&&) {
        try {
            const auto row = FindRow(anchorRef.get());
            if (row != rows.end() && row->picker && AnchorMoved(*row)) ClosePicker(*row, false);
        } catch (...) {
            Trace(L"Inline picker layout check failed (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
    });

    row.picker = std::move(picker);
    try {
        host.Children().Append(surface);
        if (!row.picker) return;
        Trace(L"Inline device picker opened: options=%zu selected=%d dark=%d host=%.1fx%.1f bounds=(%.1f,%.1f %.1fx%.1f)",
               shown.names.size(), shown.index, dark, width, height, left, top, menuWidth, menuHeight);
        try {
            AnimatePicker(row, true);
        } catch (...) {
            Trace(L"Inline picker animation unavailable (0x%08X)", static_cast<unsigned>(winrt::to_hresult().value));
        }
        LogMenuEnvironment();
        LogMenuCursor(L"inline opened");
        StartMenuDiagnostics(row, std::move(diagnosticItems));
        const auto& options = row.picker->options;
        const auto selected = options.at(static_cast<size_t>(shown.index));
        if (selected.IsEnabled()) {
            if (selected.Focus(X::FocusState::Programmatic)) selected.StartBringIntoView();
        } else {
            const auto first = std::ranges::find_if(options, [](const auto& option) { return option.IsEnabled(); });
            if (first != options.end()) first->Focus(X::FocusState::Programmatic);
        }
    } catch (...) {
        ClosePicker(row, false);
        throw;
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
    try {
        if (row.refresh) {
            row.refresh.Tick(row.tick);
            row.refresh.Stop();
            row.button.Click(row.click);
        }
        ClosePicker(row, false);
        StopMenuDiagnostics(row);
        row.stockOpened.revoke();
        row.stockClosed.revoke();
        row.stockClicks.clear();
        if (row.menu) {
            row.menu.Hide();
            row.button.Flyout(nullptr);
        }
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
    const auto model = kStockProbe ? nullptr : Model(slider);
    if (!kStockProbe && !model) return;
    C::Button button;
    C::ColumnDefinition column;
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
    const wchar_t* title = kStockProbe ? L"XAML menu test" : PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE
                               ? L"输出设备" : L"Output device";
    X::Automation::AutomationProperties::SetName(button, title);
    C::ToolTipService::SetToolTip(button, winrt::box_value(title));
    const auto columns = grid.ColumnDefinitions();
    column.Width({0, X::GridUnitType::Auto});
    C::Grid::SetColumn(button, static_cast<int>(columns.Size()));
    C::Grid::SetRow(button, C::Grid::GetRow(slider));
    auto& added = rows.emplace_back();
    added.grid = winrt::make_weak(grid);
    added.slider = winrt::make_weak(slider);
    added.column = column;
    added.button = button;
    const auto setup = [&] {
      if constexpr (kStockProbe) {
        InstallStockProbe(added);
      } else {
        X::DispatcherTimer refresh;
        refresh.Interval(std::chrono::milliseconds(150));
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
        added.refresh = refresh;
        added.click = click;
        added.tick = refresh.Tick([](auto&& sender, auto&&) {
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

      }
    };
    try {
        setup();
        columns.Append(column);
        grid.Children().Append(button);
        if (!kStockProbe && endpointEnumerator) {
            const auto generation = endpointGeneration.load();
            if (std::ranges::none_of(outputCache, [&model, generation](const auto& entry) {
                    return entry.generation == generation && entry.model.get() == model;
                })) {
                RequestMenu(added, model, MenuRequest::Warm);
                added.refresh.Interval(std::chrono::milliseconds(80 + 30 * std::min<size_t>(rows.size(), 10)));
                added.refresh.Start();
            }
        }
    } catch (...) {
        RemoveRow(rows.back());
        rows.pop_back();
        throw;
    }
    Trace(L"Added %ls to AppVolumeLevel row", kStockProbe ? L"stock XAML menu probe" : L"inline device picker");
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
        if constexpr (!kStockProbe) StartEndpointWatch();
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
    Trace(L"Native Audio Router %ls %ls automatic diagnostics started", WH_MOD_VERSION,
          kStockProbe ? L"stock XAML control" : L"inline device picker");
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
