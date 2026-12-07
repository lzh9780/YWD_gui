#include "calibration_panel.h"
#include "YwdChartStyle.hpp"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QtCharts/QChartView>
#include <cmath>
#include <algorithm>

// ============================================================================
// Construction
// ============================================================================
CalibrationPanel::CalibrationPanel(QWidget *parent)
    : QWidget(parent)
{
    m_clock.start();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto *note = new QLabel("Electrical-zero alignment moves the rotor. Stop the mechanism first.\n"
                           "Position Zero (0x03) is a separate operation.");
    note->setWordWrap(true);
    layout->addWidget(note);
    m_node = new QComboBox;
    layout->addWidget(m_node);
    m_start = new QPushButton("Start Encoder Calibration");
    m_stop = new QPushButton("Stop Monitoring");
    m_stop->setToolTip("Stops angle telemetry only; does not abort calibration.");
    m_release = new QPushButton("Release Interlock");
    m_release->setToolTip("Requires new stationary feedback and a disabled target.");
    m_clearFault = new QPushButton("Clear Fault After Check");
    m_clearFault->setToolTip("Requires new stationary, non-calibrating feedback before fault recovery.");
    m_save = new QPushButton("Save Parameters");
    m_save->setEnabled(false);
    layout->addWidget(m_start);
    auto *buttons = new QGridLayout;
    buttons->addWidget(m_stop, 0, 0);
    buttons->addWidget(m_save, 0, 1);
    buttons->addWidget(m_release, 1, 0);
    buttons->addWidget(m_clearFault, 1, 1);
    layout->addLayout(buttons);
    m_status = new QLabel("Disconnected");
    m_status->setWordWrap(true);
    m_values = new QLabel("No angle telemetry");
    m_values->setWordWrap(true);
    m_progress = new QProgressBar;
    m_progress->setValue(0);
    m_progress->setFormat("Firmware progress: %p%");
    layout->addWidget(m_status);
    layout->addWidget(m_progress);
    layout->addWidget(m_values);
    buildPlots();
    layout->addWidget(m_plotsWidget, 1);

    connect(m_start, &QPushButton::clicked, this, &CalibrationPanel::start);
    connect(m_stop, &QPushButton::clicked, this, &CalibrationPanel::stopMonitoring);
    connect(m_clearFault, &QPushButton::clicked, this, [this] {
        if (m_phase != Uncertain || !m_connected)
            return;
        for (auto node : m_nodes) {
            auto it = m_feedback.constFind(node);
            if (it == m_feedback.cend() || m_clock.elapsed() - it->time > 500 ||
                it->time <= m_phaseTime || it->value.state == 3 ||
                !std::isfinite(it->value.velocity) || std::abs(it->value.velocity) >= 0.1f) {
                status("Fault recovery requires fresh stationary, non-calibrating feedback.");
                return;
            }
        }
        auto it = m_feedback.constFind(m_target);
        if (m_nodes.isEmpty() || it == m_feedback.cend() || it->value.state != 2)
            return;
        if (command(SYS_CMD_CLEAR_FAULT)) {
            m_phaseTime = m_clock.elapsed();
            status("Clear Fault sent; wait for disabled feedback, then release the interlock.");
        }
    });
    connect(m_release, &QPushButton::clicked, this, [this] {
        auto it = m_feedback.constFind(m_target);
        if (m_phase != Uncertain || it == m_feedback.cend() ||
            m_clock.elapsed() - it->time > 500 || it->time <= m_phaseTime ||
            it->value.state != 0 || !stationary()) {
            status("Cannot release: fresh disabled, stationary target feedback is required.");
            return;
        }
        finish("Interlock released from fresh disabled feedback; calibration success unconfirmed.");
    });
    connect(m_save, &QPushButton::clicked, this, [this] {
        if (!locked() && (!otaBusy || !otaBusy()) && command(SYS_CMD_SAVE))
            status("Save command sent; no dedicated save acknowledgment is defined.");
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &CalibrationPanel::tick);
    timer->start(50);
}

// ============================================================================
// Calibration plots — same theme and line appearance as the feedback diagrams
// ============================================================================
void CalibrationPanel::buildPlots()
{
    auto *chart = new QtCharts::QChart;
    YwdChartStyle::applyChart(chart);
    chart->setTitle("Electrical angles");
    m_foc = new QtCharts::QLineSeries;
    m_foc->setName("FOC (rad)");
    m_enc = new QtCharts::QLineSeries;
    m_enc->setName("Encoder (rad)");
    m_timeAxis = new QtCharts::QValueAxis;
    m_timeAxis->setTitleText("Time (s)");
    m_angleAxis = new QtCharts::QValueAxis;
    m_angleAxis->setTitleText("Angle (rad)");
    m_timeAxis->setLabelFormat("%.1f");
    m_angleAxis->setLabelFormat("%.3f");
    YwdChartStyle::applyAxis(m_timeAxis);
    YwdChartStyle::applyAxis(m_angleAxis);
    m_foc->setPen(QPen(QColor("#e6194b"), 1.5));
    m_enc->setPen(QPen(QColor("#3cb44b"), 1.5));
    chart->addAxis(m_timeAxis, Qt::AlignBottom);
    chart->addAxis(m_angleAxis, Qt::AlignLeft);
    for (auto *s : {m_foc, m_enc}) {
        chart->addSeries(s);
        s->attachAxis(m_timeAxis);
        s->attachAxis(m_angleAxis);
    }
    m_timeAxis->setRange(0, 5);
    m_angleAxis->setRange(-4, 4);

    auto *differenceChart = new QtCharts::QChart;
    YwdChartStyle::applyChart(differenceChart);
    differenceChart->setTitle("FOC minus Encoder (wrapped difference)");
    differenceChart->legend()->hide();
    m_diff = new QtCharts::QLineSeries;
    m_diff->setPen(QPen(QColor("#ffe119"), 1.5));
    m_diffTimeAxis = new QtCharts::QValueAxis;
    m_diffTimeAxis->setTitleText("Time (s)");
    m_diffAxis = new QtCharts::QValueAxis;
    m_diffAxis->setTitleText(QStringLiteral("Δθ (rad)"));
    m_diffTimeAxis->setLabelFormat("%.1f");
    YwdChartStyle::applyAxis(m_diffTimeAxis);
    YwdChartStyle::applyAxis(m_diffAxis);
    m_diffAxis->setTickCount(5);
    m_diffAxis->setLabelFormat("%.4g");
    differenceChart->addAxis(m_diffTimeAxis, Qt::AlignBottom);
    differenceChart->addAxis(m_diffAxis, Qt::AlignLeft);
    differenceChart->addSeries(m_diff);
    m_diff->attachAxis(m_diffTimeAxis);
    m_diff->attachAxis(m_diffAxis);
    m_diffTimeAxis->setRange(0, 5);
    m_diffAxis->setRange(-0.1, 0.1);

    auto *plots = new QSplitter(Qt::Vertical, this);
    auto *angleView = new QtCharts::QChartView(chart);
    auto *differenceView = new QtCharts::QChartView(differenceChart);
    angleView->setMinimumHeight(180);
    differenceView->setMinimumHeight(150);
    angleView->setRenderHint(QPainter::Antialiasing);
    differenceView->setRenderHint(QPainter::Antialiasing);
    plots->addWidget(angleView);
    plots->addWidget(differenceView);
    plots->setChildrenCollapsible(false);
    plots->setStretchFactor(0, 3);
    plots->setStretchFactor(1, 2);
    plots->setSizes({330, 220});
    m_plotsWidget = plots;
}

// ============================================================================
// Connection and feedback
// ============================================================================

void CalibrationPanel::setNodes(const QVector<uint8_t> &nodes)
{
    m_nodes = nodes;
    m_node->clear();
    for (auto node : nodes)
        m_node->addItem(QString("Node 0x%1").arg(node, 2, 16, QChar('0')), node);
}

void CalibrationPanel::setConnected(bool connected)
{
    m_connected = connected;
    if (!connected) {
        if (active())
            uncertain("Disconnected: calibration outcome unknown. Reconnect and check feedback.");
        m_stream = false;
        m_feedback.clear();
        m_externalBusy.clear();
        m_save->setEnabled(false);
    }
}

bool CalibrationPanel::busyNode(uint8_t node) const
{
    return m_externalBusy.value(node, false);
}

bool CalibrationPanel::locked() const
{
    if (active())
        return true;
    for (bool busy : m_externalBusy) {
        if (busy)
            return true;
    }
    return false;
}

void CalibrationPanel::feedback(const FeedbackFrame &fb)
{
    m_feedback[fb.motor_id] = {fb, m_clock.elapsed()};
    m_externalBusy[fb.motor_id] = fb.state == 3;
    if (fb.state == 3 && stopMotion)
        stopMotion();
    if (!(fb.fault || fb.state == 2))
        return;
    const QString detail = QString("node 0x%1, state=%2, fault=0x%3, velocity=%4 rad/s")
        .arg(fb.motor_id, 2, 16, QChar('0')).arg(fb.state)
        .arg(fb.fault, 2, 16, QChar('0')).arg(fb.velocity, 0, 'f', 4);
    if ((m_phase == Preparing || m_phase == Baseline) && fb.motor_id == m_target) {
        // No 0x23 has been sent. Return control to the normal fault-recovery UI.
        finish("Not started: motor fault (" + detail +
               "). Inspect the Feedback fault code, resolve it, then use System > Clear Fault and retry.");
    } else if (fb.motor_id == m_target && active() && m_phase != Uncertain) {
        uncertain("Motor fault after calibration start (" + detail +
                  "): outcome unknown. Check feedback before releasing interlock.");
    }
}

bool CalibrationPanel::stationary(qint64 after) const
{
    for (auto node : m_nodes) {
        auto it = m_feedback.constFind(node);
        if (it == m_feedback.cend() || m_clock.elapsed() - it->time > 500 || it->time <= after ||
            !std::isfinite(it->value.velocity) || std::abs(it->value.velocity) >= 0.1f ||
            (it->value.state != 0 && it->value.state != 2)) return false;
        // A sibling's latched fault does not make the calibration target faulty.
        // Its output must still be off and its measured speed must be stationary.
        if (node == m_target && (it->value.state != 0 || it->value.fault))
            return false;
    }
    return !m_nodes.isEmpty();
}

void CalibrationPanel::status(const QString &text)
{
    m_status->setText(text);
    emit message("[Calibration] " + text);
}

bool CalibrationPanel::command(uint8_t cmd, uint8_t node)
{
    if (!node)
        node = m_target;
    if (!m_connected || !sendCommand || !sendCommand(node, cmd)) {
        uncertain("Command transmission failed; check connection and motor feedback.");
        return false;
    }
    return true;
}

// ============================================================================
// Session commands and transitions
// ============================================================================
void CalibrationPanel::start()
{
    if (!m_connected || locked() || m_node->currentIndex() < 0 || (otaBusy && otaBusy()))
        return;
    m_target = uint8_t(m_node->currentData().toUInt());
    m_save->setEnabled(false);
    m_phase = Preparing;
    m_phaseTime = m_clock.elapsed();
    m_progress->setValue(0);
    if (stopMotion)
        stopMotion();
    // All periodic senders stop together, so disable all discovered axes in
    // the same event-loop turn rather than leaving siblings enabled to time out.
    // Attempt every disable even if a different node's transmission fails.
    bool sentAll = true;
    for (auto node : m_nodes) {
        if (!command(SYS_CMD_DISABLE, node))
            sentAll = false;
    }
    if (sentAll)
        status("Waiting for fresh stationary feedback: target disabled and healthy; other axes disabled or faulted...");
}

void CalibrationPanel::uncertain(const QString &text)
{
    m_phase = Uncertain;
    m_phaseTime = m_clock.elapsed();
    status(text);
}

void CalibrationPanel::finish(const QString &text)
{
    if (m_stream && !command(SYS_CMD_ANGLE_STOP))
        return;
    m_stream = false;
    m_phase = Idle;
    status(text);
}

void CalibrationPanel::stopMonitoring()
{
    if (m_stream) {
        if (!command(SYS_CMD_ANGLE_STOP))
            return;
        m_stream = false;
    }
    if (active())
        uncertain("Monitoring stopped; calibration is not aborted. Interlock remains active.");
}

void CalibrationPanel::telemetry(const CalibrationTelemetry &s)
{
    if (s.node != m_target || !m_stream)
        return;
    const auto now = m_clock.elapsed();
    m_lastStream = now;
    const double t = (now - m_startTime) / 1000.0;
    const double d = std::atan2(std::sin(double(s.focAngle) - s.encoderAngle),
                                std::cos(double(s.focAngle) - s.encoderAngle));
    m_focPoints.append({t, s.focAngle});
    m_encPoints.append({t, s.encoderAngle});
    m_diffPoints.append({t, d});
    while (m_focPoints.size() > 1000) {
        m_focPoints.removeFirst();
        m_encPoints.removeFirst();
        m_diffPoints.removeFirst();
    }
    m_dirty = true;
    m_reportedProgress = s.progress;
    if (m_phase == Baseline) {
        if (s.state == 1 || s.state == 3) {
            uncertain("Calibration already running; no new start was sent.");
            return;
        }
        if (!stationary()) {
            finish("Not started: fresh stationary feedback and target readiness were not confirmed before start.");
            return;
        }
        m_phase = AwaitStart;
        m_phaseTime = now;
        if (command(SYS_CMD_ENCODER_CAL))
            status("Start sent; waiting for running telemetry...");
    } else if (m_phase == AwaitStart || m_phase == Running) {
        if (s.state == 1) {
            if (m_phase != Running) {
                m_phase = Running;
                m_phaseTime = now;
                status("Running d-axis alignment (firmware reports fixed 50%).");
            }
        } else if (m_phase == Running && s.state == 2) {
            finish("Encoder calibration completed. Motor remains stopped; Save and Enable are manual.");
            m_save->setEnabled(m_phase == Idle);
        } else if (m_phase == Running && s.state == 0) {
            finish("Calibration stopped (legacy 1-to-0 transition); success unconfirmed.");
        } else if (s.state >= 3) {
            uncertain("Nonlinear calibration telemetry received; zero-calibration outcome unknown.");
        }
    }
}

// ============================================================================
// UI refresh and rendering
// ============================================================================
void CalibrationPanel::tick()
{
    const auto now = m_clock.elapsed();
    m_start->setEnabled(m_connected && !locked() && m_node->count() && (!otaBusy || !otaBusy()));
    m_node->setEnabled(!active());
    m_stop->setEnabled(m_connected && m_stream);
    m_release->setEnabled(m_connected && m_phase == Uncertain);
    m_clearFault->setEnabled(m_connected && m_phase == Uncertain &&
                            m_feedback.contains(m_target) && m_feedback[m_target].value.state == 2);
    if (m_phase == Preparing) {
        auto it = m_feedback.constFind(m_target);
        if (stationary(m_phaseTime) && it != m_feedback.cend() && it->value.state == 0) {
            if (!command(SYS_CMD_ANGLE_STOP))
                return;
            m_focPoints.clear();
            m_encPoints.clear();
            m_diffPoints.clear();
            m_dirty = true;
            m_startTime = now;
            m_lastStream = -1;
            m_phase = Baseline;
            m_phaseTime = now;
            m_stream = true;
            if (command(SYS_CMD_ANGLE_START))
                status("Waiting for angle telemetry baseline...");
        } else if (now - m_phaseTime > 5000) {
            finish("Not started: stationary feedback was not confirmed.");
        }
    } else if ((m_phase == Baseline || m_phase == AwaitStart) && now - m_phaseTime > 3000) {
        uncertain("Start unconfirmed: no current-attempt running state. No automatic retry.");
    } else if (m_phase == Running && (now - m_lastStream > 1000 || now - m_phaseTime > 60000)) {
        uncertain("Calibration telemetry lost or timed out; interlock remains active.");
    }
    if (m_dirty)
        render();
}

void CalibrationPanel::render()
{
    m_dirty = false;
    m_progress->setValue(m_reportedProgress);
    m_foc->replace(m_focPoints);
    m_enc->replace(m_encPoints);
    m_diff->replace(m_diffPoints);
    if (m_focPoints.isEmpty())
        return;
    double lo = -3.2;
    double hi = 3.2;
    double peak = 0.0001;
    for (int i = 0; i < m_focPoints.size(); ++i) {
        lo = std::min(lo, std::min(m_focPoints[i].y(), m_encPoints[i].y()));
        hi = std::max(hi, std::max(m_focPoints[i].y(), m_encPoints[i].y()));
        peak = std::max(peak, std::abs(m_diffPoints[i].y()));
    }
    const double end = std::max(5.0, m_focPoints.last().x());
    m_timeAxis->setRange(std::max(0.0, end - 5.0), end);
    m_diffTimeAxis->setRange(std::max(0.0, end - 5.0), end);
    m_angleAxis->setRange(lo - 0.1, hi + 0.1);
    m_diffAxis->setRange(-peak * 1.2, peak * 1.2);
    m_values->setText(QString("FOC %1 rad | Encoder %2 rad | Difference %3 rad\nLast sample: %4 s")
                     .arg(m_focPoints.last().y(), 0, 'f', 4).arg(m_encPoints.last().y(), 0, 'f', 4)
                     .arg(m_diffPoints.last().y(), 0, 'f', 5).arg(m_focPoints.last().x(), 0, 'f', 3));
}
