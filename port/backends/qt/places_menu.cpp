#include "localisation.h"
#include "engine_error.h"
#include "hover_select.h"
#include "plain_message.h"
// Dynamic favourites and history, projected from the flat C places seam.
#include "menu_bar.h"
#include "folder_model.h"
#include "folder_view.h"
#include "../../abi/places/zpfm_places.h"
#include <QMainWindow>
#include <QMenu>
#include <QAction>
#include <QStatusBar>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QVBoxLayout>
#include <QKeyEvent>
#include <QApplication>
#include <QClipboard>
#include <QMessageBox>
#include <QPlainTextEdit>

namespace {
// A stored place as the Favorites menu shows it (zpf_places_caption), the
// volume list and an entry that does not open in the core's words.
QString label(const QString &path, bool menu) {
  const QByteArray stored = path.toUtf8();
  int64_t kind = ZPF_PLACE_PATH;
  const QString caption = zpfCoreText(
      [&kind](const char *place, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
        return zpf_places_caption(place, &kind, lookup, user, out, capacity);
      },
      stored.constData());
  if (caption.isEmpty())
    return path;
  // The history lists a path whole, as upstream's; the menu its caption.
  return kind != ZPF_PLACE_PATH ? caption : menu ? QString(caption).replace('&', "&&") : path;
}
QString caption(const QString &path) {
  return label(path, true);
}
// The stored value of a history row; its text is what the row shows, which
// Copy and the details take, as upstream's (ListViewDialog.cpp).
QString stored(const QListWidgetItem *item) {
  return item->data(Qt::UserRole).toString();
}
class HistoryList : public QListWidget {
public:
  using QListWidget::QListWidget;
  bool changed = false;
  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Delete) {
      const int old = currentRow();
      const auto selected = selectedItems();
      for (auto *item : selected) {
        delete takeItem(row(item));
        changed = true;
      }
      if (count())
        setCurrentRow(qBound(0, old, count() - 1));
      return;
    }
    if (event->modifiers() == Qt::ControlModifier &&
        (event->key() == Qt::Key_C || event->key() == Qt::Key_Insert)) {
      QString text;
      for (int i = 0; i < count(); ++i)
        if (item(i)->isSelected())
          text += item(i)->text() + "\n";
      QApplication::clipboard()->setText(text);
      return;
    }
    // With Alt held, whatever else is (the keypad's Enter among them), the
    // entry is shown, as upstream's OnEnter.
    if ((event->modifiers() & Qt::AltModifier) &&
        (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
      showDetails();
      return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      static_cast<QDialog *>(parentWidget())->accept();
      return;
    }
    QListWidget::keyPressEvent(event);
  }
  // The selected entry in upstream's EditDialog (ShowItemInfo): untitled
  // for a one-column list, read-only and unwrapped with scroll bars (its
  // WS_HSCROLL), with only a Close button.
  void showDetails() {
    const auto selected = selectedItems();
    if (selected.size() != 1)
      return;
    QDialog details(this);
    zpfSetWindowTitle(&details, QString());
    QVBoxLayout layout(&details);
    QPlainTextEdit text(selected[0]->text());
    text.setReadOnly(true);
    text.setLineWrapMode(QPlainTextEdit::NoWrap);
    layout.addWidget(&text);
    QDialogButtonBox buttons(QDialogButtonBox::Close);
    layout.addWidget(&buttons);
    connect(&buttons, &QDialogButtonBox::rejected, &details, &QDialog::reject);
    details.resize(500, 250);
    details.exec();
  }
};
} // namespace
void ZpfMenuBar::placesFailure(const QString &message) {
  window_->statusBar()->showMessage(message);
  if (action("IDM_FOLDERS_HISTORY"))
    action("IDM_FOLDERS_HISTORY")->setStatusTip(message);
}
void ZpfMenuBar::openPlace(const QString &path) {
  QString error;
  // Upstream empty bookmarks navigate to its virtual root; this port exposes Volumes.
  const QString identity = path.isEmpty() ? QString::fromUtf8(ZPFM_PATH_VOLUMES) : path;
  if (!model_->navigateNearest(identity, &error) && model_->navigationResult() != ZPFM_ERR_ABORTED)
    placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN_SAVED, error));
}
void ZpfMenuBar::setupPlaces() {
  if (!favorites_ || !setFavorites_)
    return;
  setFavorites_->clear(); // resource separator was an empty dynamic-menu placeholder
  // The core's rows (zpf_places_menu_row): each bookmark's setter in the
  // submenu, its opener below the separator, each with its key.
  const auto key = [](int64_t row, int i) {
    const char *text = nullptr;
    zpf_places_menu_row(row, i, "", &text, nullptr, nullptr, nullptr, 0);
    return text ? zpfHintKey(QString::fromUtf8(text)) : QKeySequence();
  };
  for (int i = 0; i < int(ZPFM_BOOKMARK_COUNT); ++i) {
    const char *unused = nullptr;
    auto *set = setFavorites_->addAction(zpfCoreText(
        [&unused](int64_t row, int64_t index, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
          return zpf_places_menu_row(row, index, nullptr, &unused, lookup, user, out, capacity);
        },
        ZPF_PLACES_MENU_SET, int64_t(i)));
    set->setObjectName(QString("bookmarkSet%1").arg(i));
    set->setProperty("dynamicPlace", true);
    set->setShortcut(key(ZPF_PLACES_MENU_SET, i));
    set->setShortcutContext(Qt::WindowShortcut);
    window_->addAction(set);
    bookmarkSetters_.append(set);
    connect(set, &QAction::triggered, this, [this, i] {
      refreshPlaces();
      if (!bookmarkSetters_[i]->isEnabled())
        return;
      const auto r = model_->setBookmark(i);
      if (r)
        placesFailure(
            zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_BOOKMARK, QString::number(i), zpfEngineError(r)));
      refreshPlaces();
    });
    auto *open = favorites_->addAction("-");
    open->setObjectName(QString("bookmarkOpen%1").arg(i));
    open->setProperty("dynamicPlace", true);
    open->setShortcut(key(ZPF_PLACES_MENU_OPEN, i));
    open->setShortcutContext(Qt::WindowShortcut);
    window_->addAction(open);
    bookmarkOpeners_.append(open);
    connect(open, &QAction::triggered, this, [this, i] {
      refreshPlaces();
      if (!bookmarkOpeners_[i]->isEnabled())
        return;
      QStringList bookmarks;
      const auto r = model_->places(ZPFM_PLACES_BOOKMARKS, &bookmarks);
      if (r || bookmarks.size() != int(ZPFM_BOOKMARK_COUNT)) {
        placesFailure(zpfTr("Could not read favourites"));
        return;
      }
      openPlace(bookmarks[i]);
      refresh();
    });
  }
  if (model_)
    handlers_["IDM_FOLDERS_HISTORY"] = [this] {
      showHistory();
    };
}
void ZpfMenuBar::refreshPlaces() {
  if (!setFavorites_)
    return;
  const bool available =
      model_ && model_->isOpen() && model_->placesAvailable() && link_ && (link_->caps & ZPFM_CAP_COMMANDS);
  QStringList paths;
  int64_t result = available ? model_->places(ZPFM_PLACES_BOOKMARKS, &paths) : ZPFM_ERR_NOT_SUPPORTED;
  const bool ready = result == ZPFM_OK && paths.size() == int(ZPFM_BOOKMARK_COUNT);
  setFavorites_->menuAction()->setEnabled(ready);
  setFavorites_->setToolTip(ready ? QString()
                                  : zpfFrontendText(ZPF_FRONTEND_TEXT_FAVOURITES, zpfEngineError(result)));
  for (int i = 0; i < bookmarkOpeners_.size(); ++i) {
    auto *open = bookmarkOpeners_[i];
    auto *set = bookmarkSetters_[i];
    set->setEnabled(ready);
    open->setEnabled(ready);
    open->setText(ready ? caption(paths[i]) : "-");
    open->setToolTip(ready ? paths[i] : setFavorites_->toolTip());
    set->setToolTip(ready ? QString() : setFavorites_->toolTip());
  }
}
void ZpfMenuBar::showHistory() {
  if (!model_ || !model_->placesAvailable())
    return;
  QStringList paths;
  auto result = model_->places(ZPFM_PLACES_HISTORY, &paths);
  if (result) {
    placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_READ_FOLDER_HISTORY, zpfEngineError(result)));
    return;
  }
  QDialog dialog(window_);
  dialog.setObjectName("foldersHistoryDialog");
  zpfSetWindowTitle(&dialog, zpfTr("Folders History"));
  QVBoxLayout layout(&dialog);
  HistoryList list(&dialog);
  list.setObjectName("foldersHistoryList");
  list.setSelectionMode(QAbstractItemView::ExtendedSelection);
  for (const auto &path : paths) {
    auto *item = new QListWidgetItem(label(path, false), &list);
    item->setData(Qt::UserRole, path);
  }
  layout.addWidget(&list);
  if (list.count())
    list.setCurrentRow(0);
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  layout.addWidget(&buttons);
  connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  // As upstream's OnEnter: with Alt held the entry is shown.
  connect(&list, &QListWidget::itemDoubleClicked, &dialog, [&dialog, &list] {
    if (QGuiApplication::keyboardModifiers() & Qt::AltModifier)
      list.showDetails();
    else
      dialog.accept();
  });
  // With the Single-click option one click opens the entry, as upstream's
  // LVS_EX_ONECLICKACTIVATE and as a panel opens its item; with Alt it shows
  // the entry (OnEnter).
  if (model_->panelOptions().single_click) {
    ZpfHoverSelect::rows(&list);
    connect(&list, &QListWidget::itemClicked, &dialog, [&dialog, &list] {
      const auto modifiers = QGuiApplication::keyboardModifiers();
      if (modifiers == Qt::AltModifier)
        list.showDetails();
      else if (modifiers == Qt::NoModifier)
        dialog.accept();
    });
  }
  dialog.resize(640, 420);
  list.setFocus();
  for (;;) {
    if (dialog.exec() != QDialog::Accepted)
      return;
    if (list.changed) {
      QStringList remaining;
      for (int i = 0; i < list.count(); ++i)
        remaining.append(stored(list.item(i)));
      // OK changes the history kept, which Exit saves, as upstream's; one
      // that cannot be kept (out of memory) is said and the window stays.
      result = model_->replaceHistory(remaining);
      if (result) {
        zpfWarning(window_, zpfTr("Folders History"), zpfEngineError(result));
        continue;
      }
    }
    if (list.currentRow() >= 0)
      openPlace(stored(list.currentItem()));
    return;
  }
}
