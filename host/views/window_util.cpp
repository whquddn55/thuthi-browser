#include "window_util.h"

#if defined(__linux__)
#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace {
Display* display() {
  static Display* dpy = XOpenDisplay(nullptr);
  return dpy;
}
}  // namespace

void ApplyFramelessWindow(unsigned long handle) {
  Display* dpy = display();
  if (!dpy || !handle) return;
  struct MotifHints {
    unsigned long flags;
    unsigned long functions;
    unsigned long decorations;
    long input_mode;
    unsigned long status;
  };
  // MWM_HINTS_DECORATIONS with decorations = 0 hides the WM titlebar/border.
  MotifHints hints{2, 0, 0, 0, 0};
  const Atom prop = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
  XChangeProperty(dpy, static_cast<Window>(handle), prop, prop, 32,
                  PropModeReplace, reinterpret_cast<unsigned char*>(&hints), 5);
  XFlush(dpy);
}

void MoveNativeWindowBy(unsigned long handle, int dx, int dy) {
  Display* dpy = display();
  if (!dpy || !handle || (dx == 0 && dy == 0)) return;
  const Window xid = static_cast<Window>(handle);
  const Window root = DefaultRootWindow(dpy);
  int abs_x = 0, abs_y = 0;
  Window child = 0;
  if (!XTranslateCoordinates(dpy, xid, root, 0, 0, &abs_x, &abs_y, &child)) {
    return;
  }
  XMoveWindow(dpy, xid, abs_x + dx, abs_y + dy);
  XFlush(dpy);
}

#else

void ApplyFramelessWindow(unsigned long handle) { (void)handle; }
void MoveNativeWindowBy(unsigned long handle, int dx, int dy) {
  (void)handle;
  (void)dx;
  (void)dy;
}

#endif
