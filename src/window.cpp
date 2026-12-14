// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"

#include "config.h"
#include "presets.h"

#include <QtWidgets>
#include <cmath>

// Frequency response the sliders ask for, on a log frequency axis
class CurveView : public QWidget {
public:
    explicit CurveView(const dsp::Params &p) : params(p) { setMinimumHeight(130); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(34, 6, -6, -6);
        const double range = 15;
        auto yOf = [&](double db) { return r.center().y() - db / range * r.height() / 2; };

        QColor grid = palette().color(QPalette::Text);
        grid.setAlphaF(0.2);
        for (int db = -12; db <= 12; db += 6) {
            g.setPen(grid);
            g.drawLine(QPointF(r.left(), yOf(db)), QPointF(r.right(), yOf(db)));
            g.setPen(palette().color(QPalette::Text));
            g.drawText(QRectF(0, yOf(db) - 8, 28, 16), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(db));
        }

        const dsp::Curve curve(params.gains, params.interpolation);
        QPainterPath path;
        for (int x = 0; x <= int(r.width()); x++) {
            const double f = 20 * std::pow(1000.0, x / r.width());   // 20 Hz .. 20 kHz
            const QPointF pt(r.left() + x,
                             yOf(qBound(-range, params.eq ? curve.at(f) : 0.0, range)));
            x ? path.lineTo(pt) : path.moveTo(pt);
        }
        const bool on = params.master && params.eq;
        g.setPen(QPen(palette().color(on ? QPalette::Highlight : QPalette::Mid), 2));
        g.drawPath(path);
    }

private:
    const dsp::Params &params;
};

static QIcon appIcon()
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter g(&pm);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(Qt::NoPen);
    g.setBrush(QColor(0x3d, 0xae, 0xe9));
    const int heights[] = {26, 46, 34, 56};
    for (int i = 0; i < 4; i++)
        g.drawRoundedRect(4 + i * 15, 60 - heights[i], 11, heights[i], 3, 3);
    return QIcon::fromTheme("pw-equalizer", QIcon(pm));
}

Window::Window(const Engine::Options &options)
{
    setWindowTitle("PipeWire Equalizer");
    setWindowIcon(appIcon());

    // First run: take over whatever JamesDSP is currently set to.
    const QString own = config::dir() + "/equalizer.conf";
    if (!config::load(own, params)) {
        config::load(config::jamesdspDir() + "/audio.conf", params);
        config::save(own, params);
    }

    buildUi();
    buildTray();

    applyTimer.setSingleShot(true);
    applyTimer.setInterval(30);              // coalesce slider drags
    connect(&applyTimer, &QTimer::timeout, this, [this] { engine->apply(params); });
    saveTimer.setSingleShot(true);
    saveTimer.setInterval(500);
    connect(&saveTimer, &QTimer::timeout, this,
            [this, own] { config::save(own, params); });

    engine = std::make_unique<Engine>(options, [this] {
        QMetaObject::invokeMethod(this, &Window::updateStatus, Qt::QueuedConnection);
    });
    engine->apply(params);

    fillPresets();
    showParams();
    updateStatus();
}

Window::~Window()
{
    engine.reset();                          // stop callbacks before widgets go
    config::save(config::dir() + "/equalizer.conf", params);
}

void Window::buildUi()
{
    auto *central = new QWidget;
    auto *layout = new QVBoxLayout(central);

    auto *top = new QHBoxLayout;
    master = new QCheckBox("Enabled");
    presets = new QComboBox;
    presets->setMinimumWidth(180);
    auto *saveButton = new QPushButton("Save as…");
    removeButton = new QPushButton("Delete");
    top->addWidget(master);
    top->addStretch();
    top->addWidget(new QLabel("Preset"));
    top->addWidget(presets);
    top->addWidget(saveButton);
    top->addWidget(removeButton);
    layout->addLayout(top);

    curve = new CurveView(params);
    layout->addWidget(curve, 1);

    auto *bands = new QGridLayout;
    for (int i = 0; i < dsp::kBands; i++) {
        values[i] = new QLabel;
        values[i]->setAlignment(Qt::AlignCenter);
        values[i]->setMinimumWidth(36);
        sliders[i] = new QSlider(Qt::Vertical);
        sliders[i]->setRange(-120, 120);     // tenths of a dB
        sliders[i]->setPageStep(10);
        sliders[i]->setMinimumHeight(180);
        const double f = dsp::kFreqs[i];
        auto *name = new QLabel(f < 1000 ? QString::number(f) : QString::number(f / 1000) + "k");
        name->setAlignment(Qt::AlignCenter);
        bands->addWidget(values[i], 0, i, Qt::AlignHCenter);
        bands->addWidget(sliders[i], 1, i, Qt::AlignHCenter);
        bands->addWidget(name, 2, i, Qt::AlignHCenter);
        connect(sliders[i], &QSlider::valueChanged, this, [this, i](int v) {
            if (updating)
                return;
            params.gains[i] = v / 10.0;
            values[i]->setText(QString::number(params.gains[i], 'f', 1));
            selectMatchingPreset();
            changed();
        });
    }
    layout->addLayout(bands, 2);

    auto *options = new QHBoxLayout;
    eq = new QCheckBox("Equalizer");
    filterType = new QComboBox;
    filterType->addItems({"FIR minimum phase", "IIR 4th order", "IIR 6th order",
                          "IIR 8th order", "IIR 10th order", "IIR 12th order"});
    interpolation = new QComboBox;
    interpolation->addItems({"PCHIP", "Modified Akima"});
    auto spin = [](double lo, double hi, const char *suffix) {
        auto *s = new QDoubleSpinBox;
        s->setRange(lo, hi);
        s->setDecimals(1);
        s->setSuffix(suffix);
        return s;
    };
    postGain = spin(-15, 15, " dB");
    threshold = spin(-60, -0.1, " dB");
    release = spin(1.5, 500, " ms");
    options->addWidget(eq);
    options->addWidget(filterType);
    options->addWidget(interpolation);
    options->addStretch();
    options->addWidget(new QLabel("Post gain"));
    options->addWidget(postGain);
    options->addWidget(new QLabel("Limiter"));
    options->addWidget(threshold);
    options->addWidget(release);
    layout->addLayout(options);

    setCentralWidget(central);
    status = new QLabel;
    statusBar()->addWidget(status, 1);

    connect(presets, &QComboBox::textActivated, this, &Window::loadPreset);
    connect(saveButton, &QPushButton::clicked, this, &Window::savePreset);
    connect(removeButton, &QPushButton::clicked, this, &Window::deletePreset);

    auto update = [this] {
        if (updating)
            return;
        params.master = master->isChecked();
        params.eq = eq->isChecked();
        params.filterType = filterType->currentIndex();
        params.interpolation = interpolation->currentIndex();
        params.postGain = postGain->value();
        // keep the stored 0 dB (JamesDSP's default) unless the user edits it
        if (std::fabs(threshold->value() - qMin(params.limThreshold, -0.1)) > 0.05)
            params.limThreshold = threshold->value();
        params.limRelease = release->value();
        interpolation->setEnabled(params.filterType == 0);
        changed();
    };
    connect(master, &QCheckBox::toggled, this, update);
    connect(eq, &QCheckBox::toggled, this, update);
    connect(filterType, &QComboBox::currentIndexChanged, this, update);
    connect(interpolation, &QComboBox::currentIndexChanged, this, update);
    for (auto *s : {postGain, threshold, release})
        connect(s, &QDoubleSpinBox::valueChanged, this, update);

    auto *quitAction = new QAction(this);
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &Window::quit);
    addAction(quitAction);
}

void Window::buildTray()
{
    tray = new QSystemTrayIcon(appIcon(), this);
    tray->setToolTip("PipeWire Equalizer");
    auto *menu = new QMenu(this);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        QAction *on = menu->addAction("Enabled");
        on->setCheckable(true);
        on->setChecked(params.master);
        connect(on, &QAction::triggered, this, [this](bool v) { master->setChecked(v); });
        QMenu *list = menu->addMenu("Preset");
        for (int i = 0; i < presets->count(); i++) {
            const QString name = presets->itemText(i);
            if (name.isEmpty())
                continue;                    // separator
            QAction *a = list->addAction(name, this, [this, name] { loadPreset(name); });
            a->setCheckable(true);
            a->setChecked(i == presets->currentIndex());
        }
        menu->addSeparator();
        menu->addAction("Show window", this, &Window::present);
        menu->addAction("Quit", this, &Window::quit);
    });
    menu->addAction("Show window");          // some trays ignore an empty menu
    tray->setContextMenu(menu);
    connect(tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger)
            isVisible() ? void(hide()) : present();
    });
    tray->show();
}

void Window::fillPresets()
{
    presets->clear();
    for (const auto &p : kBuiltinPresets)
        presets->addItem(p.name, false);
    const QStringList user = config::userPresets();
    if (!user.isEmpty())
        presets->insertSeparator(presets->count());
    for (const QString &name : user)
        presets->addItem(name, true);
    presets->setPlaceholderText("Custom");
    selectMatchingPreset();
}

void Window::selectMatchingPreset()
{
    int match = -1;
    for (const auto &p : kBuiltinPresets) {
        bool same = true;
        for (int i = 0; i < dsp::kBands; i++)
            same = same && std::fabs(p.gains[i] - params.gains[i]) < 0.01;
        if (same) {
            match = presets->findText(p.name);
            break;
        }
    }
    presets->setCurrentIndex(match);
    removeButton->setEnabled(false);
}

bool Window::loadPreset(const QString &name)
{
    const int index = presets->findText(name, Qt::MatchFixedString);
    if (index < 0)
        return false;
    if (presets->itemData(index).toBool()) {
        // a .conf preset replaces the settings it contains
        if (!config::load(config::presetPath(presets->itemText(index)), params)) {
            QMessageBox::warning(this, windowTitle(), "That preset has no equalizer settings.");
            return false;
        }
    } else {
        // a built-in one only sets the band gains, as in JamesDSP
        for (const auto &p : kBuiltinPresets)
            if (presets->itemText(index) == p.name)
                params.gains = p.gains;
        params.eq = true;
    }
    showParams();
    presets->setCurrentIndex(index);
    removeButton->setEnabled(presets->itemData(index).toBool()
                             && config::presetPath(presets->itemText(index)).startsWith(config::presetDir()));
    changed();
    return true;
}

void Window::savePreset()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Save preset", "Preset name",
                                               QLineEdit::Normal, {}, &ok)
                             .trimmed();
    if (!ok || name.isEmpty())
        return;
    for (const auto &p : kBuiltinPresets) {
        if (name.compare(p.name, Qt::CaseInsensitive) == 0) {
            QMessageBox::warning(this, windowTitle(), "That is the name of a built-in preset.");
            return;
        }
    }
    if (name.contains('/') || name.startsWith('.')) {
        QMessageBox::warning(this, windowTitle(), "Names cannot contain / or start with a dot.");
        return;
    }
    const QString path = config::presetDir() + "/" + name + ".conf";
    if (QFile::exists(path)
        && QMessageBox::question(this, windowTitle(), "Replace the preset \"" + name + "\"?")
               != QMessageBox::Yes)
        return;
    if (!config::save(path, params)) {
        QMessageBox::warning(this, windowTitle(), "Could not write " + path);
        return;
    }
    fillPresets();
    presets->setCurrentIndex(presets->findText(name));
    removeButton->setEnabled(true);
}

void Window::deletePreset()
{
    const QString name = presets->currentText();
    const QString path = config::presetDir() + "/" + name + ".conf";
    if (name.isEmpty()
        || QMessageBox::question(this, windowTitle(), "Delete the preset \"" + name + "\"?")
               != QMessageBox::Yes)
        return;
    QFile::remove(path);
    fillPresets();
}

void Window::showParams()
{
    updating = true;
    for (int i = 0; i < dsp::kBands; i++) {
        sliders[i]->setValue(qRound(params.gains[i] * 10));
        values[i]->setText(QString::number(params.gains[i], 'f', 1));
    }
    master->setChecked(params.master);
    eq->setChecked(params.eq);
    filterType->setCurrentIndex(params.filterType);
    interpolation->setCurrentIndex(params.interpolation);
    interpolation->setEnabled(params.filterType == 0);
    postGain->setValue(params.postGain);
    threshold->setValue(params.limThreshold);
    release->setValue(params.limRelease);
    updating = false;
    curve->update();
}

void Window::changed()
{
    curve->update();
    applyTimer.start();
    saveTimer.start();
}

void Window::updateStatus()
{
    if (!engine)
        return;
    const Engine::State s = engine->state();
    QString text;
    if (s.status == Engine::Status::Error)
        text = "Error: " + QString::fromStdString(s.message);
    else if (s.jamesdspRunning)
        text = "JamesDSP is also running: quit it, or audio is processed twice.";
    else if (s.status == Engine::Status::Connecting)
        text = "Connecting to PipeWire…";
    else
        text = QString("Active, %1 kHz").arg(s.sampleRate / 1000);
    status->setText(text);
}

void Window::command(const QStringList &args)
{
    for (int i = 0; i < args.size(); i++) {
        if (args[i] == "--toggle")
            master->setChecked(!master->isChecked());
        else if (args[i] == "--preset" && i + 1 < args.size())
            loadPreset(args[++i]);
        else if (args[i] == "--quit")
            QTimer::singleShot(0, this, &Window::quit);
        else if (args[i] == "--show")
            present();
    }
}

void Window::present()
{
    show();
    raise();
    activateWindow();
}

void Window::closeEvent(QCloseEvent *event)
{
    // With a tray icon, closing only hides; the equalizer keeps running.
    if (!quitting && QSystemTrayIcon::isSystemTrayAvailable()) {
        hide();
        event->ignore();
        return;
    }
    event->accept();
    qApp->quit();
}

void Window::quit()
{
    quitting = true;
    qApp->quit();
}
