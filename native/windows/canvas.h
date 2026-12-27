#pragma once
#include "pictures.h"

// The page an extension shows, and the actions of what is selected on it.
const Json &canvas_view();
const Json &canvas_actions();
std::wstring shortcutText(const Json &shortcut);
void openLink(const std::wstring &link);

void form_show(const Json &fields, bool themed);
void form_close();
