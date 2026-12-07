#pragma once

#include <QWidget>
#include <QElapsedTimer>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QTimer>
#include <QtCharts/QLineSeries>
#include <QtCharts/QValueAxis>
#include <functional>

#include "ywd_protocol.h"

// ============================================================================
// CalibrationPanel — encoder-zero session controls and electrical-angle plots
// Session transitions run for every received frame; rendering is throttled.
// ============================================================================
class CalibrationPanel : public QWidget
{
    Q_OBJECT

public:
    explicit CalibrationPanel(QWidget *parent = nullptr);

    std::function<bool(uint8_t, uint8_t)> sendCommand;
    std::function<void()> stopMotion;
    std::function<bool()> otaBusy;

    void setNodes(const QVector<uint8_t> &nodes);
    void setConnected(bool connected);
    void feedback(const FeedbackFrame &fb);
    void telemetry(const CalibrationTelemetry &sample);
    bool locked() const;
    bool busyNode(uint8_t node) const;
    bool active() const { return m_phase != Idle; }
    void stopMonitoring();
    QWidget *plotsWidget() const { return m_plotsWidget; }

signals:
    void message(const QString &text);

private:
    enum Phase { Idle, Preparing, Baseline, AwaitStart, Running, Uncertain };

    struct Feedback {
        FeedbackFrame value;
        qint64        time;
    };

    void buildPlots();
    void start();
    void tick();
    void status(const QString &text);
    bool stationary(qint64 after = -1) const;
    bool command(uint8_t cmd, uint8_t node = 0);
    void finish(const QString &text);
    void uncertain(const QString &text);
    void render();

    // --- Session state ---
    Phase    m_phase = Idle;
    bool     m_connected = false;
    bool     m_stream = false;
    bool     m_dirty = false;
    uint8_t  m_target = 0;
    uint8_t  m_reportedProgress = 0;
    qint64   m_phaseTime = 0;
    qint64   m_lastStream = -1;
    qint64   m_startTime = 0;
    QElapsedTimer m_clock;
    QMap<uint8_t, Feedback> m_feedback;
    QMap<uint8_t, bool> m_externalBusy;
    QVector<uint8_t> m_nodes;

    // --- Controls ---
    QComboBox    *m_node = nullptr;
    QLabel       *m_status = nullptr;
    QLabel       *m_values = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton  *m_start = nullptr;
    QPushButton  *m_stop = nullptr;
    QPushButton  *m_release = nullptr;
    QPushButton  *m_clearFault = nullptr;
    QPushButton  *m_save = nullptr;

    // --- Charts ---
    QWidget               *m_plotsWidget = nullptr;
    QtCharts::QLineSeries *m_foc = nullptr;
    QtCharts::QLineSeries *m_enc = nullptr;
    QtCharts::QLineSeries *m_diff = nullptr;
    QtCharts::QValueAxis  *m_timeAxis = nullptr;
    QtCharts::QValueAxis  *m_diffTimeAxis = nullptr;
    QtCharts::QValueAxis  *m_angleAxis = nullptr;
    QtCharts::QValueAxis  *m_diffAxis = nullptr;

    QVector<QPointF> m_focPoints;
    QVector<QPointF> m_encPoints;
    QVector<QPointF> m_diffPoints;
};
