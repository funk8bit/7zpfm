#include "localisation.h"
#include "engine_text.h"
/* panel.cpp — per-panel chrome over the seam-backed view.
 *
 * The path box shows model_->addressText(); what is typed into it, or picked from its
 * list, opens through the model as upstream binds a panel to a path (panel.h rule 1). */
#include "panel.h"
#include "commands/zpfm_command_gate.h"
#include "file_clipboard.h"

#include <QComboBox>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSet>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QToolBar>
#include <QVBoxLayout>

#include "engine_error.h"
#include "folder_model.h"
#include "folder_view.h"
#include "native_display.h"
#include "plain_message.h"
#include <QFileInfo>
#include <functional>
#include <limits>

namespace {
// Upstream's path box (a ComboBoxEx): its list is worked out each time it drops
// down (CBN_DROPDOWN).
class ZpfAddressBox final : public QComboBox {
public:
  using QComboBox::QComboBox;
  std::function<void()> dropping;
  void showPopup() override {
    if (dropping)
      dropping();
    QComboBox::showPopup();
  }
};
// The keys upstream's window takes in the path box too, as the core's table
// marks them (ZPF_KEY_ROW_PATH_BOX: its accelerators, the box's own, the
// system's Alt+F4 and 7zpfm's Ctrl+L), and menu mnemonics (Alt with a
// letter). The box keeps every other key, so no other command runs from it.
bool windowKey(const QKeyEvent *key) {
  if ((key->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier && key->key() >= Qt::Key_A &&
      key->key() <= Qt::Key_Z)
    return true;
  ZpfKeyRow row{};
  return zpfKeyRow(key, &row) && (row.flags & ZPF_KEY_ROW_PATH_BOX);
}
// Each entry of the list one indent deeper than the one above, as upstream's.
class ZpfIndentDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
    QStyleOptionViewItem indented(option);
    indented.rect.adjust(step(option, index), 0, 0, 0);
    QStyledItemDelegate::paint(painter, indented, index);
  }
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
    return QStyledItemDelegate::sizeHint(option, index) + QSize(step(option, index), 0);
  }

private:
  static int step(const QStyleOptionViewItem &option, const QModelIndex &index) {
    return index.data(ZpfPanel::kAddressIndentRole).toInt() * 2 * option.fontMetrics.averageCharWidth();
  }
};
QIcon addressIcon(int64_t kind, const QString &text) {
  QStyle *style = QApplication::style();
  switch (kind) {
  case ZPF_ADDRESS_DOCUMENTS:
    return QIcon::fromTheme("folder-documents", style->standardIcon(QStyle::SP_DirIcon));
  case ZPF_ADDRESS_VOLUMES:
    return QIcon::fromTheme("computer", style->standardIcon(QStyle::SP_ComputerIcon));
  case ZPF_ADDRESS_VOLUME:
    return QIcon::fromTheme("drive-harddisk", style->standardIcon(QStyle::SP_DriveHDIcon));
  default:
    return zpfFileIcon(text, kind != ZPF_ADDRESS_ARCHIVE, true);
  }
}
} // namespace

ZpfPanel::ZpfPanel(QWidget *parent)
    : QWidget(parent), up_(nullptr), address_(nullptr), view_(nullptr), model_(nullptr) {
  QWidget *header = new QWidget(this);
  header->setObjectName(QStringLiteral("panelHeader"));
  toolbar_ = new QToolBar(header);
  toolbar_->setObjectName(QStringLiteral("panelToolbar"));
  toolbar_->setMovable(false);
  toolbar_->setFloatable(false);
  toolbar_->setContextMenuPolicy(Qt::PreventContextMenu);
  toolbar_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  up_ = new QToolButton(toolbar_);
  up_->setObjectName(QStringLiteral("panelUp"));
  up_->setAccessibleName(zpfTr("Up One Level"));
  up_->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
  up_->setToolTip(zpfTr("Up One Level"));
  up_->setAutoRaise(true);
  toolbar_->addWidget(up_);

  auto *addressBox = new ZpfAddressBox(header);
  address_ = addressBox;
  address_->setObjectName(QStringLiteral("panelAddress"));
  address_->setAccessibleName(zpfTr("Folder address"));
  address_->setLayoutDirection(Qt::LeftToRight);
  address_->setEditable(true); /* panel.h rule 1 */
  address_->setInsertPolicy(QComboBox::NoInsert);
  address_->setCompleter(nullptr);
  address_->setMaxVisibleItems(30);
  address_->setItemDelegate(new ZpfIndentDelegate(address_));
  address_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  // QComboBox opens an entry whose text matches the edit's when the edit loses
  // the focus or takes Enter; upstream's box opens what Enter or a pick asks for.
  QObject::disconnect(address_->lineEdit(), &QLineEdit::editingFinished, address_, nullptr);
  // The keys reach the box, whose line edit has it as focus proxy; the list's
  // window hides however it closes (a pick, Escape, a click elsewhere).
  address_->installEventFilter(this);
  address_->view()->window()->installEventFilter(this);
  addressBox->dropping = [this] {
    fillAddressList();
  };
  // Files dropped on the path box go to the panel's folder, not into the box
  // as text (upstream's path box belongs to its panel's drop target).
  address_->lineEdit()->setAcceptDrops(false);
  setAcceptDrops(true);
  connect(address_, &QComboBox::activated, this,
          [this](int index) { openAddress(address_->itemData(index).toByteArray()); });

  view_ = new ZpfFolderView(this);
  view_->setSelectionBehavior(QAbstractItemView::SelectRows);
  view_->setSelectionMode(QAbstractItemView::ExtendedSelection);

  // 26.02 reference shots: four parts, edges 220, 320, 420, remainder.
  // Selection metadata follows the same four-part layout; native capacity gets
  // its own compact line so it never replaces the focused timestamp.
  status_ = new QWidget(this);
  QWidget *status = status_;
  status->setObjectName(QStringLiteral("panelStatus"));
  QHBoxLayout *parts = new QHBoxLayout(status);
  parts->setContentsMargins(0, 0, 0, 0);
  parts->setSpacing(0);
  const char *names[] = {"selectionCount", "selectedSize", "focusedSize", "focusedTime"};
  for (int i = 0; i < 4; ++i) {
    QLabel *part = new QLabel(status);
    part->setTextFormat(Qt::PlainText);
    part->setObjectName(QString::fromLatin1(names[i]));
    part->setFrameStyle(QFrame::StyledPanel | QFrame::Sunken);
    part->setMargin(2);
    if (i < 3)
      part->setFixedWidth(i == 0 ? 220 : 100);
    parts->addWidget(part, i == 3 ? 1 : 0);
    if (i == 0)
      selection_status_ = part;
  }
  auto *archive = new QLabel(zpfTr("* * Archive View *  *"), status);
  archive->setObjectName(QStringLiteral("archiveViewStatus"));
  archive->setTextFormat(Qt::PlainText);
  archive->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  archive->setMargin(2);
  parts->addWidget(archive);
  archive->hide();

  // Rebar bands are adjacent in the reference, not stacked vertically.
  QHBoxLayout *band = new QHBoxLayout(header);
  band->setContentsMargins(0, 0, 0, 0);
  band->setSpacing(2);
  band->addWidget(toolbar_);
  band->addWidget(address_, 1);

  QVBoxLayout *box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(2);
  box->addWidget(header);
  connect(view_, &ZpfFolderView::optionsLoaded, this, &ZpfPanel::refreshChrome);
  box->addWidget(view_, 1);
  box->addWidget(status);
  auto *space = new QLabel(this);
  space->setTextFormat(Qt::PlainText);
  space->setObjectName("diskSpace");
  box->addWidget(space);
  space_reader_ = new ZpfSpaceReader(this, true, [this, space](const QString &path, const QString &text) {
    if (path == space_path_)
      space->setText(text);
  });
  // The panel counts the seam's operated set, so it refreshes on the
  // view's projection signal, not on QItemSelectionModel::selectionChanged —
  // the projection is downstream of the truth and can lag it by one apply.
  // The view is the panel's for its life: connected once, not per binding.
  connect(view_, &ZpfFolderView::selectionSynced, this, &ZpfPanel::refreshStatus);
  connect(view_, &ZpfFolderView::statusFailed, this,
          [this](const QString &message) { selection_status_->setText(message); });
  refreshChrome();

  connect(up_, &QToolButton::clicked, view_, &ZpfFolderView::navigateUp);
}

void ZpfPanel::setFolderModel(ZpfFolderModel *model) {
  if (model_)
    disconnect(model_, nullptr, this, nullptr);
  if (view_->selectionModel())
    disconnect(view_->selectionModel(), nullptr, this, nullptr);
  model_ = model;
  view_->setFolderModel(model);
  if (model_) {
    connect(model_, &ZpfFolderModel::folderChanged, this, &ZpfPanel::refreshChrome);
    connect(model_, &ZpfFolderModel::refreshStateChanged, this, &ZpfPanel::refreshStatus);
    // SelectionModel does not emit selectionChanged on reset; read after reset.
    connect(model_, &QAbstractItemModel::modelReset, this, &ZpfPanel::refreshStatus);
    connect(model_, &QAbstractItemModel::layoutChanged, this, &ZpfPanel::refreshStatus);
    connect(model_, &QObject::destroyed, this, [this]() {
      model_ = nullptr;
      refreshChrome();
    });
  }
  refreshChrome();
}

bool ZpfPanel::openFolder(const QString &absPath, QString *error) {
  if (!model_) {
    if (error) {
      *error = zpfTr("no model bound");
    }
    return false;
  }
  return model_->openFolder(absPath, error);
}

QString ZpfPanel::addressText() const {
  return model_ ? model_->addressText() : QString();
}

QString ZpfPanel::selectionStatusText() const {
  return selection_status_->text();
}

void ZpfPanel::focusAddress(bool drop) {
  address_->setFocus(Qt::ShortcutFocusReason);
  address_->lineEdit()->selectAll();
  if (drop)
    address_->showPopup();
}

// The list as upstream drops it down: the folders along the path, each one
// indent deeper, then Documents, Volumes and each volume (zpf_route_address_list).
void ZpfPanel::fillAddressList() {
  const QString text = address_->currentText();
  QVector<ZpfFolderModel::AddressEntry> entries;
  int64_t volumes = ZPFM_OK;
  const int64_t r = model_ ? model_->addressList(&entries, &volumes) : ZPFM_OK;
  address_->blockSignals(true);
  address_->clear();
  for (const auto &entry : entries) {
    address_->addItem(addressIcon(entry.kind, entry.text), entry.text, entry.path);
    address_->setItemData(address_->count() - 1, entry.indent, ZpfPanel::kAddressIndentRole);
  }
  address_->setCurrentIndex(-1);
  address_->setEditText(text);
  address_->blockSignals(false);
  // What could not be listed is said in the status line: the list's reason
  // (out of memory), or the volumes'.
  if (r != ZPFM_OK)
    selection_status_->setText(zpfEngineError(r));
  else if (volumes != ZPFM_OK)
    selection_status_->setText(zpfFrontendText(
        ZPF_FRONTEND_TEXT_OPEN, zpfFrontendText(ZPF_FRONTEND_TEXT_VOLUMES), zpfEngineError(volumes)));
}

// Emptied once the list has closed, after the pick it closed for (rule 1).
void ZpfPanel::emptyAddressList() {
  if (address_->view()->isVisible() || address_->count() == 0)
    return;
  const QString text = address_->currentText();
  address_->blockSignals(true);
  address_->clear();
  address_->setEditText(text);
  address_->blockSignals(false);
}

void ZpfPanel::openAddress(const QByteArray &path) {
  if (!model_)
    return;
  QString error;
  const bool opened = model_->navigateNearest(path, &error);
  address_->blockSignals(true);
  address_->setEditText(addressText());
  address_->blockSignals(false);
  shownAddress_ = addressText();
  if (opened) {
    view_->setFocus(Qt::OtherFocusReason);
    return;
  }
  if (!error.isEmpty() && model_->navigationResult() != ZPFM_ERR_ABORTED)
    zpfWarning(this, QStringLiteral("7zpfm"), error);
}

// Upstream's keys in the box (CMyComboBoxEdit::OnMessage, OnNotifyComboBoxEndEdit):
// Enter opens what is typed, Escape puts the address back and returns to the
// list, Tab returns to this panel's list. They are the box's, not the window's
// shortcuts (Enter is Open's in the list), and so is every key but the
// window's (windowKey). The arrows find no list to move in while it is closed
// (rule 1).
bool ZpfPanel::eventFilter(QObject *watched, QEvent *event) {
  if (watched == address_->view()->window() && event->type() == QEvent::Hide) {
    QTimer::singleShot(0, this, [this] { emptyAddressList(); });
    return false;
  }
  const bool press = event->type() == QEvent::KeyPress;
  if (watched != address_ || (!press && event->type() != QEvent::ShortcutOverride))
    return QWidget::eventFilter(watched, event);
  auto *key = static_cast<QKeyEvent *>(event);
  const auto modifiers = key->modifiers() & ~Qt::KeypadModifier;
  bool ours = false;
  switch (key->key()) {
  case Qt::Key_Return:
  case Qt::Key_Enter:
    ours = !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (ours && press) {
      QByteArray typed;
      if (zpfEngineText(address_->currentText(), &typed) == ZPFM_OK)
        openAddress(typed);
      else
        zpfWarning(this, QStringLiteral("7zpfm"), zpfEngineTextRefusal());
    }
    break;
  case Qt::Key_Escape:
    ours = modifiers == Qt::NoModifier;
    if (ours && press) {
      address_->setEditText(addressText());
      view_->setFocus(Qt::OtherFocusReason);
    }
    break;
  case Qt::Key_Tab:
  case Qt::Key_Backtab:
    ours = true;
    if (press)
      view_->setFocus(Qt::TabFocusReason);
    break;
  default:
    // Any other key is the box's own unless the window takes it there too;
    // claimed before the shortcuts, it then reaches the box as typed.
    if (!press && !windowKey(key)) {
      event->accept();
      return true;
    }
    break;
  }
  if (!ours)
    return QWidget::eventFilter(watched, event);
  event->accept();
  return true;
}

void ZpfPanel::refreshStatus() {
  const auto provider = model_ ? model_->providerKind() : -1;
  findChild<QLabel *>("archiveViewStatus")
      ->setVisible(provider == ZPFM_PROVIDER_ARCHIVE_ROOT || provider == ZPFM_PROVIDER_ARCHIVE_INSIDE);
  auto *space = findChild<QLabel *>("diskSpace");
  space->setEnabled(true);
  // The path the core gives (zpf_space_path), read off the window's thread
  // from the nearest folder that exists: a hung mount never blocks the
  // window. Another path's line goes until the read for this one ends.
  const QString path = model_ ? model_->spacePath() : QString();
  if (path != space_path_)
    space->clear();
  space_path_ = path;
  space_reader_->request(path);
  space->setToolTip(zpfTr(
      "Available space for the current user on the containing filesystem; archive contents do not have separate capacity."));
  // The parts upstream's Refresh_StatusBar shows (zpf_display_status): the
  // operated items' size, and the focused item's size and time to the second
  // while anything is selected. A read that fails is said in the status line,
  // out of memory as such.
  auto *selected = findChild<QLabel *>("selectedSize");
  auto *focused = findChild<QLabel *>("focusedSize");
  auto *time = findChild<QLabel *>("focusedTime");
  selected->clear();
  focused->clear();
  time->clear();
  ZpfDisplayStatus status{};
  status.struct_size = sizeof status;
  const int64_t parts = model_ ? model_->displayStatus(&status) : ZPFM_ERR_NOT_SUPPORTED;
  const QString partsError = parts == ZPFM_OK || parts == ZPFM_ERR_NOT_SUPPORTED
                                 ? QString()
                                 : zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(parts));
  // The status bar's words around the numbers are the core's
  // (zpf_display_status_text); a panel showing nothing has no numbers.
  const ZpfDisplayStatus *shown = model_ ? &status : nullptr;
  if (parts == ZPFM_OK) {
    selected->setText(zpfDisplayStatusText(shown, ZPF_DISPLAY_STATUS_SIZE));
    if (status.focused) {
      focused->setText(ZpfFolderModel::sizeText(status.focused_size));
      time->setText(model_->timeText(status.focused_time, 0, 0, 2));
    }
  }
  // Upstream's width, which only a count longer than it widens.
  selection_status_->setFixedWidth(220);
  // The count is the seam's OPERATED set (vendor Refresh_StatusBar reads
  // Get_ItemIndices_Operated) of the core's items, as upstream's
  // _selectedStatusVector: never the ".." row (a model row while shown). The Qt
  // path below survives only for an injected engine's folder (an engine loaded
  // as a library). A refresh's warning, or else a read that failed, is said in
  // the count's place.
  const QString warning =
      model_ && !model_->refreshWarning().isEmpty() ? model_->refreshWarning() : partsError;
  if (!warning.isEmpty()) {
    selection_status_->setText(zpfDisplayStatusText(shown, ZPF_DISPLAY_STATUS_COUNT, warning));
    selection_status_->setToolTip(warning);
    return;
  }
  selection_status_->setToolTip({});
  if (model_ && parts != ZPFM_OK) {
    // An injected engine's folder: the counts the model holds.
    status.total = model_->rowCount() - (model_->parentRow(0) ? 1 : 0);
    status.operated = model_->selAvailable() ? model_->selCount(ZPFM_SEL_OPERATED) : -1;
  }
  if (!model_ || status.operated >= 0) {
    // The part as wide as its words need, as the label measures them
    // (bounded): Tree view's count of the items hidden in collapsed folders,
    // or a longer language, widens it.
    selection_status_->setText(zpfDisplayStatusText(shown, ZPF_DISPLAY_STATUS_COUNT));
    selection_status_->setFixedWidth(qBound(220, selection_status_->minimumSizeHint().width(), 520));
    if (model_ && !model_->refreshNotice().isEmpty()) {
      selection_status_->setText(
          zpfDisplayStatusText(shown, ZPF_DISPLAY_STATUS_COUNT, {}, model_->refreshNotice()));
      selection_status_->setToolTip(model_->refreshNotice());
    }
    return;
  }
  selection_status_->setText(zpfDisplayStatusText(nullptr, ZPF_DISPLAY_STATUS_COUNT));
}

void ZpfPanel::refreshChrome() {
  refreshStatus();
  // The box shows the folder after each listing (upstream's LoadFullPathAndShow);
  // text being typed stays while the same folder is listed again.
  const QString address = addressText();
  if (address != shownAddress_ || !address_->lineEdit()->hasFocus()) {
    address_->blockSignals(true);
    address_->setEditText(address);
    address_->blockSignals(false);
  }
  shownAddress_ = address;
  address_->setEnabled(model_ != nullptr);
  up_->setEnabled(model_ && model_->hasParent());
}

void ZpfPanel::dragEnterEvent(QDragEnterEvent *event) {
  auto *clipboard = view_ ? ZpfFileClipboard::forView(view_) : nullptr;
  if (!clipboard || !clipboard->panelDrop(event, QEvent::DragEnter))
    event->ignore();
}
void ZpfPanel::dragMoveEvent(QDragMoveEvent *event) {
  auto *clipboard = view_ ? ZpfFileClipboard::forView(view_) : nullptr;
  if (!clipboard || !clipboard->panelDrop(event, QEvent::DragMove))
    event->ignore();
}
void ZpfPanel::dropEvent(QDropEvent *event) {
  auto *clipboard = view_ ? ZpfFileClipboard::forView(view_) : nullptr;
  if (!clipboard || !clipboard->panelDrop(event, QEvent::Drop))
    event->ignore();
}
