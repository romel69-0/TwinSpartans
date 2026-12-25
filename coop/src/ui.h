#pragma once
#include "mem.h"
// The co-op panel (F10) over the game's window. It only shows what `ui_say` was given and collects the player's choice.
enum { UI_NONE, UI_HOST, UI_PASTE, UI_GO, UI_LEAVE };
void ui_start();
int ui_choice();
void ui_open(bool on);                                            // the panel, without F10
unsigned clip_count();                                           // changes with every copy                                                  // what was pressed since the last call
void ui_panel(const std::wstring& lines);                         // the open panel's text
void ui_note(const std::wstring& line, int seconds);              // a line at the top for some seconds
std::string clip_get();
void clip_set(const std::string& s);
