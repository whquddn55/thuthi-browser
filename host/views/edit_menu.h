#pragma once

#include "include/cef_context_menu_handler.h"

// The lines for a text field: what the dictionary proposes, undo, cut, copy,
// paste. The engine carries them out by itself.
void AddEditItems(CefRefPtr<CefContextMenuParams> params,
                  CefRefPtr<CefMenuModel> model);
