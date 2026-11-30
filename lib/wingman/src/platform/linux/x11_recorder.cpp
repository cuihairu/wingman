#include "wingman/recorder.hpp"

#if defined(__linux__) && !defined(__APPLE__)

#include <chrono>
#include <thread>
#include <atomic>
#include <sys/time.h>

// X11 Record Extension
#include "x11_display.hpp"  // openX11Display: retries transient accept rejections
#include <X11/Xlib.h>
#include <X11/Xproto.h>
#include <X11/Xutil.h>
#include <X11/extensions/record.h>

namespace wingman {

// X11 Record capture state: control/data dual Display connections + record context + reply processing thread
struct MacroRecorder::Impl {
    Display* controlDisplay{nullptr};
    unsigned long recordContext{0};
    std::thread processThread;
};

namespace {

void sleepMs(unsigned long milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

static MacroRecorder* g_instance = nullptr;
static Display* g_display = nullptr;

// X error probe for RECORD requests: Xlib's default error handler calls exit()
// and kills the whole process. X errors from CreateContext/EnableContext (such
// as XRecordBadContext when the context resource is not ready yet) must be
// turned into a graceful "recording unavailable" degradation.
// Note: requests on the control/data dual connections have no global ordering;
// after CreateContext the control connection must be XSync'ed so the context
// reaches the server before EnableContext.
static std::atomic<bool> g_recordXError{false};
static std::atomic<bool> g_recordDataFlowing{false};
static XErrorHandler g_previousXHandler = nullptr;

static int recordXErrorHandler(Display*, XErrorEvent*) {
    g_recordXError = true;
    return 0;  // swallow the error; callers check g_recordXError and degrade
}

static unsigned long getTickCount() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return static_cast<unsigned long>(tv.tv_sec * 1000 + tv.tv_usec / 1000);
}

// X11 Record callback
static void eventCallback(XPointer priv, XRecordInterceptData* data) {
    // Any intercepted data (including StartOfData) proves the context was
    // enabled successfully and has started delivering
    g_recordDataFlowing = true;
    if (!g_instance || !g_instance->isRecording() || g_instance->isPaused()) {
        XRecordFreeData(data);
        return;
    }

    if (data->category != XRecordFromServer) {
        XRecordFreeData(data);
        return;
    }

    RecordedEvent event;
    event.timestamp = getTickCount() - g_instance->getStartTime();

    xEvent* xev = reinterpret_cast<xEvent*>(data->data);
    int type = xev->u.u.type & 0x7f;

    switch (type) {
        case KeyPress: {
            event.type = RecordedEventType::KeyDown;
            event.keyCode = xev->u.u.detail;
            g_instance->recordEvent(event);
            break;
        }

        case ButtonPress: {
            event.type = RecordedEventType::MouseDown;
            event.button = xev->u.u.detail - 1;
            g_instance->recordEvent(event);

            // Also record as click event
            RecordedEvent clickEvent = event;
            clickEvent.type = RecordedEventType::MouseClick;
            g_instance->recordEvent(clickEvent);
            break;
        }

        case ButtonRelease: {
            event.type = RecordedEventType::MouseUp;
            event.button = xev->u.u.detail - 1;
            g_instance->recordEvent(event);
            break;
        }

        case MotionNotify: {
            event.type = RecordedEventType::MouseMove;
            event.x = xev->u.keyButtonPointer.rootX;
            event.y = xev->u.keyButtonPointer.rootY;
            g_instance->recordEvent(event);
            break;
        }

        default:
            break;
    }

    XRecordFreeData(data);
}

} // namespace

MacroRecorder::MacroRecorder()
    : m_impl(std::make_unique<Impl>()) {
    g_instance = this;
}

MacroRecorder::~MacroRecorder() {
    stop();
}

void MacroRecorder::start() {
    if (m_recording) return;

    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        m_events.clear();
    }
    m_recording = true;
    m_paused = false;
    m_startTime = getTickCount();

    // Open two Display connections (disconnect->reconnect races are transiently
    // rejected; retries live in x11_display.hpp)
    Display* controlDisplay = platform::linux::openX11Display(nullptr);
    Display* dataDisplay = platform::linux::openX11Display(nullptr);

    if (!controlDisplay || !dataDisplay) {
        m_recording = false;
        if (controlDisplay) XCloseDisplay(controlDisplay);
        if (dataDisplay) XCloseDisplay(dataDisplay);
        return;
    }

    // Check Record Extension
    int major, minor;
    if (!XRecordQueryVersion(controlDisplay, &major, &minor)) {
        m_recording = false;
        XCloseDisplay(controlDisplay);
        XCloseDisplay(dataDisplay);
        return;
    }

    // Create record range
    XRecordClientSpec clients = XRecordAllClients;

    XRecordRange* range = XRecordAllocRange();
    if (!range) {
        m_recording = false;
        XCloseDisplay(controlDisplay);
        XCloseDisplay(dataDisplay);
        return;
    }

    range->device_events.first = KeyPress;
    range->device_events.last = MotionNotify;

    // Install a tolerant error handler: X errors from CreateContext/EnableContext
    // no longer take the default exit() path; the g_recordXError probe identifies
    // them and gracefully degrades to "recording unavailable"
    g_recordXError = false;
    g_previousXHandler = XSetErrorHandler(recordXErrorHandler);

    m_impl->recordContext = XRecordCreateContext(controlDisplay, 0, &clients, 1, &range, 1);
    XFree(range);
    XSync(controlDisplay, False);  // force a round trip so the async X error reaches the handler

    if (!m_impl->recordContext || g_recordXError) {
        XSetErrorHandler(g_previousXHandler);
        if (m_impl->recordContext) {
            XRecordFreeContext(controlDisplay, m_impl->recordContext);
            m_impl->recordContext = 0;
        }
        m_recording = false;
        XCloseDisplay(controlDisplay);
        XCloseDisplay(dataDisplay);
        return;
    }

    // The flowing flag must be cleared before enable: libXtst's
    // EnableContextAsync delivers StartOfData to the callback synchronously
    // before returning (observed in practice: cat=XRecordStartOfData arrives
    // while the enable return value is still being evaluated). Clearing the
    // flag after enable would erase the bit the callback just set, the 300ms
    // flow check below would time out forever, and recording could never start
    // on any healthy X server (previously misdiagnosed as "Xvfb always fails";
    // the real cause was this ordering bug).
    g_recordDataFlowing = false;
    if (!XRecordEnableContextAsync(dataDisplay, m_impl->recordContext, eventCallback, nullptr)) {
        XSetErrorHandler(g_previousXHandler);
        XRecordFreeContext(controlDisplay, m_impl->recordContext);
        m_recording = false;
        XCloseDisplay(controlDisplay);
        XCloseDisplay(dataDisplay);
        return;
    }

    m_impl->controlDisplay = controlDisplay;
    g_display = dataDisplay;

    // Start processing thread
    m_impl->processThread = std::thread([this]() {
        while (m_recording) {
            if (g_display) {
                XRecordProcessReplies(g_display);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });

    // EnableContext is an async request and the data connection enters
    // streaming mode afterwards — never XSync it (the stream never terminates,
    // so XSync would hang forever). Instead, wait for the processing thread to
    // consume the first intercepted data (a healthy server delivers StartOfData
    // within milliseconds) or for an X error to land; on timeout, degrade as
    // unavailable.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    while (!g_recordDataFlowing && !g_recordXError && std::chrono::steady_clock::now() < deadline) {
        sleepMs(5);
    }
    if (g_recordXError || !g_recordDataFlowing) {
        stop();  // reuse the cleanup path: join thread + disable/free context + close displays + restore handler
        return;
    }

    emitMacroState("recording");
}

void MacroRecorder::stop() {
    if (!m_recording) return;

    m_recording = false;

    if (m_impl->processThread.joinable()) {
        m_impl->processThread.join();
    }

    if (m_impl->recordContext && m_impl->controlDisplay) {
        Display* dataDisplay = g_display;
        XRecordDisableContext(m_impl->controlDisplay, m_impl->recordContext);
        XRecordFreeContext(m_impl->controlDisplay, m_impl->recordContext);
        XCloseDisplay(m_impl->controlDisplay);
        XCloseDisplay(dataDisplay);
        m_impl->recordContext = 0;
        m_impl->controlDisplay = nullptr;
        g_display = nullptr;
        // Recording is over; hand the process-level error handler back
        XSetErrorHandler(g_previousXHandler);
    }

    emitMacroState("stopped");
}

} // namespace wingman

#endif // __linux__ && !__APPLE__
