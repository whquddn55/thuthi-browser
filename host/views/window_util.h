#pragma once

// Native window helpers for the custom (Edge-like) titlebar.
// On Linux/X11: removes the window-manager decoration and moves the window
// directly so the HTML chrome can provide its own drag regions and controls.
// Other platforms are no-ops for now (the WM frame stays).
void ApplyFramelessWindow(unsigned long handle);
void MoveNativeWindowBy(unsigned long handle, int dx, int dy);
