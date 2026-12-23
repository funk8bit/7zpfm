#pragma once
#include <QEvent>
#include <QGuiApplication>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QScreen>
#include <QStyle>
#include <QTextDocument>
#include <QTextEdit>
#include <QtMath>
#include <memory>

// A message box's text whole, as GTK's question shows it (zpfAsk): wrapped at
// 60 average characters at most, a name too long for a line broken within it,
// and scrolling down where the screen leaves it less room. QMessageBox's own
// label breaks lines between words only, so a long name ran past its edge,
// and a long enough path made the box taller than the screen. The box's label
// keeps the text, hidden (QMessageBox::text, its Copy); this takes its place,
// taken again as the box shows (an informative text or a check box lays the
// box out anew), and a read-only text view in it shows the text, selectable
// with the mouse where the box's label is (the style's default, Help's).
// Qt's own box is shown, never the platform theme's: KDE's takes neither this
// text nor the box's default button, so that Enter in the delete question,
// whose default is No, deleted.
// Every message box passes here (the project's tests check it).
class ZpfBoxText : public QLabel {
public:
  explicit ZpfBoxText(QMessageBox *box) : QLabel(box), box_(box), view_(new QTextEdit(this)) {
    setObjectName(QStringLiteral("ZpfBoxText"));
    setTextFormat(Qt::PlainText);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    view_->setReadOnly(true);
    view_->setFrameShape(QFrame::NoFrame);
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    box->setOption(QMessageBox::Option::DontUseNativeDialog);
#else
    // Older Qt has this choice for the whole application only: made while any
    // box is there.
    if (!boxes_++)
      others_ = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
#endif
    box->installEventFilter(this);
    place();
  }
#if QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
  ~ZpfBoxText() override {
    if (!--boxes_)
      QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, others_);
  }
#endif
  bool hasHeightForWidth() const override { return true; }
  // Whole, unless the screen leaves less room than that: two thirds of its
  // height, the rest the box's buttons and frame's.
  int heightForWidth(int width) const override {
    return qMin(fullHeight(width), screen()->availableGeometry().height() * 2 / 3);
  }
  QSize minimumSizeHint() const override {
    const int width = qMin(qCeil(document(-1)->idealWidth()), fontMetrics().averageCharWidth() * 60);
    return {width, heightForWidth(width)};
  }
  QSize sizeHint() const override { return minimumSizeHint(); }
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched == box_ && event->type() == QEvent::Show)
      place();
    return false;
  }

protected:
  // The scroll bar only where the text does not fit: one the view kept from a
  // smaller size took width the text needs, and hid the line that then wrapped.
  void resizeEvent(QResizeEvent *) override {
    view_->setVerticalScrollBarPolicy(fullHeight(width()) > height() ? Qt::ScrollBarAsNeeded
                                                                     : Qt::ScrollBarAlwaysOff);
    view_->setGeometry(rect());
  }

private:
  // How the text lies: as the box's label aligns it, wrapped between words,
  // within one too long for a line.
  QTextOption lying() const {
    QTextOption option(QStyle::visualAlignment(layoutDirection(), alignment()) & Qt::AlignHorizontal_Mask);
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    return option;
  }
  int fullHeight(int width) const { return qCeil(document(width)->size().height()); }
  // The text laid out as the view lays it out at width. ponytail: made for
  // each measure; one box's text needs no cache.
  std::unique_ptr<QTextDocument> document(int width) const {
    auto made = std::make_unique<QTextDocument>();
    made->setDefaultFont(font());
    made->setDocumentMargin(0);
    made->setDefaultTextOption(lying());
    made->setPlainText(text());
    made->setTextWidth(width);
    return made;
  }
  // The label's text, alignment and selection into the view; this into the
  // label's place in the box's layout, unless there already. A box with no
  // such label shows its own.
  void place() {
    auto *grid = qobject_cast<QGridLayout *>(box_->layout());
    auto *label = box_->findChild<QLabel *>(QStringLiteral("qt_msgbox_label"));
    const int at = grid && label ? grid->indexOf(label) : -1;
    setVisible(at >= 0);
    if (at < 0)
      return;
    setText(label->text());
    setAlignment(label->alignment());
    const bool selectable = label->textInteractionFlags() & Qt::TextSelectableByMouse;
    view_->setTextInteractionFlags(selectable ? Qt::TextSelectableByMouse : Qt::NoTextInteraction);
    view_->setFocusPolicy(selectable ? Qt::ClickFocus : Qt::NoFocus);
    // In the box's colours: the view fills its background (a view that does
    // not shows what was drawn there before), as the box's.
    QPalette colours = view_->palette();
    colours.setColor(QPalette::Base, palette().color(QPalette::Window));
    colours.setColor(QPalette::Text, palette().color(foregroundRole()));
    view_->setPalette(colours);
    view_->setPlainText(text());
    view_->document()->setDocumentMargin(0);
    view_->document()->setDefaultTextOption(lying());
    label->hide();
    if (grid->indexOf(this) >= 0)
      return;
    int row = 0, column = 0, rows = 0, columns = 0;
    grid->getItemPosition(at, &row, &column, &rows, &columns);
    grid->addWidget(this, row, column, rows, columns);
  }
  QMessageBox *box_;
  QTextEdit *view_;
#if QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
  inline static int boxes_ = 0;
  inline static bool others_ = false;
#endif
};
inline void zpfBoxText(QMessageBox &box) {
  new ZpfBoxText(&box);
}

// A window's title shows its text as it is. Qt takes "[*]" in a title as the
// place of the window's modified flag and drops it, and shows "[*][*]" as
// "[*]"; titles hold names (an item's, an archive's), so every title passes
// here (the project's tests fail on one that does not). Laid out right
// to left, a title whose words are right to left but whose first letter is
// not (a name first, "a.txt : Comment", or "7-Zip: ...") begins with a
// right-to-left mark (U+200F), its leading left-to-right text in a
// left-to-right isolate (U+2066 ... U+2069): the title bar takes a line's
// direction from its first letter, as Pango does, and would lay it out left
// to right, and right to left the isolate keeps "7-Zip" from reading "Zip-7".
inline QString zpfWindowTitle(QString text) {
  text.replace(QStringLiteral("[*]"), QStringLiteral("[*][*]"));
  if (!QGuiApplication::isRightToLeft())
    return text;
  bool left = false;
  qsizetype end = 0; // after the leading left-to-right text's last letter or digit
  for (qsizetype i = 0; i < text.size(); ++i) {
    const QChar::Direction d = text.at(i).direction();
    if (d == QChar::DirR || d == QChar::DirAL)
      return left ? QChar(0x200f) + (QChar(0x2066) + text.left(end)) + QChar(0x2069) + text.mid(end) : text;
    left = left || d == QChar::DirL;
    if (d == QChar::DirL || d == QChar::DirEN || d == QChar::DirAN)
      end = i + 1;
  }
  return text;
}
inline void zpfSetWindowTitle(QWidget *window, const QString &text) {
  window->setWindowTitle(zpfWindowTitle(text));
}

// Message boxes show archive names, paths and comments, which are untrusted.
// These replace QMessageBox's static helpers, whose automatic text format
// renders anything that looks like markup as rich text.
inline QMessageBox::StandardButton zpfMessage(QMessageBox::Icon icon, QWidget *parent, const QString &title,
                                              const QString &text, QMessageBox::StandardButtons buttons,
                                              QMessageBox::StandardButton defaultButton) {
  QMessageBox box(icon, zpfWindowTitle(title), text, buttons, parent);
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.setDefaultButton(defaultButton);
  return static_cast<QMessageBox::StandardButton>(box.exec());
}
inline QMessageBox::StandardButton
zpfWarning(QWidget *parent, const QString &title, const QString &text,
           QMessageBox::StandardButtons buttons = QMessageBox::Ok,
           QMessageBox::StandardButton defaultButton = QMessageBox::NoButton) {
  return zpfMessage(QMessageBox::Warning, parent, title, text, buttons, defaultButton);
}
inline QMessageBox::StandardButton
zpfInformation(QWidget *parent, const QString &title, const QString &text,
               QMessageBox::StandardButtons buttons = QMessageBox::Ok,
               QMessageBox::StandardButton defaultButton = QMessageBox::NoButton) {
  return zpfMessage(QMessageBox::Information, parent, title, text, buttons, defaultButton);
}
inline QMessageBox::StandardButton
zpfCritical(QWidget *parent, const QString &title, const QString &text,
            QMessageBox::StandardButtons buttons = QMessageBox::Ok,
            QMessageBox::StandardButton defaultButton = QMessageBox::NoButton) {
  return zpfMessage(QMessageBox::Critical, parent, title, text, buttons, defaultButton);
}
inline QMessageBox::StandardButton zpfQuestion(
    QWidget *parent, const QString &title, const QString &text,
    QMessageBox::StandardButtons buttons = QMessageBox::StandardButtons(QMessageBox::Yes | QMessageBox::No),
    QMessageBox::StandardButton defaultButton = QMessageBox::NoButton) {
  return zpfMessage(QMessageBox::Question, parent, title, text, buttons, defaultButton);
}

// The built-in Help for a topic (contents, compress, extract, options,
// benchmark, temp), offline: upstream's local manual, which 7zpfm cannot ship
// (help.cpp).
void zpfShowHelp(QWidget *parent, const QString &topic = "contents");
