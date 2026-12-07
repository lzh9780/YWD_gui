#pragma once

#include <QtCharts/QChart>
#include <QtCharts/QLegend>
#include <QtCharts/QValueAxis>
#include <QBrush>
#include <QColor>
#include <QMargins>

// Shared appearance for motor-feedback and calibration charts.
namespace YwdChartStyle {

inline void applyChart(QtCharts::QChart *chart)
{
    chart->setAnimationOptions(QtCharts::QChart::NoAnimation);
    chart->legend()->setVisible(true);
    chart->legend()->setAlignment(Qt::AlignTop);
    chart->legend()->setBackgroundVisible(false);
    chart->legend()->setLabelColor(QColor("#dddddd"));
    chart->setBackgroundBrush(QBrush(QColor("#232323")));
    chart->setPlotAreaBackgroundBrush(QBrush(QColor("#1b1b1b")));
    chart->setPlotAreaBackgroundVisible(true);
    chart->setTitleBrush(QBrush(QColor("#cccccc")));
    chart->setMargins(QMargins(0, 0, 0, 0));
    chart->setContentsMargins(-8, -8, -8, -8);
}

inline void applyAxis(QtCharts::QValueAxis *axis)
{
    axis->setLabelsColor(QColor("#cccccc"));
    axis->setTitleBrush(QBrush(QColor("#cccccc")));
    axis->setGridLineColor(QColor("#3a3a3a"));
    axis->setLinePenColor(QColor("#666666"));
}

} // namespace YwdChartStyle
