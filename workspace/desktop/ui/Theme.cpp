/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "Theme.hpp"
#include <QApplication>
#include <QAbstractButton>
#include <QAccessibilityHints>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLayout>
#include <QPalette>
#include <QPainter>
#include <QProxyStyle>
#include <QStyle>
#include <QStyleOption>
#include <QStyleHints>
#include <QStyleFactory>
#include <QTableView>
#include <QVariant>
#include <QDebug>
#include <algorithm>
#include <stdexcept>
#include <windows.h>

namespace aime::desktop {
namespace {
class CheckBoxStyle final : public QProxyStyle {
public:
    explicit CheckBoxStyle(QStyle *base) : QProxyStyle(base) {}
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option,
                       QPainter *painter, const QWidget *widget) const override {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        if (element != PE_IndicatorCheckBox) return;
        painter->save();
        const auto group = option->state.testFlag(State_Enabled) ? QPalette::Active : QPalette::Disabled;
        painter->setPen(QPen(option->palette.color(group, QPalette::ButtonText), 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
    }
};
QString withoutStatusIcon(QString text) {
    for (const auto &icon : {QStringLiteral("✓ "), QStringLiteral("⚠ "), QStringLiteral("✕ "), QStringLiteral("⌛ ")})
        if (text.startsWith(icon)) { text.remove(0, icon.size()); break; }
    return text;
}
QFont bodyFont() {
    auto font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    font.setFamilies({QStringLiteral("Segoe UI Variable"), QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei UI")});
    font.setPointSizeF((std::max)(12.0, font.pointSizeF() * 12.0 / 9.0));
    return font;
}
}
bool systemHighContrast() {
    return QGuiApplication::styleHints()->accessibility()->contrastPreference() == Qt::ContrastPreference::HighContrast;
}

void applyTheme(QApplication &app, bool systemTheme) {
    const bool dark = app.property("aimeDarkTheme").toBool();
    if (systemTheme) {
        if (!app.property("aimeNativeStyle").isValid()) return;
        if (dark) {
            auto *native = QStyleFactory::create(app.property("aimeNativeStyle").toString());
            if (!native) throw std::runtime_error("Qt native style is unavailable");
            app.setProperty("aimeDarkTheme", false);
            app.setStyleSheet({});
            app.setStyle(native);
        }
        auto palette = app.property("aimeNativePalette").value<QPalette>();
        if (systemHighContrast()) {
            const auto color = [](int role) {
                const auto value = GetSysColor(role);
                return QColor(GetRValue(value), GetGValue(value), GetBValue(value));
            };
            for (const auto role : {QPalette::Window, QPalette::Button, QPalette::ToolTipBase}) palette.setColor(role, color(COLOR_BTNFACE));
            for (const auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::ToolTipText}) palette.setColor(role, color(COLOR_BTNTEXT));
            palette.setColor(QPalette::Base, color(COLOR_WINDOW));
            palette.setColor(QPalette::AlternateBase, color(COLOR_WINDOW));
            palette.setColor(QPalette::Text, color(COLOR_WINDOWTEXT));
            palette.setColor(QPalette::Highlight, color(COLOR_HIGHLIGHT));
            palette.setColor(QPalette::HighlightedText, color(COLOR_HIGHLIGHTTEXT));
            palette.setColor(QPalette::Link, color(COLOR_HOTLIGHT));
            palette.setColor(QPalette::Disabled, QPalette::Text, color(COLOR_GRAYTEXT));
            palette.setColor(QPalette::Disabled, QPalette::ButtonText, color(COLOR_GRAYTEXT));
        }
        app.setPalette(palette);
        for (auto *widget : QApplication::allWidgets()) widget->setPalette(QPalette{});
        app.setFont(QFontDatabase::systemFont(QFontDatabase::GeneralFont));
        return;
    }
    if (dark) { app.setFont(bodyFont()); return; }
    if (!app.property("aimeNativeStyle").isValid()) {
        app.setProperty("aimeNativeStyle", app.style()->objectName());
        app.setProperty("aimeNativePalette", app.palette());
    }
    auto *style = QStyleFactory::create(QStringLiteral("Fusion"));
    if (!style)
        throw std::runtime_error("Qt Fusion style is unavailable");
    app.setStyle(new CheckBoxStyle(style));
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#101214"));
    palette.setColor(QPalette::WindowText, QColor("#F2F4F7"));
    palette.setColor(QPalette::Base, QColor("#20242A"));
    palette.setColor(QPalette::AlternateBase, QColor("#181B1F"));
    palette.setColor(QPalette::Text, QColor("#F2F4F7"));
    palette.setColor(QPalette::Button, QColor("#20242A"));
    palette.setColor(QPalette::ButtonText, QColor("#F2F4F7"));
    palette.setColor(QPalette::Highlight, QColor("#91B5FF"));
    palette.setColor(QPalette::HighlightedText, QColor("#101214"));
    palette.setColor(QPalette::ToolTipBase, QColor("#20242A"));
    palette.setColor(QPalette::ToolTipText, QColor("#F2F4F7"));
    palette.setColor(QPalette::PlaceholderText, QColor("#ABB3BF"));
    palette.setColor(QPalette::Link, QColor("#91B5FF"));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#7A8492"));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#7A8492"));
    app.setPalette(palette);
    app.setFont(bodyFont());
    QFile sheet(QStringLiteral(":/aime/resources/theme.qss"));
    if (!sheet.open(QIODevice::ReadOnly))
        throw std::runtime_error("Desktop theme resource is unavailable");
    app.setStyleSheet(QString::fromUtf8(sheet.readAll()));
    app.setProperty("aimeDarkTheme", true);
}

void applyTypography(QWidget &root) {
    const auto body = root.font();
    if (auto *console = root.findChild<QWidget *>(QStringLiteral("logView"))) {
        auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        font.setPointSizeF(body.pointSizeF()); console->setFont(font);
    }
    const auto scaled = [&body](double ratio, QFont::Weight weight = QFont::Normal) {
        auto font = body;
        font.setPointSizeF(body.pointSizeF() * ratio);
        font.setWeight(weight);
        return font;
    };
    for (auto *group : root.findChildren<QGroupBox *>()) {
        group->setFont(scaled(13.0 / 12.0, QFont::DemiBold));
        for (auto *child : group->findChildren<QWidget *>(QString{}, Qt::FindDirectChildrenOnly)) child->setFont(body);
        if (auto *layout = group->layout()) {
            const auto margins = layout->contentsMargins();
            layout->setContentsMargins(margins.left(), (std::max)(20, group->fontMetrics().height() + 6),
                margins.right(), margins.bottom());
        }
    }
    for (auto *label : root.findChildren<QLabel *>()) {
        if (label->objectName() == QStringLiteral("metricValue")) label->setFont((label->property("metricUnavailable").toBool() || label->property("metricDetail").toBool())
            ? scaled(1.0) : scaled(20.0 / 12.0, QFont::DemiBold));
        else if (label->property("role").toString() == QStringLiteral("pageTitle")) label->setFont(scaled(1.25, QFont::DemiBold));
        else if (label->objectName() == QStringLiteral("windowTitleLabel")) label->setFont(scaled(1.25, QFont::DemiBold));
        else label->setFont(label->property("role").toString() == QStringLiteral("secondary")
            && label->property("severity").toString() != QStringLiteral("error") ? scaled(10.5 / 12.0) : body);
    }
    for (auto *button : root.findChildren<QAbstractButton *>()) {
        if (!button->property("aimeBaseMinimumHeight").isValid())
            button->setProperty("aimeBaseMinimumHeight", (std::max)(32, button->minimumHeight()));
        button->setMinimumHeight((std::max)(button->property("aimeBaseMinimumHeight").toInt(), button->fontMetrics().height() + 12));
    }
    for (auto *table : root.findChildren<QTableView *>())
        table->verticalHeader()->setDefaultSectionSize((std::max)(32, table->fontMetrics().height() + 12));
}
void setStatusText(QLabel *label, const QString &text) {
    const auto current = label->text();
    if (current != text && (!label->property("severity").isValid() || withoutStatusIcon(current) != text))
        label->setText(text);
}
void statusProperties(QLabel *label, const QString &severity, bool pending, bool dirty) {
    auto text = withoutStatusIcon(label->text());
    if (!text.isEmpty()) {
        const auto icon = pending ? QStringLiteral("⌛ ") : severity == QStringLiteral("success") ? QStringLiteral("✓ ")
            : severity == QStringLiteral("warning") ? QStringLiteral("⚠ ") : severity == QStringLiteral("error") ? QStringLiteral("✕ ") : QString{};
        text.prepend(icon);
    }
    if (label->text() != text) label->setText(text);
    if (label->accessibleDescription() != text) label->setAccessibleDescription(text);
    if (label->property("severity").toString() == severity && label->property("pending").toBool() == pending
            && label->property("dirty").toBool() == dirty) return;
    label->setProperty("severity", severity); label->setProperty("pending", pending); label->setProperty("dirty", dirty);
    auto font = label->window()->font();
    if (severity != QStringLiteral("error") && label->property("role").toString() == QStringLiteral("secondary"))
        font.setPointSizeF(font.pointSizeF() * 10.5 / 12.0);
    label->setFont(font);
    label->style()->unpolish(label); label->style()->polish(label); label->update();
}
}
