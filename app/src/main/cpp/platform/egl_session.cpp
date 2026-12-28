#include "platform/egl_session.hpp"

#include <EGL/eglext.h>
#include <android/log.h>

#include <mutex>
#include <fstream>
#include <string>

namespace tod {
namespace {

constexpr char kTag[] = "TodEgl";

void recordStage(const std::string& path, const char* stage) noexcept {
    try {
        std::ofstream log(path + "/tod-diagnostics.log", std::ios::out | std::ios::app);
        if (log) {
            log << "EGL_STAGE: " << stage << "\\n---\\n";
            log.flush();
        }
    } catch (...) {
    }
}

void logError(const char* operation) noexcept {
    const EGLint error = eglGetError();
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s: %s (0x%04x)", operation,
                        error == EGL_CONTEXT_LOST ? "EGL_CONTEXT_LOST" : "EGL error", error);
}

// Activities can overlap. The last active session owns eglTerminate.
std::mutex displayMutex;
EGLDisplay sharedDisplay = EGL_NO_DISPLAY;
unsigned displayUsers = 0;

EGLDisplay acquireDisplay() noexcept {
    std::lock_guard lock(displayMutex);
    if (displayUsers == 0) {
        const EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display == EGL_NO_DISPLAY) {
            logError("eglGetDisplay");
            return EGL_NO_DISPLAY;
        }
        if (!eglInitialize(display, nullptr, nullptr)) {
            logError("eglInitialize");
            return EGL_NO_DISPLAY;
        }
        sharedDisplay = display;
    }

    ++displayUsers;
    return sharedDisplay;
}

void releaseDisplay() noexcept {
    std::lock_guard lock(displayMutex);
    if (--displayUsers == 0) {
        if (!eglTerminate(sharedDisplay)) {
            logError("eglTerminate");
        }
        sharedDisplay = EGL_NO_DISPLAY;
    }
}

} // namespace

EglSession::~EglSession() {
    reset();
}

bool EglSession::attach(ANativeWindow* window, const std::string& diagnosticsPath) noexcept {
    recordStage(diagnosticsPath, "ATTACH_BEGIN");
    recordStage(diagnosticsPath, "DISPLAY_ACQUIRE_BEGIN");
    display_ = acquireDisplay();
    recordStage(diagnosticsPath, display_ == EGL_NO_DISPLAY ? "DISPLAY_ACQUIRE_FAILED" : "DISPLAY_ACQUIRE_OK");
    if (display_ == EGL_NO_DISPLAY) {
        return false;
    }
    recordStage(diagnosticsPath, "BIND_API_BEGIN");
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        recordStage(diagnosticsPath, "BIND_API_FAILED");
        logError("eglBindAPI");
        reset();
        return false;
    }

    recordStage(diagnosticsPath, "BIND_API_OK");

    constexpr EGLint configAttributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_STENCIL_SIZE, 0,
        EGL_NONE
    };

    EGLConfig config = nullptr;
    EGLint count = 0;
    recordStage(diagnosticsPath, "CHOOSE_CONFIG_BEGIN");
    if (!eglChooseConfig(display_, configAttributes, &config, 1, &count)) {
        recordStage(diagnosticsPath, "CHOOSE_CONFIG_FAILED");
        logError("eglChooseConfig");
        reset();
        return false;
    }
    recordStage(diagnosticsPath, count == 0 ? "CHOOSE_CONFIG_EMPTY" : "CHOOSE_CONFIG_OK");
    if (count == 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "No EGL window config for GLES 3.0");
        reset();
        return false;
    }

    recordStage(diagnosticsPath, "GET_NATIVE_FORMAT_BEGIN");
    EGLint nativeFormat = 0;
    if (!eglGetConfigAttrib(display_, config, EGL_NATIVE_VISUAL_ID, &nativeFormat)) {
        logError("eglGetConfigAttrib(EGL_NATIVE_VISUAL_ID)");
        reset();
        return false;
    }
    recordStage(diagnosticsPath, "GET_NATIVE_FORMAT_OK");
    recordStage(diagnosticsPath, "SET_BUFFER_GEOMETRY_BEGIN");
    const int result = ANativeWindow_setBuffersGeometry(window, 0, 0, nativeFormat);
    recordStage(diagnosticsPath, result == 0 ? "SET_BUFFER_GEOMETRY_OK" : "SET_BUFFER_GEOMETRY_FAILED");
    if (result != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "ANativeWindow_setBuffersGeometry: %d", result);
        reset();
        return false;
    }

    constexpr EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    recordStage(diagnosticsPath, "CREATE_CONTEXT_BEGIN");
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, contextAttributes);
    recordStage(diagnosticsPath, context_ == EGL_NO_CONTEXT ? "CREATE_CONTEXT_FAILED" : "CREATE_CONTEXT_OK");
    if (context_ == EGL_NO_CONTEXT) {
        logError("eglCreateContext");
        reset();
        return false;
    }

    recordStage(diagnosticsPath, "CREATE_WINDOW_SURFACE_BEGIN");
    surface_ = eglCreateWindowSurface(display_, config, window, nullptr);
    recordStage(diagnosticsPath, surface_ == EGL_NO_SURFACE ? "CREATE_WINDOW_SURFACE_FAILED" : "CREATE_WINDOW_SURFACE_OK");
    if (surface_ == EGL_NO_SURFACE) {
        logError("eglCreateWindowSurface");
        reset();
        return false;
    }

    recordStage(diagnosticsPath, "MAKE_CURRENT_BEGIN");
    if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
        recordStage(diagnosticsPath, "MAKE_CURRENT_FAILED");
        logError("eglMakeCurrent");
        reset();
        return false;
    }
    current_ = true;
    recordStage(diagnosticsPath, "MAKE_CURRENT_OK");
    recordStage(diagnosticsPath, "SWAP_INTERVAL_BEGIN");
    if (!eglSwapInterval(display_, 1)) {
        logError("eglSwapInterval");
    }
    recordStage(diagnosticsPath, "ATTACH_OK");
    return true;
}

bool EglSession::querySize(int& width, int& height) const noexcept {
    EGLint w = 0;
    EGLint h = 0;
    if (!eglQuerySurface(display_, surface_, EGL_WIDTH, &w)
        || !eglQuerySurface(display_, surface_, EGL_HEIGHT, &h)) {
        logError("eglQuerySurface");
        return false;
    }

    width = w;
    height = h;
    return width > 0 && height > 0;
}

bool EglSession::swap() const noexcept {
    if (!eglSwapBuffers(display_, surface_)) {
        logError("eglSwapBuffers");
        return false;
    }
    return true;
}

void EglSession::reset() noexcept {
    if (display_ == EGL_NO_DISPLAY) {
        return;
    }

    if (current_ && !eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT)) {
        logError("eglMakeCurrent(unbind)");
        // Clear the thread's EGL bindings if a lost context prevents unbinding.
        if (!eglReleaseThread()) {
            logError("eglReleaseThread(unbind)");
        }
    }
    current_ = false;
    if (surface_ != EGL_NO_SURFACE && !eglDestroySurface(display_, surface_)) {
        logError("eglDestroySurface");
    }
    surface_ = EGL_NO_SURFACE;
    if (context_ != EGL_NO_CONTEXT && !eglDestroyContext(display_, context_)) {
        logError("eglDestroyContext");
    }
    context_ = EGL_NO_CONTEXT;
    releaseDisplay();
    display_ = EGL_NO_DISPLAY;
}

} // namespace tod
