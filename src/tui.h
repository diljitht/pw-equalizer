// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class Client;

// Runs the terminal interface until the user leaves it; returns the exit status.
int runTui(Client &client);
