#include "mainwindow.h"
#include <QApplication>
#include <QRegularExpression>
#include <iostream>
#include <stdexcept>

static void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    try {
        MainWindow window;
        auto *log = window.findChild<QTextEdit *>();
        QCheckBox *raw = nullptr;
        for (auto *box : window.findChildren<QCheckBox *>())
            if (box->text() == "Show Raw Data") raw = box;
        require(log && raw, "Raw logging controls exist");
        auto receive = [&](const CanFdFrame &frame, bool enabled) {
            raw->setChecked(enabled); log->clear();
            require(QMetaObject::invokeMethod(&window, "onFrameReceived", Qt::DirectConnection,
                        Q_ARG(CanFdFrame, frame)), "Dispatch frame through real receive handler");
            const QString text = log->toPlainText();
            const int dumps = text.count(QRegularExpression("RX  ID=0X"));
            require(dumps == (enabled ? 1 : 0), "Each RX logged exactly once only when enabled");
            if (enabled) require(text.contains(QString("ID=0X%1").arg(frame.id, 3, 16, QChar('0')).toUpper()), "Raw dump contains original ID");
        };
        // Valid single feedback, then aggregate feedback.
        CanFdFrame feedback{}; feedback.id = 0x601; feedback.is_fd = true;
        feedback.len = 16; feedback.data[0] = 1; feedback.data[3] = 1;
        receive(feedback, true); receive(feedback, false);
        feedback.len = 48; feedback.data[0] = 3; feedback.data[16] = 2; feedback.data[29] = 3;
        receive(feedback, true); receive(feedback, false);
        // Valid angle telemetry takes an early-return route.
        CanFdFrame angle{}; angle.id = 0x781; angle.is_fd = true;
        angle.len = 12; angle.data[0] = SYS_CMD_ANGLE_START;
        receive(angle, true); receive(angle, false);
        // Register response, unknown frame, and malformed feedback remain visible.
        CanFdFrame param{}; param.id = 0x681; param.is_fd = true;
        receive(param, true); receive(param, false);
        auto unknown = param; unknown.id = 0x700;
        receive(unknown, true); receive(unknown, false);
        auto malformed = feedback; malformed.len = 2;
        receive(malformed, true); receive(malformed, false);
        // Driver metadata must never cause the raw formatter to read past data[64].
        malformed.len = 65; receive(malformed, true);
        // Opening OTA installs the consumer that previously bypassed raw logging.
        require(QMetaObject::invokeMethod(&window, "onOpenOtaWindow", Qt::DirectConnection), "Open OTA consumer");
        auto *ota = window.findChild<OtaWindow *>();
        require(ota, "OTA window created");
        CanFdFrame uplink{}; uplink.id = 0x08000000 | ota->targetNode();
        uplink.is_fd = true; uplink.is_ext_id = true; uplink.len = 2;
        require(ota->handleFrame(uplink), "OTA consumer accepts test uplink");
        receive(uplink, true); receive(uplink, false);
        std::cout << "Raw receive logging checks passed\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
