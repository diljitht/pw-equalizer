// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.h"
#include "daemon.h"
#include "tray.h"
#include "tui.h"
#include "window.h"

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
    "  -d, --daemon     run the equalizer in the background, with no interface\n"
    "  -t, --tray       show a tray icon\n"
    "  -w, --window     open the window\n"
    "      --preset NAME  load a preset\n"
    "      --toggle     enable or bypass the equalizer\n"
    "      --quit       stop the equalizer\n"
    "  -h, --help       show this help\n"
    "      --version    show the version\n"
    "\n"
    "Used when the daemon is started:\n"
    "      --foreground   with --daemon, do not detach (for service managers)\n"
    "      --no-smart     do not attach to the default output; offer a plain sink\n"
    "      --target NODE  with --no-smart, the node the sink plays to\n"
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
        return fail("the daemon is already running");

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

static int runGui(int argc, char **argv, Client &client, bool tray, bool window)
{
    g_set_prgname("pw-equalizer");           // the Wayland application id
    if (!gtk_init_check(&argc, &argv))
        return fail("cannot open the display");

    // One tray icon and one stand-alone window per session.
    if (!lock(tray ? "tray.lock" : "window.lock")) {
        if (!tray) {
            client.raise();
            client.wait(500);
        }
        return 0;
    }

    std::unique_ptr<Tray> icon;
    std::unique_ptr<Window> main;
    if (tray) {
        icon = std::make_unique<Tray>(client);
        if (window)
            icon->showWindow();
        client.onUpdate = [&] { icon->refresh(); };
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
        client.onError = [&](const std::string &m) { main->showError(m); };
        client.onRaise = [&] { main->present(); };
        main->present();
    }
    client.onLost = [] { gtk_main_quit(); };
    gtk_main();
    client.onUpdate = nullptr;
    client.onError = nullptr;
    client.onRaise = nullptr;
    client.onLost = nullptr;
    return 0;
}

int main(int argc, char **argv)
{
    bool daemon = false, foreground = false, tray = false, window = false;
    bool toggle = false, quit = false;
    std::string preset;
    Engine::Options options;
    std::vector<std::string> daemonArgs;

    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        const bool hasValue = i + 1 < argc;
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
        } else if (arg == "--toggle") {
            toggle = true;
        } else if (arg == "--quit") {
            quit = true;
        } else if (arg == "--preset" && hasValue) {
            preset = argv[++i];
        } else if (arg == "--no-smart") {
            options.smart = false;
            daemonArgs.push_back(arg);
        } else if (arg == "--target" && hasValue) {
            options.target = argv[++i];
            daemonArgs.insert(daemonArgs.end(), {arg, argv[i]});
        } else {
            std::fprintf(stderr, "pw-equalizer: bad argument '%s' (see --help)\n", argv[i]);
            return 2;
        }
    }

    std::setlocale(LC_ALL, "");
    if (daemon && foreground)
        return runDaemon(options);

    const bool gui = (tray || window) && !quit;
    const bool terminal = !gui && !daemon && !quit && !toggle && preset.empty();
    if (terminal && (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)))
        return fail("the terminal interface needs a terminal; try --window or --help");

    Client client;
    if (quit) {
        if (client.connect())
            client.quitDaemon();
        return 0;
    }
    const bool running = client.connect();
    if (!running && !client.start(daemonArgs))
        return fail("could not start the daemon");
    if (!preset.empty()) {
        client.loadPreset(preset);
        const std::string error = client.wait();
        if (!error.empty())
            return fail(error.c_str());
    }
    if (toggle) {
        client.toggle();
        client.wait();
    }

    if (gui)
        return runGui(argc, argv, client, tray, window);
    if (daemon) {
        std::puts(running ? "pw-equalizer is already running" : "pw-equalizer started");
        return 0;
    }
    return terminal ? runTui(client) : 0;
}
