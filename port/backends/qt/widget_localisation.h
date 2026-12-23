#pragma once
#include "localisation.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QEvent>
#include <QLibraryInfo>
#include <QProxyStyle>
#include <QPushButton>
#include <QSplitter>
#include <QVersionNumber>

// The style with its mnemonics' underlines hidden (ZpfWidgetLocalisation).
class ZpfHiddenMnemonics final : public QProxyStyle {
public:
  using QProxyStyle::QProxyStyle;
  int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                QStyleHintReturn *data) const override {
    return hint == SH_UnderlineShortcut ? 0 : QProxyStyle::styleHint(hint, option, widget, data);
  }
};

// KDE platform themes can supply button captions outside QTranslator. Apply
// our own standard-button captions before layout/display, retaining the native
// roles, default/escape behavior and styling. Custom action buttons are untouched.
// Right to left, each widget a horizontal splitter (the panels', the folder
// chooser's) places is moved a pixel left, where its mirror image lies.
// Right to left before Qt 6.11, mnemonics' underlines are hidden.
class ZpfWidgetLocalisation final : public QObject, public ZpfLocalisation {
  bool eventFilter(QObject *object, QEvent *event) override {
    // ponytail: Qt's QSplitter mirrors its widgets one pixel too far right
    // (QSplitterPrivate::setGeo moves each one's inclusive right edge to
    // contents.width() - left), though not its handles: the rightmost widget
    // loses its last pixel column past the splitter's edge, and each other
    // one's lies under the handle at its right. Each place the splitter gives
    // a widget is taken a pixel left; the one taken is kept, so the move it
    // makes is not taken again. Drop it once Qt mirrors a widget to
    // contents.width() - 1 - left.
    if (event->type() == QEvent::Move || event->type() == QEvent::Resize) {
      auto *widget = qobject_cast<QWidget *>(object);
      auto *splitter = widget ? qobject_cast<QSplitter *>(widget->parentWidget()) : nullptr;
      if (splitter && !qobject_cast<QSplitterHandle *>(widget) && splitter->orientation() == Qt::Horizontal &&
          splitter->isRightToLeft() && widget->geometry() != widget->property("zpfMirrored").toRect()) {
        const QRect mirrored = widget->geometry().translated(-1, 0);
        widget->setProperty("zpfMirrored", mirrored);
        widget->setGeometry(mirrored);
      }
    }
    if (event->type() == QEvent::Polish || event->type() == QEvent::Show) {
      if (auto *box = qobject_cast<QDialogButtonBox *>(object)) {
        const struct {
          QDialogButtonBox::StandardButton role;
          const char *caption;
        } buttons[] = {
            {QDialogButtonBox::Ok, QT_TRANSLATE_NOOP("7zpfm", "OK")},
            {QDialogButtonBox::Cancel, QT_TRANSLATE_NOOP("7zpfm", "Cancel")},
            {QDialogButtonBox::Close, QT_TRANSLATE_NOOP("7zpfm", "&Close")},
            {QDialogButtonBox::Apply, QT_TRANSLATE_NOOP("7zpfm", "Apply")},
            {QDialogButtonBox::Help, QT_TRANSLATE_NOOP("7zpfm", "&Help")},
            {QDialogButtonBox::Open, QT_TRANSLATE_NOOP("7zpfm", "&Open")},
            {QDialogButtonBox::Yes, QT_TRANSLATE_NOOP("7zpfm", "&Yes")},
            {QDialogButtonBox::No, QT_TRANSLATE_NOOP("7zpfm", "&No")},
            {QDialogButtonBox::YesToAll, QT_TRANSLATE_NOOP("7zpfm", "Yes to &All")},
            {QDialogButtonBox::NoToAll, QT_TRANSLATE_NOOP("7zpfm", "No to A&ll")},
        };
        for (const auto &item : buttons)
          if (auto *button = box->button(item.role))
            button->setText(zpfTr(item.caption));
      }
    }
    return QObject::eventFilter(object, event);
  }

public:
  ZpfWidgetLocalisation() { QCoreApplication::instance()->installEventFilter(this); }
  using ZpfLocalisation::load;
  // ZpfLocalisation::load, then, right to left, the underlines.
  // ponytail: Qt 6.2.4 shapes an underlined mnemonic's letter apart from the
  // letters it joins ("إلغاء" drawn with its first letter alone), where 6.11
  // shapes them whole; before 6.11 the style hides the underlines right to
  // left, as Windows hides them until Alt is pressed, the keys still acting.
  // Lower the version once one between is seen to shape them whole.
  bool load(int64_t settingResult, const QByteArray &setting, const QString &directory = QString(),
            const QString &frameworkDirectory = QString()) {
    const bool loaded = ZpfLocalisation::load(settingResult, setting, directory, frameworkDirectory);
    static bool hidden = false;
    if (!hidden && qobject_cast<QApplication *>(QCoreApplication::instance()) &&
        QGuiApplication::isRightToLeft() && QLibraryInfo::version() < QVersionNumber(6, 11)) {
      hidden = true;
      QApplication::setStyle(new ZpfHiddenMnemonics(QApplication::style()->name()));
    }
    return loaded;
  }
};
