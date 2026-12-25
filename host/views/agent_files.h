#pragma once

#include <QJsonObject>
#include <QString>

// What the browser carries for agents (the folder agent/): the bridge with its
// daemon, the parallel-browser command, and the guide on how to use it.

// Writes the files into the profile and returns their folder, or nothing when
// that fails.
QString UnpackAgentFiles();

// Node.js of this computer, or nothing.
QString FindNode();

// The command in the user's terminal, and the guide where Claude Code looks for
// skills. Neither replaces a file that is not ours.
//   path     where the command is, or would be
//   installed, guide   whether they are there and ours
//   onPath   whether a terminal finds that folder
//   other    another parallel-browser that is found first
QJsonObject AgentCommandState();
// What went wrong, for the user, or nothing.
QString InstallAgentCommand();
QString RemoveAgentCommand();
// After an update of the browser or a move of the profile.
void RefreshAgentCommand();
