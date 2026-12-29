#pragma once

#include <string>

namespace jitterlab {

// Parses arguments, dispatches sender/receiver/benchmark/report, handles SIGINT/SIGTERM, and
// returns the CLI exit code documented in docs/CLI.md §3. Diagnostics go to stderr.
int run_cli(int argc, char** argv);

// Human-readable usage text (also printed by `jitterlab --help`).
std::string cli_help_text();

}  // namespace jitterlab
