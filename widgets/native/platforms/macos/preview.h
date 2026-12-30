#pragma once

#include <objc/objc.h>
#include "desktop.h"

void preview_stream(id parent, Hover hover, bool enabled);
void dismiss_preview(void);
void open_twitch(const char *url);
