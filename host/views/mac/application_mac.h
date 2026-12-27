#pragma once

// What macOS expects of a program with windows: an NSApplication that CEF can
// work with, and a menu. The keys with Command live in the menu, because a
// CefWindow accelerator knows no Command key.
void StartMacApplication();  // before CefInitialize
void ShowMacMenu();          // after it
