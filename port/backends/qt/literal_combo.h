#pragma once
#include <QComboBox>
#include <QGuiApplication>
#include <QLabel>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QStyleOptionComboBox>
#include <QStyleOptionViewItem>

// Literal values (numbers, sizes, dates, paths) in a stable LTR paragraph
// inside an RTL cell: the painted text alone is isolated; item text and data
// stay unchanged.
class ZpfLiteralDelegate : public QStyledItemDelegate {
public:
  explicit ZpfLiteralDelegate(QObject *parent) : QStyledItemDelegate(parent) {}
  static QString isolatedText(const QString &text) {
    return QGuiApplication::isRightToLeft() && !text.isEmpty() ? QChar(0x2066) + text + QChar(0x2069) : text;
  }
  void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    option->text = isolatedText(option->text);
  }
};

// Qt styles can use the application's paragraph direction when drawing a
// noneditable combo, even with an explicit LTR widget direction. Isolate the
// painted value so "*  32 MB" keeps its order. Item text/data stays unchanged.
class ZpfLiteralComboBox : public QComboBox {
protected:
  void paintEvent(QPaintEvent *) override {
    QStyleOptionComboBox option;
    initStyleOption(&option);
    option.currentText = ZpfLiteralDelegate::isolatedText(option.currentText);
    QStylePainter painter(this);
    painter.drawComplexControl(QStyle::CC_ComboBox, option);
    painter.drawControl(QStyle::CE_ComboBoxLabel, option);
  }

public:
  explicit ZpfLiteralComboBox(QWidget *parent = nullptr) : QComboBox(parent) {
    setLayoutDirection(Qt::LeftToRight);
    setItemDelegate(new ZpfLiteralDelegate(this));
  }
};

// A plain-text label of names and paths (a dialog's information) on one LTR
// paragraph base at the left, as AppKit's nativeLiteralField: QLabel takes a
// plain text's direction from its first strong letter, so a first line in
// Arabic put each path's leading '/' at its right end. Painted only: text()
// stays as set. Frameless, without margin or indent.
class ZpfLiteralLabel : public QLabel {
protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    style()->drawItemText(&painter, contentsRect(),
                          int(alignment() & ~Qt::AlignHorizontal_Mask) | Qt::AlignLeft | Qt::AlignAbsolute |
                              Qt::TextForceLeftToRight,
                          palette(), isEnabled(), text(), foregroundRole());
  }

public:
  explicit ZpfLiteralLabel(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent) {
    setTextFormat(Qt::PlainText);
  }
};
