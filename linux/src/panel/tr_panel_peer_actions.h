#pragma once

#include "tr_panel_internal.h"
#include "tr_json.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


void tr_panel_open_default_browser(const char *url);
/* False when the text is not a link that may be opened. */
bool tr_panel_launch_peer_url(const char *url);
void tr_panel_action_settings(tr_wl_panel_t *p);
void tr_panel_action_peer_click(tr_wl_panel_t *p, int idx);
