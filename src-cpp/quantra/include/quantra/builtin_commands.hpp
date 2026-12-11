#pragma once

namespace quantra {

class App;

// Registers all built-in "quantra:*" IPC commands on the App's dispatcher.
void register_builtin_commands(App& app);

} // namespace quantra
