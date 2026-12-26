#pragma once
// Points the game's multiplayer at the community server in the config, and logs in there as the player from the config.

#include <stdbool.h>

#include "bridge/il2cpp_bridge.h"
#include "config.h"

// Installs the hooks. Main thread, right after il2cpp_init. `config` must stay valid; choosing
// another server changes it.
bool server_install(BtConfig *config);

// The community server is in the game's network settings.
bool server_applied(void);

// Main thread. The name of the server in use, and of the next usable one in the config. NULL if there is none.
const char *server_name(void);
const char *server_next_name(void);
// Uses the next server from now on and saves that. `network`: the game's NetworkConfigSO. false: nothing changed.
bool server_use_next(void *network);

// For the other hook files.
// A finished Task<T> with this result, T an int or enum (or a struct that starts with one: the rest is 0). `method`: a
// method returning that Task<T>. NULL on failure.
Il2CppObject *finished_task_int(const MethodInfo *method, int32_t result);
// Hooks a method by name; logs and returns false if it isn't there.
bool hook_named(const char *klass, const char *ns, const char *method, int argc, void *replacement, void **orig);
