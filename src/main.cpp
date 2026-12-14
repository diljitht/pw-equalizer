// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"

#include <QApplication>
#include <QDataStream>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

static int signalFd[2];

static void onSignal(int)
{
    const char c = 1;
    (void)!::write(signalFd[0], &c, 1);
}

static const char *usage =
    "Usage: pw-equalizer [options]\n"
    "  --hidden         start in the tray\n"
    "  --preset NAME    load a preset\n"
    "  --toggle         enable or bypass the equalizer\n"
    "  --show           show the window\n"
    "  --quit           stop the running equalizer\n"
    "  --no-smart       do not attach to the default output; offer a plain sink\n"
    "  --target NODE    with --no-smart, the node the sink plays to\n"
    "Options given while the equalizer is running are passed on to it.\n";

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (qstrcmp(argv[i], "--help") == 0 || qstrcmp(argv[i], "-h") == 0) {
            std::fputs(usage, stdout);
            return 0;
        }
    }

    QApplication app(argc, argv);
    app.setApplicationName("pw-equalizer");
    app.setDesktopFileName("pw-equalizer");
    app.setQuitOnLastWindowClosed(false);

    const QStringList args = app.arguments().mid(1);
    Engine::Options options;
    for (int i = 0; i < args.size(); i++) {
        if (args[i] == "--no-smart")
            options.smart = false;
        else if (args[i] == "--target" && i + 1 < args.size())
            options.target = args[i + 1].toStdString();
    }

    // One instance per session; later ones forward their arguments.
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString socket = runtime + "/pw-equalizer.sock";
    QLockFile lock(runtime + "/pw-equalizer.lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock(100)) {
        QLocalSocket client;
        client.connectToServer(socket);
        if (!client.waitForConnected(2000)) {
            std::fputs("pw-equalizer is running but not responding\n", stderr);
            return 1;
        }
        QByteArray data;
        QDataStream out(&data, QIODevice::WriteOnly);
        out << (args.isEmpty() ? QStringList{"--show"} : args);
        client.write(data);
        client.waitForBytesWritten(2000);
        client.disconnectFromServer();
        return 0;
    }
    if (args.contains("--quit"))
        return 0;                            // nothing was running

    Window window(options);

    QLocalServer::removeServer(socket);
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    server.listen(socket);
    QObject::connect(&server, &QLocalServer::newConnection, &window, [&] {
        QLocalSocket *peer = server.nextPendingConnection();
        QObject::connect(peer, &QLocalSocket::disconnected, &window, [&window, peer] {
            QDataStream stream(peer->readAll());
            QStringList forwarded;
            stream >> forwarded;
            window.command(forwarded);
            peer->deleteLater();
        });
    });

    // Quit cleanly (and save) on SIGINT / SIGTERM
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, signalFd) == 0) {
        auto *notifier = new QSocketNotifier(signalFd[1], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, &QApplication::quit);
        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
    }

    window.command(args);
    if (!args.contains("--hidden"))
        window.present();
    return app.exec();
}
