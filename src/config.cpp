// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>

namespace config {

static QString base()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
}

QString dir() { return base() + "/pw-equalizer"; }
QString presetDir() { return dir() + "/presets"; }
QString jamesdspDir() { return base() + "/jamesdsp"; }

bool load(const QString &path, dsp::Params &p)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    const QLocale c = QLocale::c();
    bool found = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        const int eq = line.indexOf('=');
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed();
        QString value = line.mid(eq + 1).trimmed();
        if (value.size() > 1 && value.startsWith('"') && value.endsWith('"'))
            value = value.mid(1, value.size() - 2);

        bool ok = false;
        const double number = c.toDouble(value, &ok);
        if (key == "master_enable") p.master = value == "true";
        else if (key == "tone_enable") p.eq = value == "true";
        else if (key == "tone_filtertype" && ok) p.filterType = qBound(0, int(number), 5);
        else if (key == "tone_interpolation" && ok) p.interpolation = qBound(0, int(number), 1);
        else if (key == "master_limthreshold" && ok) p.limThreshold = number;
        else if (key == "master_limrelease" && ok) p.limRelease = number;
        else if (key == "master_postgain" && ok) p.postGain = number;
        else if (key == "tone_eq") {
            // 15 frequencies followed by 15 gains
            const QStringList fields = value.split(';');
            if (fields.size() != 2 * dsp::kBands)
                continue;
            std::array<double, dsp::kBands> gains{};
            bool all = true;
            for (int i = 0; i < dsp::kBands && all; i++)
                gains[i] = c.toDouble(fields[dsp::kBands + i], &all);
            if (!all)
                continue;
            p.gains = gains;
        } else {
            continue;
        }
        found = true;
    }
    return found;
}

bool save(const QString &path, const dsp::Params &p)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    auto num = [](double v) { return QLocale::c().toString(v, 'g', 6); };
    auto flag = [](bool v) { return QString(v ? "true" : "false"); };
    QStringList eq;
    for (double f : dsp::kFreqs)
        eq << QString::number(f, 'f', 1);
    for (double g : p.gains)
        eq << num(g);

    const QString text = "master_enable=" + flag(p.master)
                         + "\nmaster_limrelease=" + num(p.limRelease)
                         + "\nmaster_limthreshold=" + num(p.limThreshold)
                         + "\nmaster_postgain=" + num(p.postGain)
                         + "\ntone_enable=" + flag(p.eq)
                         + "\ntone_eq=" + eq.join(';')
                         + "\ntone_filtertype=" + QString::number(p.filterType)
                         + "\ntone_interpolation=" + QString::number(p.interpolation) + "\n";
    file.write(text.toUtf8());
    return file.commit();
}

QStringList userPresets()
{
    QStringList names;
    for (const QString &d : {presetDir(), jamesdspDir() + "/presets"}) {
        for (const QFileInfo &f : QDir(d).entryInfoList({"*.conf"}, QDir::Files, QDir::Name)) {
            if (!names.contains(f.completeBaseName()))
                names << f.completeBaseName();
        }
    }
    return names;
}

QString presetPath(const QString &name)
{
    for (const QString &d : {presetDir(), jamesdspDir() + "/presets"}) {
        const QString path = d + "/" + name + ".conf";
        if (QFile::exists(path))
            return path;
    }
    return {};
}

} // namespace config
