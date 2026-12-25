#pragma once
// Reads the PC tool's HTTP answer (tools/steam-login/Program.cs). No console calls, so the host test covers it.

#include <stdbool.h>
#include <stddef.h>

#define STEAM_TICKET_CAP (2560 * 2 + 1) // Steam's largest ticket, as hex

// True: ticket holds the hex ticket. False: ticket is empty and why says what went wrong.
bool steam_reply_parse(const char *reply, size_t len, char ticket[STEAM_TICKET_CAP], char *why, size_t whycap);
