#pragma once

#include <EGL/egl.h>
#include <android/native_window.h>

#include <string>

namespace tod {

// Create, use and destroy each session on its render thread.
class EglSession {
public:
    EglSession() = default;
    ~EglSession();

    EglSession(const EglSession&) = delete;
    EglSession& operator=(const EglSession&) = delete;

    bool attach(ANativeWindow* window, const std::string& diagnosticsPath) noexcept;
    bool querySize(int& width, int& height) const noexcept;
    bool swap() const noexcept;
    void reset() noexcept;

private:
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface surface_ = EGL_NO_SURFACE;
    bool current_ = false;
};

} // namespace tod
