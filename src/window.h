// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "dsp.h"
#include "engine.h"

#include <QMainWindow>
#include <QTimer>

class CurveView;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSlider;
class QSystemTrayIcon;

class Window : public QMainWindow {
    Q_OBJECT
public:
    explicit Window(const Engine::Options &options);
    ~Window() override;

    // Command from the command line of this or a second instance
    void command(const QStringList &args);
    void present();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    void buildTray();
    void fillPresets();
    void selectMatchingPreset();
    bool loadPreset(const QString &name);
    void savePreset();
    void deletePreset();
    void showParams();                       // params -> widgets
    void changed();                          // params -> engine and disk
    void updateStatus();
    void quit();

    dsp::Params params;
    std::unique_ptr<Engine> engine;
    QTimer applyTimer, saveTimer;
    bool updating = false;
    bool quitting = false;

    CurveView *curve = nullptr;
    QSlider *sliders[dsp::kBands] = {};
    QLabel *values[dsp::kBands] = {};
    QComboBox *presets = nullptr, *filterType = nullptr, *interpolation = nullptr;
    QCheckBox *master = nullptr, *eq = nullptr;
    QDoubleSpinBox *postGain = nullptr, *threshold = nullptr, *release = nullptr;
    QPushButton *removeButton = nullptr;
    QLabel *status = nullptr;
    QSystemTrayIcon *tray = nullptr;
};
