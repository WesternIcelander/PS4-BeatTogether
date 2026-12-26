#pragma once
// https:// community servers: the game lacks the root certificates many of them need (Let's Encrypt, even on 9.00).

#include "config.h"

bool https_install(const BtConfig *config);
