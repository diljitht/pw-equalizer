// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli.h"
#include "client.h"
#include "daemon.h"
#include "tui.h"
#ifdef PWEQ_GUI
#include "tray.h"
#include "window.h"
#endif

#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <glib-unix.h>
#include <sys/file.h>
#include <unistd.h>

static const char *usage =
    "Usage: pw-equalizer [options]\n"
    "\n"
    "With no options, opens the terminal interface.\n"
    "\n"
    "Interfaces:\n"
#ifdef PWEQ_GUI
    "  -w, --window          open the window\n"
    "  -t, --tray            show a tray icon\n"
#endif
    "  -d, --daemon          run the equalizer in the background, with no interface\n"
    "\n"
    "Settings (done in the order given; an interface may follow):\n"
    "      --status          show whether it is enabled, the preset and the bands\n"
    "      --enable          switch the equalizer on\n"
    "      --disable         pass audio through untouched\n"
    "      --toggle          switch between the two\n"
    "      --list-presets    list the presets\n"
    "      --preset NAME     load a preset\n"
    "      --gains LIST      set all 15 bands, e.g. 3,3,6,8,9,7,6,6,5,8,4,4,8,10,8\n"
    "      --file PATH       set the bands from a file: 15 gains, or a preset .conf\n"
    "      --band FREQ=DB    set one band, e.g. --band 1k=-2.5\n"
    "      --zero FREQ       set one band to 0 dB\n"
    "      --save NAME       save the bands as a preset of yours (replaces it)\n"
    "      --delete NAME     delete one of your presets\n"
    "      --visualizer on|off  show the visualizer in the interfaces\n"
    "      --quit            stop the equalizer\n"
    "\n"
    "Bands, in Hz: 25 40 63 100 160 250 400 630 1k 1.6k 2.5k 4k 6.3k 10k 16k.\n"
    "Gains are in dB, from -12 to 12.\n"
    "\n"
    "  -h, --help            show this help\n"
    "      --version         show the version\n"
    "\n"
    "Used when the daemon is started:\n"
    "      --foreground      with --daemon, do not detach (for service managers)\n"
    "      --no-smart        do not attach to the default output; offer a plain sink\n"
    "      --target NODE     with --no-smart, the node the sink plays to\n"
    "\n"
    "The interfaces start the daemon if needed; closing them leaves it running.\n";

static int fail(const char *what)
{
    std::fprintf(stderr, "pw-equalizer: %s\n", what);
    return 1;
}

// Held until the process ends; false if another process has it.
static bool lock(const char *name)
{
    const int fd = ::open(protocol::runtimePath(name).c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    return fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0;
}

static int runDaemon(const Engine::Options &options)
{
    if (!lock("daemon.lock"))
        return fail("the daemon is already running"), 3; // see the systemd service

    GMainLoop *loop = g_main_loop_new(nullptr, FALSE);
    int status = 0;
    {
        Daemon daemon(options, loop);
        if (!daemon.listen()) {
            status = fail("cannot create the control socket");
        } else {
            // Quit cleanly (and save) on SIGINT / SIGTERM
            auto quit = +[](gpointer l) -> gboolean {
                g_main_loop_quit(static_cast<GMainLoop *>(l));
                return G_SOURCE_CONTINUE;
            };
            g_unix_signal_add(SIGINT, quit, loop);
            g_unix_signal_add(SIGTERM, quit, loop);
            g_main_loop_run(loop);
        }
    }
    g_main_loop_unref(loop);
    return status;
}

#ifdef PWEQ_GUI
static int runGui(int argc, char **argv, Client &client, bool tray, bool window)
{
    g_set_prgname("pw-equalizer");           // the Wayland application id
    if (!gtk_init_check(&argc, &argv))
        return fail("cannot open the display");

    // One tray icon and one stand-alone window per session.
    if (tray && !lock("tray.lock")) {
        if (!window)
            return 0;
        tray = false;                        // there is one already: just the window
    }
    if (!tray && !lock("window.lock")) {
        client.raise();
        client.wait(500);
        return 0;
    }

    std::unique_ptr<Tray> icon;
    std::unique_ptr<Window> main;
    if (tray) {
        icon = std::make_unique<Tray>(client);
        if (window)
            icon->showWindow();
        client.onUpdate = [&] { icon->refresh(); };
        client.onSpectrum = [&] { icon->spectrum(); };
        client.onError = [&](const std::string &m) { icon->showError(m); };
    } else {
        main = std::make_unique<Window>(client);
        g_signal_connect(main->widget, "delete-event",
                         G_CALLBACK(+[](GtkWidget *, GdkEvent *, gpointer) -> gboolean {
                             gtk_main_quit();
                             return TRUE;    // the Window destroys it
                         }),
                         nullptr);
        client.onUpdate = [&] { main->refresh(); };
        client.onSpectrum = [&] { main->spectrum(); };
        client.onError = [&](const std::string &m) { main->showError(m); };
        client.onRaise = [&] { main->present(); };
        main->present();
    }
    client.onLost = [] { gtk_main_quit(); };
    gtk_main();
    client.onUpdate = nullptr;
    client.onSpectrum = nullptr;
    client.onError = nullptr;
    client.onRaise = nullptr;
    client.onLost = nullptr;
    return 0;
}
#endif

int main(int argc, char **argv)
{
    bool daemon = false, foreground = false, tray = false, window = false;
    bool quit = false;
    std::vector<cli::Action> actions;
    Engine::Options options;
    std::vector<std::string> daemonArgs;

    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        const bool hasValue = i + 1 < argc;
        std::string error;
        if (arg == "-h" || arg == "--help") {
            std::fputs(usage, stdout);
            return 0;
        } else if (arg == "--version") {
            std::puts("pw-equalizer " PWEQ_VERSION);
            return 0;
        } else if (arg == "-d" || arg == "--daemon") {
            daemon = true;
        } else if (arg == "--foreground") {
            foreground = true;
        } else if (arg == "-t" || arg == "--tray") {
            tray = true;
        } else if (arg == "-w" || arg == "--window") {
            window = true;
        } else if (arg == "--quit") {
            quit = true;
        } else if (cli::takes(arg) >= 0 && (cli::takes(arg) == 0 || hasValue)) {
            const std::string value = cli::takes(arg) ? argv[++i] : "";
            cli::Action action;
            if (!cli::parse(arg, value, action, error))
                return fail(error.c_str()), 2;
            actions.push_back(action);
        } else if (arg == "--no-smart") {
            options.smart = false;
            daemonArgs.push_back(arg);
        } else if (arg == "--target" && hasValue) {
            options.target = argv[++i];
            daemonArgs.insert(daemonArgs.end(), {arg, argv[i]});
        } else if (cli::takes(arg) == 1 || arg == "--target") {
            std::fprintf(stderr, "pw-equalizer: %s needs a value (see --help)\n", argv[i]);
            return 2;
        } else {
            std::fprintf(stderr, "pw-equalizer: bad argument '%s' (see --help)\n", argv[i]);
            return 2;
        }
    }

#ifndef PWEQ_GUI
    if (tray || window)
        return fail("this build has no window or tray icon (PWEQ_GUI was off)"), 2;
#endif

    std::setlocale(LC_ALL, "");
    if (daemon && foreground) {
        if (!actions.empty() || quit || tray || window)
            return fail("--foreground runs the daemon alone"), 2;
        return runDaemon(options);
    }

    const bool gui = (tray || window) && !quit;
    const bool terminal = !gui && !daemon && !quit && actions.empty();
    if (terminal && (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)))
        return fail("the terminal interface needs a terminal; try --window or --help");

    Client client;
    bool running = client.connect();
    // Asking a question, or quitting, does not start the daemon.
    const bool needed = gui || daemon || terminal
                        || std::any_of(actions.begin(), actions.end(), cli::changes);
    if (!running && needed) {
        if (!client.start(daemonArgs))
            return fail("could not start the daemon");
    }
    for (const cli::Action &action : actions) {
        std::string error;
        if (!cli::run(action, client, running || needed, error))
            return fail(error.c_str());
    }
    if (quit) {
        client.quitDaemon();
        return 0;
    }

#ifdef PWEQ_GUI
    if (gui)
        return runGui(argc, argv, client, tray, window);
#endif
    if (daemon) {
        std::puts(running ? "pw-equalizer is already running" : "pw-equalizer started");
        return 0;
    }
    return terminal ? runTui(client) : 0;
}
