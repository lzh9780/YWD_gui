#include "calibration_panel.h"
#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <limits>

static void require(bool ok, const char *msg) { if (!ok) throw std::runtime_error(msg); }
static void wait(int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); }
static QPushButton *button(CalibrationPanel &panel, const QString &text) {
    for (auto *b : panel.findChildren<QPushButton *>()) if (b->text().startsWith(text)) return b;
    throw std::runtime_error("Button not found");
}
static FeedbackFrame feedback(uint8_t state = 0) {
    FeedbackFrame f{}; f.motor_id = 17; f.state = state; return f;
}
static CalibrationTelemetry sample(uint8_t state) { return {17, 3.1f, -3.1f, state, uint8_t(state == 1 ? 50 : 0), 0}; }

static void protocol() {
    YwdProtocol proto;
    for (uint8_t cmd : {SYS_CMD_ENCODER_CAL, SYS_CMD_ANGLE_START, SYS_CMD_ANGLE_STOP}) {
        auto f = proto.encodeSystemCmd(17, cmd);
        require(f.id == 0x411 && f.len == 1 && f.data[0] == cmd && f.is_fd && f.brs && !f.is_ext_id, "Command encoding");
    }
    CanFdFrame f{}; f.id = 0x791; f.is_fd = true; f.len = 12; f.data[0] = 0x25;
    // Explicit little-endian IEEE-754: 1.0, -2.0.
    f.data[3] = 0x80; f.data[4] = 0x3f; f.data[8] = 0xc0;
    f.data[9] = 1; f.data[10] = 50;
    CalibrationTelemetry s{};
    require(proto.decodeCalibrationTelemetry(f, s) && s.node == 17 && s.focAngle == 1 && s.encoderAngle == -2, "Telemetry decoding");
    for (int state = 0; state <= 5; ++state) {
        f.data[9] = state; f.data[11] = 8;
        require(proto.decodeCalibrationTelemetry(f, s) && s.error == 8, "Shared calibration states");
    }
    f.len = 11; require(!proto.decodeCalibrationTelemetry(f, s), "Reject short frame"); f.len = 12;
    f.is_ext_id = true; require(!proto.decodeCalibrationTelemetry(f, s), "OTA separation"); f.is_ext_id = false;
    f.data[0] = 1; require(!proto.decodeCalibrationTelemetry(f, s), "Vendor subtype separation"); f.data[0] = 0x25;
    f.data[9] = 6; require(!proto.decodeCalibrationTelemetry(f, s), "Reject unknown state"); f.data[9] = 0;
    f.data[1] = 0; f.data[2] = 0; f.data[3] = 0x80; f.data[4] = 0x7f;
    require(!proto.decodeCalibrationTelemetry(f, s), "Reject nonfinite angle");
}

static void session(int ending) {
    CalibrationPanel panel;
    QVector<uint8_t> sent;
    panel.sendCommand = [&](uint8_t node, uint8_t cmd) { require(node == 17, "Mapped node"); sent.append(cmd); return true; };
    panel.setNodes({17}); panel.setConnected(true); wait(60);
    button(panel, "Start Encoder")->click(); require(panel.locked(), "Lock before starting");
    wait(5); panel.feedback(feedback()); wait(65);
    require(sent == QVector<uint8_t>({2, 0x26, 0x25}), "Disable, stop old stream, open baseline");
    panel.telemetry(sample(2)); // stale completed state is only a baseline
    require(sent.last() == 0x23 && panel.active(), "Baseline precedes start; stale completion ignored");
    panel.telemetry(sample(2)); require(panel.active(), "Completion requires current running evidence");
    panel.telemetry(sample(1));
    if (ending == 2 || ending == 0) {
        panel.telemetry(sample(ending));
        require(!panel.active() && sent.last() == 0x26, "Completion/legacy stop closes stream");
        require(button(panel, "Save Parameters")->isEnabled() == (ending == 2), "Save offered only on explicit completion");
    } else if (ending == 10) {
        panel.feedback(feedback(2));
        panel.telemetry(sample(1)); panel.telemetry(sample(2));
        require(panel.active() && panel.locked(), "Fault cannot be overwritten by telemetry");
        wait(5); panel.feedback(feedback(2)); wait(60);
        button(panel, "Clear Fault After")->click();
        require(sent.last() == 4 && panel.locked(), "Fault recovery keeps interlock until disabled feedback");
        wait(5); panel.feedback(feedback()); wait(60);
        button(panel, "Release Interlock")->click();
        require(!panel.locked(), "Fault recovery from fresh disabled feedback");
    } else {
        panel.stopMonitoring(); require(panel.locked() && sent.last() == 0x26, "Stop monitoring is not abort");
        wait(60);
        button(panel, "Release Interlock")->click();
        require(panel.locked(), "Pre-stop feedback cannot release the interlock");
        wait(5); panel.feedback(feedback());
        wait(60);
        button(panel, "Release Interlock")->click(); require(!panel.locked(), "Manual recovery needs disabled stationary feedback");
    }
}

static void watchdogs() {
    CalibrationPanel panel;
    QVector<uint8_t> sent;
    panel.sendCommand = [&](uint8_t, uint8_t cmd) { sent.append(cmd); return true; };
    panel.setNodes({17}); panel.setConnected(true); wait(60);
    button(panel, "Start Encoder")->click(); wait(5);
    auto moving = feedback(); moving.velocity = 0.2f;
    panel.feedback(moving); wait(60);
    require(sent == QVector<uint8_t>({2}), "Moving axis prevents start");
    panel.feedback(feedback()); wait(60);
    panel.telemetry(sample(0)); panel.telemetry(sample(1)); wait(1150);
    require(panel.locked() && panel.active() && sent.count(0x23) == 1, "Telemetry-loss watchdog retains interlock without retry");
    panel.setConnected(false);
    require(panel.locked(), "Disconnect retains uncertain session");

    CalibrationPanel failed;
    failed.sendCommand = [](uint8_t, uint8_t) { return false; };
    failed.setNodes({17}); failed.setConnected(true); wait(60);
    button(failed, "Start Encoder")->click();
    require(failed.locked(), "Transmission failure retains interlock");
}

static void preflightFaults() {
    for (int scenario = 0; scenario < 3; ++scenario) {
        CalibrationPanel panel;
        QVector<uint8_t> sent;
        QString lastMessage;
        QObject::connect(&panel, &CalibrationPanel::message, [&](const QString &text) { lastMessage = text; });
        panel.sendCommand = [&](uint8_t, uint8_t cmd) { sent.append(cmd); return true; };
        panel.setNodes({17}); panel.setConnected(true); wait(60);
        button(panel, "Start Encoder")->click();
        if (scenario == 2) {
            wait(5); panel.feedback(feedback()); wait(60); // baseline stream, before 0x23
        }
        auto fault = feedback(scenario == 1 ? 0 : 2);
        fault.fault = 6;
        panel.feedback(fault);
        require(!panel.active() && !panel.locked(), "Pre-start fault returns to normal fault recovery");
        require(!sent.contains(0x23), "Preflight fault never sends calibration start");
        require(lastMessage.contains("Not started") && lastMessage.contains("fault=0x06"), "Fault diagnostics include actual code");
        if (scenario == 2) require(sent.last() == 0x26, "Pre-start fault closes baseline stream");
    }
}

static void siblingWatchdogFault() {
    // Reproduce node 0x02 selected while node 0x01 reports CommLost.
    // Also verify that moving/enabled siblings and stale feedback still block.
    for (int scenario = 0; scenario < 4; ++scenario) {
        CalibrationPanel panel;
        QVector<QPair<uint8_t, uint8_t>> sent;
        bool stopped = false;
        panel.stopMotion = [&] { stopped = true; };
        panel.sendCommand = [&](uint8_t node, uint8_t cmd) {
            require(stopped, "Periodic senders stop before preparation commands");
            sent.append(qMakePair(node, cmd)); return true;
        };
        panel.setNodes({1, 2}); panel.setConnected(true);
        panel.findChild<QComboBox *>()->setCurrentIndex(1);
        auto sibling = feedback(2); sibling.motor_id = 1; sibling.fault = 6;
        if (scenario == 3) panel.feedback(sibling); // before the disable: insufficient evidence
        wait(60); button(panel, "Start Encoder")->click();
        require(sent == QVector<QPair<uint8_t, uint8_t>>({{1, 2}, {2, 2}}),
                "Disable every discovered axis after stopping global senders");
        wait(5);
        auto target = feedback(); target.motor_id = 2;
        panel.feedback(target);
        if (scenario == 1) sibling.velocity = 0.2f;
        if (scenario == 2) { sibling.state = 1; sibling.fault = 0; }
        if (scenario != 3) panel.feedback(sibling);
        wait(65);
        if (scenario != 0) {
            require(sent.size() == 2 && panel.active(), "Moving/enabled/stale sibling feedback prevents start");
            continue;
        }
        require(panel.active() && sent.last() == qMakePair(uint8_t(2), uint8_t(0x25)),
                "Stationary sibling CommLost fault allows target baseline");
        // Sibling faults must not end either preparation or calibration.
        panel.feedback(sibling);
        auto stream = sample(0); stream.node = 2;
        panel.telemetry(stream);
        require(sent.last() == qMakePair(uint8_t(2), uint8_t(0x23)), "Start goes only to selected node 0x02");
        stream.state = 1; panel.telemetry(stream);
        panel.feedback(sibling);
        require(panel.active(), "Sibling fault does not interrupt target calibration");
        stream.state = 2; panel.telemetry(stream);
        require(!panel.locked(), "Sibling latched fault does not retain target interlock");
        for (auto cmd : sent)
            require(cmd.second != SYS_CMD_CLEAR_FAULT, "Sibling faults are never cleared automatically");
    }
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    try {
        protocol(); session(2); session(0); session(10); session(11); watchdogs(); preflightFaults(); siblingWatchdogFault();
        CalibrationPanel panel;
        panel.feedback(feedback(3)); require(panel.locked(), "External calibration interlock");
        panel.feedback(feedback()); require(!panel.locked(), "External calibration clears from feedback");
        std::cout << "Calibration protocol and session checks passed\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
