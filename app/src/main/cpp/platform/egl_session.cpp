#include "platform/egl_session.hpp"

#include <EGL/eglext.h>
#include <android/log.h>

#include <mutex>

namespace tod {
namespace {

constexpr char kTag[] = "TodEgl";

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

bool EglSession::attach(ANativeWindow* window) noexcept {
    display_ = acquireDisplay();
    if (display_ == EGL_NO_DISPLAY) {
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        logError("eglBindAPI");
        reset();
        return false;
    }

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
    if (!eglChooseConfig(display_, configAttributes, &config, 1, &count)) {
        logError("eglChooseConfig");
        reset();
        return false;
    }
    if (count == 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "No EGL window config for GLES 3.0");
        reset();
        return false;
    }

    EGLint nativeFormat = 0;
    if (!eglGetConfigAttrib(display_, config, EGL_NATIVE_VISUAL_ID, &nativeFormat)) {
        logError("eglGetConfigAttrib(EGL_NATIVE_VISUAL_ID)");
        reset();
        return false;
    }
    const int result = ANativeWindow_setBuffersGeometry(window, 0, 0, nativeFormat);
    if (result != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "ANativeWindow_setBuffersGeometry: %d", result);
        reset();
        return false;
    }

    constexpr EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, contextAttributes);
    if (context_ == EGL_NO_CONTEXT) {
        logError("eglCreateContext");
        reset();
        return false;
    }

    surface_ = eglCreateWindowSurface(display_, config, window, nullptr);
    if (surface_ == EGL_NO_SURFACE) {
        logError("eglCreateWindowSurface");
        reset();
        return false;
    }

    if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
        logError("eglMakeCurrent");
        reset();
        return false;
    }
    current_ = true;
    if (!eglSwapInterval(display_, 1)) {
        logError("eglSwapInterval");
    }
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
