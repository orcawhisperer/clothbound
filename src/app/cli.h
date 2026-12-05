#pragma once

#include <QStringList>

// Headless commands for scripts and agents: clothbound info, list, add, notes,
// search, passage, export-m4b, sync, mcp, voices, ai, and skill. They need no
// display, print JSON with --json, and return exit code 0 or 1 cleanly without
// calling ::exit().
using McpRunner = int (*)(const QStringList &arguments);
void registerMcpRunner(McpRunner runner);
bool isCliCommand(const QString &word);
QString cliSummary();
int runCli(const QStringList &arguments);
