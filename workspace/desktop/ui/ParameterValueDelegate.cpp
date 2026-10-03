/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ParameterValueDelegate.hpp"
#include "../models/ParameterTableModel.hpp"
#include <QComboBox>
#include <QDoubleValidator>
#include <QLineEdit>
#include <QLocale>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <limits>

namespace aime::desktop {
ParameterValueDelegate::ParameterValueDelegate(ParameterEditModel &model, QObject *parent)
    : QStyledItemDelegate(parent), model_(model) {}

QWidget *ParameterValueDelegate::createEditor(QWidget *parent,
                                              const QStyleOptionViewItem &,
                                              const QModelIndex &index) const {
    const auto type = static_cast<TrackingParameterType>(
        index.data(ParameterTableModel::TypeRole).toInt());
    const auto name = index.data(ParameterTableModel::ParameterNameRole).toString().toStdString();
    if (!index.isValid() || index.data(ParameterTableModel::ReadOnlyRole).toBool() || !model_.beginEditing(name))
        return nullptr;
    const auto bindEditor = [this, &name](QWidget *editor) {
        QObject::connect(editor, &QObject::destroyed, &model_, [model = &model_, name] { model->endEditing(name); });
        return editor;
    };
    if (type == TrackingParameterType::Boolean) {
        auto *editor = new QComboBox(parent);
        editor->addItem(tr("关闭"), false);
        editor->addItem(tr("启用"), true);
        editor->setAccessibleName(index.data(Qt::AccessibleTextRole).toString());
        return bindEditor(editor);
    }
    auto *editor = new QLineEdit(parent);
    editor->setMaxLength(128);
    editor->setAccessibleName(index.data(Qt::AccessibleTextRole).toString());
    editor->setAccessibleDescription(index.data(Qt::ToolTipRole).toString());
    if (type == TrackingParameterType::Integer) {
        const QRegularExpression expression(QStringLiteral("^[+-]?[0-9]*$"));
        editor->setValidator(new QRegularExpressionValidator(expression, editor));
    } else {
        auto *validator = new QDoubleValidator(editor);
        validator->setLocale(QLocale::c());
        validator->setNotation(QDoubleValidator::ScientificNotation);
        validator->setDecimals(-1);
        const auto minimum = index.data(ParameterTableModel::MinimumRole);
        const auto maximum = index.data(ParameterTableModel::MaximumRole);
        const double low = minimum.isValid() ? minimum.toDouble() : -(std::numeric_limits<double>::max)();
        const double high = maximum.isValid() ? maximum.toDouble() : (std::numeric_limits<double>::max)();
        validator->setRange(low, high, -1);
        editor->setValidator(validator);
    }
    return bindEditor(editor);
}

void ParameterValueDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const {
    if (editor->property("aimeInitialized").toBool()) return;
    editor->setProperty("aimeInitialized", true);
    const auto type = static_cast<TrackingParameterType>(
        index.data(ParameterTableModel::TypeRole).toInt());
    const auto value = index.data(Qt::EditRole);
    if (type == TrackingParameterType::Boolean) {
        auto *combo = qobject_cast<QComboBox *>(editor);
        if (combo) combo->setCurrentIndex(value.toBool() ? 1 : 0);
        return;
    }
    auto *line = qobject_cast<QLineEdit *>(editor);
    if (!line) return;
    if (value.metaType().id() == QMetaType::QString) {
        line->setText(value.toString());
    } else if (type == TrackingParameterType::Integer) {
        line->setText(QString::number(value.toLongLong()));
    } else {
        const auto name = index.data(ParameterTableModel::ParameterNameRole).toString().toStdString();
        line->setText(model_.valueText(name, value.toDouble()));
    }
    line->selectAll();
}

void ParameterValueDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                          const QModelIndex &index) const {
    const auto type = static_cast<TrackingParameterType>(
        index.data(ParameterTableModel::TypeRole).toInt());
    if (type == TrackingParameterType::Boolean) {
        const auto *combo = qobject_cast<QComboBox *>(editor);
        if (combo) model->setData(index, combo->currentData().toBool(), Qt::EditRole);
        return;
    }
    const auto *line = qobject_cast<QLineEdit *>(editor);
    if (line)
        model->setData(index, line->text(), Qt::EditRole);
}

void ParameterValueDelegate::updateEditorGeometry(QWidget *editor,
                                                  const QStyleOptionViewItem &option,
                                                  const QModelIndex &) const {
    editor->setGeometry(option.rect);
}
}
