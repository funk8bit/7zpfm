#include "os_names.h"
#include "engine_text.h"
#include "limit_spin.h"
#include "options_dialog.h"
#include "plain_message.h"
#include "desktop_integration.h"
#include <QMessageBox>
#include "localisation.h"
#include "engine_error.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/options/zpfm_options.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include <QTabWidget>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QCheckBox>
#include <QRadioButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QApplication>
#include <QSet>
#include <QHash>
#include <algorithm>
#include <new>
#include <QKeyEvent>
#include <QListWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QSpinBox>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QFileDialog>
#include <QFile>
#include <QDir>
#include <QTranslator>
#include <cstring>
#include <map>
#include <memory>
#include <unistd.h>

namespace {
// The System page's list: its keys go to the page first, as upstream's
// OnListKeyDown takes them.
class ZpfAssociationTree : public QTreeWidget {
public:
  std::function<bool(QKeyEvent *)> keyPressed;

protected:
  void keyPressEvent(QKeyEvent *event) override {
    if (keyPressed && keyPressed(event))
      event->accept();
    else
      QTreeWidget::keyPressEvent(event);
  }
};
void unavailable(QWidget *w, const char *reason) {
  w->setEnabled(false);
  w->setToolTip(zpfTr(reason));
  w->setProperty("unavailableReason", reason);
}
QCheckBox *check(QVBoxLayout *layout, const char *name, const char *text, bool value = false) {
  auto *w = new QCheckBox(zpfTr(text));
  w->setObjectName(name);
  w->setChecked(value);
  layout->addWidget(w);
  return w;
}
} // namespace
// A value as the page shows it: the one saved, or the core's default
// (zpf_option) with upstream's load rules; one that cannot be read disables
// editing, in the core's words.
QVariant ZpfOptionsDialog::read(const char *key, int64_t type, int64_t noPath) {
  ZpfmSetting value{};
  std::string text;
  const auto rc = zpf_read_text(text, &value, ZPF_CALL(link_, settings_get), key, type);
  if (type == ZPFM_SETTING_STRING) {
    if (rc == ZPFM_OK)
      return QString::fromUtf8(value.text);
    if (rc != ZPFM_ERR_NOT_FOUND)
      fail(ZPF_SETTINGS_FAILED_READ, key, rc);
    return QVariant();
  }
  int64_t number = 0;
  if (zpf_option_number(key, rc, value.number, noPath, &number) != ZPFM_OK)
    fail(ZPF_SETTINGS_FAILED_READ, key, rc);
  return QVariant(qlonglong(number));
}
void ZpfOptionsDialog::fail(int64_t failure, const char *key, int64_t result) {
  if (failure == ZPF_SETTINGS_FAILED_READ)
    readError_ = true;
  error_->setText(zpfCoreText(zpf_settings_failure_text, failure, key, result));
}
void ZpfOptionsDialog::draft(const QString &key, int64_t type, const QVariant &value) {
  pending_[key] = {type, value}; // An edit event dirties the page, even if reverted.
  buttons_->button(QDialogButtonBox::Apply)->setEnabled(!readError_);
}
bool ZpfOptionsDialog::apply() {
  if (readError_)
    return false;
  // The page's changes in one commit (zpf_settings_commit): in key order,
  // stopping at the first failure; a text holding a NUL refuses them all.
  QList<QByteArray> keys, texts;
  QVector<ZpfSettingDraft> items;
  for (auto it = pending_.cbegin(); it != pending_.cend(); ++it) {
    keys << it.key().toUtf8();
    texts << it.value().second.toString().toUtf8();
  }
  int index = 0;
  for (auto it = pending_.cbegin(); it != pending_.cend(); ++it, ++index)
    items.push_back({keys[index].constData(), it.value().first, it.value().second.toLongLong(),
                     texts[index].constData(), texts[index].size()});
  QVector<int64_t> done(items.size());
  int64_t failed = -1, failure = 0;
  const auto set = [](void *link, const char *key, int64_t type, const ZpfmSetting *value) {
    return ZPF_CALL(static_cast<const ZpfEngineLink *>(link), settings_set)(key, type, value);
  };
  const auto rc = zpf_settings_commit(items.constData(), items.size(), set,
                                      const_cast<ZpfEngineLink *>(link_), done.data(), &failed, &failure);
  for (int i = int(items.size()) - 1; i >= 0; --i)
    if (done[i]) {
      pending_.remove(QString::fromUtf8(keys[i]));
      if (applied)
        applied();
    }
  if (rc != ZPFM_OK) {
    fail(failure, failed >= 0 ? items[int(failed)].key : "", rc);
    return false;
  }
  // Then what the pages do beyond their values: the shell menu and the
  // associations; the first failure is said and the dialog stays open.
  status_.clear();
  for (const auto &run : appliers_) {
    const auto error = run();
    if (!error.isEmpty()) {
      error_->setText(error);
      return false;
    }
  }
  error_->setText(status_);
  buttons_->button(QDialogButtonBox::Apply)->setEnabled(false);
  return true;
}
void ZpfOptionsDialog::dirty() {
  buttons_->button(QDialogButtonBox::Apply)->setEnabled(!readError_);
}
ZpfOptionsDialog::ZpfOptionsDialog(const ZpfEngineLink *link, QWidget *parent)
    : QDialog(parent), link_(link) {
  setObjectName("ZpfOptionsDialog");
  zpfSetWindowTitle(this, zpfTr("Options"));
  resize(540, 600);
  auto *root = new QVBoxLayout(this);
  auto *tabs = new QTabWidget;
  tabs->setObjectName("OptionsTabs");
  root->addWidget(tabs, 1);
  error_ = new QLabel;
  error_->setObjectName("OptionsError");
  error_->setWordWrap(true);
  root->addWidget(error_);
  buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply |
                                  QDialogButtonBox::Help);
  root->addWidget(buttons_);
  buttons_->button(QDialogButtonBox::Apply)->setEnabled(false);
  connect(buttons_, &QDialogButtonBox::helpRequested, this, [this] { zpfShowHelp(this, "options"); });
  connect(buttons_, &QDialogButtonBox::accepted, this, [this] {
    if (apply())
      accept();
  });
  connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(buttons_->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] { apply(); });
  if (!link || !ZPF_HAS(link, settings_get) || !ZPF_HAS(link, settings_set)) {
    readError_ = true;
    error_->setText(zpfTr("Settings capability unavailable."));
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(false);
    return;
  }
  // The pages in upstream's order, each with its controls (zpf_options_layout_row).
  const std::map<std::string, std::function<void(QVBoxLayout *, const std::vector<ZpfOptionsRow> &)>>
      builders = {
          {"IDD_SYSTEM", [this](QVBoxLayout *page, const auto &) { buildSystemPage(page); }},
          {"IDD_MENU", [this](QVBoxLayout *page, const auto &rows) { buildMenuPage(page, rows); }},
          {"IDD_FOLDERS", [this](QVBoxLayout *page, const auto &rows) { buildFoldersPage(page, rows); }},
          {"IDD_EDIT", [this](QVBoxLayout *page, const auto &rows) { buildEditorPage(page, rows); }},
          {"IDD_SETTINGS", [this](QVBoxLayout *page, const auto &rows) { buildSettingsPage(page, rows); }},
          {"IDD_LANG",
           [this, tabs](QVBoxLayout *page, const auto &rows) { buildLanguagePage(page, rows, tabs); }}};
  std::vector<std::pair<ZpfOptionsRow, std::vector<ZpfOptionsRow>>> pages;
  for (int64_t i = 0; i < zpf_options_layout_count(); ++i) {
    ZpfOptionsRow row{};
    if (zpf_options_layout_row(i, &row) != ZPFM_OK)
      continue;
    if (!std::strcmp(row.kind, "page"))
      pages.push_back({row, {}});
    else if (!pages.empty())
      pages.back().second.push_back(row);
  }
  for (const auto &[page, rows] : pages) {
    auto *widget = new QWidget;
    // Behind another tab a page still gives the dialog the height its wrapped
    // texts need at its width: a layout leaves a hidden widget's height for
    // width out (QWidgetItem::hasHeightForWidth), and the Settings page's
    // notes wrap.
    QSizePolicy policy = widget->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    widget->setSizePolicy(policy);
    auto *layout = new QVBoxLayout(widget);
    tabs->addTab(widget, zpfTr(page.label));
    if (const auto build = builders.find(page.id); build != builders.end())
      build->second(layout, rows);
  }
  if (readError_) {
    tabs->setEnabled(false);
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(false);
  }
}
// The System page: the file types associated with 7zpfm.
void ZpfOptionsDialog::buildSystemPage(QVBoxLayout *system) {
  auto *assocRow = new QHBoxLayout;
  assocRow->addWidget(new QLabel(zpfTr("Associate 7-Zip with:")));
  assocRow->addStretch();
  QPushButton *assocButtons[2] = {};
  for (int i = 0; i < 2; ++i) {
    assocButtons[i] = new QPushButton(zpfTr("+"));
    assocButtons[i]->setObjectName(i ? "AssociateAll" : "AssociateUser");
    assocRow->addWidget(assocButtons[i]);
  }
  unavailable(
      assocButtons[1],
      QT_TRANSLATE_NOOP(
          "7zpfm",
          "System-wide associations require administrator configuration; only current-user registration is offered."));
  system->addLayout(assocRow);
  auto *types = new ZpfAssociationTree;
  types->setObjectName("AssociationTypes");
  // The user's login name, as upstream's column names the user
  // (zpf_system_user_name), else "Current User".
  const QByteArray user = zpfSizedBytes(zpf_system_user_name);
  types->setHeaderLabels(
      {zpfTr("Type"), !user.isEmpty() ? QString::fromUtf8(user) : zpfTr("Current User"), zpfTr("All users")});
  // The user's column as wide as its title or its cells need: a login name
  // or "Current User" in a longer language passes the header's default.
  types->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  types->setSelectionMode(QAbstractItemView::ExtendedSelection);
  types->setRootIsDecorated(false);
  // Upstream's rows (7z.dll's list) as this desktop types their files
  // (zpf_desktop_rows): what holds each now, 7zpfm or another program.
  const auto rows = ZpfDesktop::rows();
  if (!rows.error.isEmpty())
    error_->setText(rows.error);
  for (const auto &row : rows.list) {
    auto *item = new QTreeWidgetItem(types, {row.extension, QString(), QString()});
    ZpfAssociationCell cell{ZPF_ASSOCIATION_CLEAR, 0, ZPF_ASSOCIATION_CLEAR};
    if (row.holder == ZPF_DESKTOP_ID ".desktop")
      cell.state = cell.initial = ZPF_ASSOCIATION_SEVENZIP;
    else if (!row.holder.isEmpty())
      cell = {ZPF_ASSOCIATION_OTHER, 1, ZPF_ASSOCIATION_OTHER};
    // Rows of one file type are one association (tbz and tbz2): the first
    // row's index is their group.
    int64_t group = -1;
    for (size_t j = 0; row.usable && group < 0 && j <= associationRows_.size(); ++j)
      if (j == associationRows_.size() ||
          (associationRows_[j].usable && associationRows_[j].type == row.type))
        group = int64_t(j);
    associationRows_.push_back(row);
    associations_.push_back({cell, cell, group});
    if (!row.usable) {
      item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
      item->setToolTip(0, zpfFrontendText(ZPF_FRONTEND_TEXT_FILE_TYPE, row.extension, row.type));
    }
  }
  const auto showCells = [this, types] {
    for (int i = 0; i < types->topLevelItemCount() && i < int(associations_.size()); ++i) {
      const auto &a = associations_[size_t(i)];
      types->topLevelItem(i)->setText(1, a.cell.state == ZPF_ASSOCIATION_SEVENZIP ? QStringLiteral("7zpfm")
                                         : a.cell.state == ZPF_ASSOCIATION_OTHER
                                             ? associationRows_[size_t(i)].holder
                                             : QString());
      if (a.cell.state == ZPF_ASSOCIATION_SEVENZIP)
        types->topLevelItem(i)->setIcon(0, QApplication::windowIcon());
      else
        types->topLevelItem(i)->setIcon(0, QIcon());
    }
  };
  showCells();
  // A click's row, or the selection (every row with none selected), with
  // its type's other rows, as upstream's ChangeState (zpf_association_choose).
  const auto toggle = [this, types, showCells](std::vector<int64_t> chosen) {
    if (chosen.empty())
      for (auto *item : types->selectedItems())
        chosen.push_back(types->indexOfTopLevelItem(item));
    // No row that could change is nothing to do; another failure is said,
    // and out of memory ends 7zpfm (ZpfApplication::notify).
    const int64_t chose = zpf_association_choose(associations_.data(), int64_t(associations_.size()),
                                                 chosen.data(), int64_t(chosen.size()), 1);
    if (chose == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (chose != ZPFM_OK) {
      if (chose != ZPFM_ERR_NOT_FOUND)
        error_->setText(zpfEngineError(chose));
      return;
    }
    showCells();
    dirty();
  };
  connect(assocButtons[0], &QPushButton::clicked, this, [toggle] { toggle({}); });
  connect(types, &QTreeWidget::itemClicked, this, [types, toggle](QTreeWidgetItem *item, int column) {
    // Without Shift, Ctrl or Alt held (upstream's uKeyFlags 0).
    if (column == 1 && !(QApplication::keyboardModifiers() &
                         (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
      toggle({int64_t(types->indexOfTopLevelItem(item))});
  });
  types->keyPressed = [types, toggle](QKeyEvent *key) {
    if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
      return false;
    if (key->key() == Qt::Key_Space || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      toggle({});
      return true;
    }
    // The keypad's "*" selects every row, as upstream's.
    if (key->key() == Qt::Key_Asterisk && (key->modifiers() & Qt::KeypadModifier)) {
      types->selectAll();
      return true;
    }
    // +, -, / and the keypad's change All users, which is absent here.
    return key->key() == Qt::Key_Plus || key->key() == Qt::Key_Minus || key->key() == Qt::Key_Slash;
  };
  system->addWidget(types, 1);
  // On Apply each changed type is set once, every one tried, as upstream's
  // OnApply; a row that failed shows its old state again
  // (zpf_association_apply). A failure is said, Apply staying enabled and the
  // dialog open; out of memory ends 7zpfm (ZpfApplication::notify).
  appliers_.push_back([this, showCells] {
    struct Setter {
      ZpfOptionsDialog *self;
      QString error;
    } setter{this, {}};
    const auto set = [](void *user, const int64_t *rows, int64_t n, int64_t *done) -> int64_t {
      auto *s = static_cast<Setter *>(user);
      std::vector<ZpfDesktop::Change> changes;
      for (int64_t i = 0; i < n; ++i) {
        const auto &row = s->self->associationRows_[size_t(rows[i])];
        const int64_t state = s->self->associations_[size_t(rows[i])].cell.state;
        changes.push_back({row.type, state == ZPF_ASSOCIATION_SEVENZIP ? QString(ZPF_DESKTOP_ID ".desktop")
                                     : state == ZPF_ASSOCIATION_OTHER  ? row.holder
                                                                       : QString()});
      }
      std::vector<int64_t> made;
      s->error = ZpfDesktop::setDefaults(changes, &made);
      for (int64_t i = 0; i < n; ++i)
        done[i] = size_t(i) < made.size() && made[size_t(i)];
      return s->error.isEmpty() ? ZPFM_OK : ZPFM_ERR_IO;
    };
    const int64_t applied =
        zpf_association_apply(associations_.data(), int64_t(associations_.size()), set, &setter);
    if (applied == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    showCells();
    if (applied != ZPFM_OK && setter.error.isEmpty())
      setter.error = zpfEngineError(applied);
    return setter.error;
  });
}
// The 7-Zip page, as upstream's: the shell menu (here Dolphin's service
// menus), Cascaded, Icons, Eliminate duplication and the list of items, all
// saved on Apply, each only once changed.
void ZpfOptionsDialog::buildMenuPage(QVBoxLayout *menu, const std::vector<ZpfOptionsRow> &rows) {
  QCheckBox *integrate = nullptr;
  QListWidget *items = nullptr;
  std::map<std::string, QCheckBox *> boxes;
  for (const auto &row : rows) {
    if (!std::strcmp(row.kind, "shell")) {
      // Menus that cannot be looked for show as off, and why is said.
      QString unread;
      integrate = check(menu, row.name, row.label, ZpfDesktop::dolphinMenuInstalled(&unread));
      if (!unread.isEmpty())
        error_->setText(unread);
      connect(integrate, &QCheckBox::toggled, this, [this] {
        menuChanged_ = true;
        dirty();
      });
    } else if (!std::strcmp(row.kind, "check")) {
      auto *box = boxes[row.id] = check(menu, row.name, row.label, read(row.key, row.type).toBool());
      // The service menus follow every control but Eliminate duplication.
      connect(
          box, &QCheckBox::toggled, this,
          [this, key = QString(row.key), menus = std::strcmp(row.id, "IDX_EXTRACT_ELIM_DUP") != 0](bool on) {
            menuChanged_ = menuChanged_ || menus;
            draft(key, ZPFM_SETTING_BOOL, on);
          });
    } else if (!std::strcmp(row.kind, "list")) {
      menu->addWidget(new QLabel(zpfTr(row.label)));
      items = new QListWidget;
      items->setObjectName(row.name);
      const qlonglong flags = read(row.key, row.type).toLongLong();
      for (int64_t i = 0;; ++i) {
        int64_t bit = 0;
        const QString words = zpfCoreText(zpf_context_menu_row, i, &bit);
        if (words.isEmpty())
          break;
        auto *item = new QListWidgetItem(words, items);
        item->setData(Qt::UserRole, qlonglong(bit));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(flags & bit ? Qt::Checked : Qt::Unchecked);
      }
      connect(items, &QListWidget::itemChanged, this, [this, items, key = QString(row.key)] {
        qlonglong chosen = 0;
        for (int i = 0; i < items->count(); ++i)
          if (items->item(i)->checkState() == Qt::Checked)
            chosen |= items->item(i)->data(Qt::UserRole).toLongLong();
        menuChanged_ = true;
        draft(key, ZPFM_SETTING_U32, chosen);
      });
      menu->addWidget(items, 1);
    }
  }
  auto *cascaded = boxes["IDX_SYSTEM_CASCADED_MENU"], *icons = boxes["IDX_SYSTEM_ICON_IN_MENU"];
  if (!integrate || !items || !cascaded || !icons)
    return;
  // On Apply, after the values are saved: the service menus installed,
  // removed, or written again as the page now sets them.
  appliers_.push_back([this, integrate, cascaded, icons, items] {
    if (!menuChanged_)
      return QString();
    qlonglong chosen = 0;
    for (int i = 0; i < items->count(); ++i)
      if (items->item(i)->checkState() == Qt::Checked)
        chosen |= items->item(i)->data(Qt::UserRole).toLongLong();
    const ZpfDesktop::MenuPage now{chosen, cascaded->isChecked(), icons->isChecked()};
    // Menus that cannot be looked for are not taken for none: why is said,
    // nothing is reported as done, and the next Apply tries again.
    QString error;
    if (!integrate->isChecked()) {
      if (ZpfDesktop::dolphinMenuInstalled(&error) && (error = ZpfDesktop::removeDolphinMenu()).isEmpty())
        status_ = zpfTr("Dolphin actions removed. Restart Dolphin if needed.");
    } else if ((error = ZpfDesktop::installDolphinMenu(now)).isEmpty()) {
      // No checked item Dolphin can show: its files are removed.
      const bool installed = ZpfDesktop::dolphinMenuInstalled(&error);
      if (error.isEmpty())
        status_ = installed ? zpfTr("Dolphin actions installed. Restart Dolphin if needed.")
                            : zpfTr("Dolphin actions removed. Restart Dolphin if needed.");
    }
    menuChanged_ = !error.isEmpty();
    return error;
  });
}
// The Folders page: the working folder and the Trash.
void ZpfOptionsDialog::buildFoldersPage(QVBoxLayout *folders, const std::vector<ZpfOptionsRow> &rows) {
  auto *mode = new QButtonGroup(this);
  // As archive updates read them (NWorkDir::CInfo::Load): with no mode saved,
  // the defaults, a lone saved TempRemovableOnly included.
  ZpfWorkDirOptions work{};
  const char *workFailed = nullptr;
  const auto workRead = zpf_work_dir_options(ZPF_CALL(link_, settings_get), &work, &workFailed);
  if (workRead != ZPFM_OK)
    fail(ZPF_SETTINGS_FAILED_READ, workFailed, workRead);
  const int selected = int(work.mode);
  // A change saves its control (own), or every control of its group
  // together, as upstream's OnApply: the layout's group, as GTK's page reads
  // it.
  auto groups = std::make_shared<std::map<int64_t, std::vector<std::function<void()>>>>();
  const auto saving = [groups](int64_t group, std::function<void()> own) -> std::function<void()> {
    if (!group)
      return own;
    (*groups)[group].push_back(std::move(own));
    return [groups, group] {
      for (const auto &save : groups->at(group))
        save();
    };
  };
  for (const auto &row : rows) {
    const QString key = row.key;
    const int64_t type = row.type;
    if (!std::strcmp(row.kind, "text")) {
      folders->addWidget(new QLabel(zpfTr(row.label)));
    } else if (!std::strcmp(row.kind, "radio")) {
      auto *b = new QRadioButton(zpfTr(row.label));
      b->setObjectName(row.name);
      mode->addButton(b, int(row.value));
      folders->addWidget(b);
      b->setChecked(row.value == selected);
      connect(b, &QAbstractButton::clicked, this,
              saving(row.group, [=] { draft(key, type, mode->checkedId()); }));
    } else if (!std::strcmp(row.kind, "path")) {
      auto *pathRow = new QHBoxLayout;
      auto *workPath = new QLineEdit(work.path_saved ? read(row.key, row.type).toString() : QString());
      workPath->setObjectName(row.name);
      workPath->setLayoutDirection(Qt::LeftToRight);
      auto *browse = new QPushButton(zpfTr("..."));
      browse->setObjectName("WorkDirBrowse");
      pathRow->addWidget(workPath, 1);
      pathRow->addWidget(browse);
      folders->addLayout(pathRow);
      // Enabled with its radio (Specified) only.
      workPath->setEnabled(selected == row.value);
      browse->setEnabled(selected == row.value);
      connect(mode, &QButtonGroup::idClicked, this, [=, specified = row.value](int id) {
        workPath->setEnabled(id == specified);
        browse->setEnabled(id == specified);
      });
      connect(workPath, &QLineEdit::textChanged, this,
              saving(row.group, [=] { draft(key, type, workPath->text()); }));
      // Upstream's instruction (IDS_FOLDERS_SET_WORK_PATH_TITLE) as the chooser's caption.
      connect(browse, &QPushButton::clicked, this, [=] {
        const auto dir =
            QFileDialog::getExistingDirectory(this, zpfTr("Specify a location for temporary archive files."),
                                              zpfChooserStart(workPath->text()));
        if (!dir.isEmpty())
          workPath->setText(dir);
      });
    } else if (!std::strcmp(row.kind, "check")) {
      const bool removable = row.group != 0;
      auto *box = check(folders, row.name, row.label,
                        removable ? work.removable_only != 0 : read(row.key, row.type).toBool());
      if (removable) {
        box->setToolTip(zpfTr(
            "Linux kernel removable block devices only. Fixed or unknown storage (including network, overlay and device mapper) uses the output folder. Uncheck to apply the working folder everywhere."));
      } else {
        box->setToolTip(zpfTr(
            "Unchecked: permanently delete after confirmation. Shift+Delete always requests permanent deletion. Trash failures never fall back to permanent deletion."));
      }
      connect(box, &QCheckBox::toggled, this, saving(row.group, [=] { draft(key, type, box->isChecked()); }));
    }
  }
  auto *folderNote = new QLabel(zpfTr(
      "Removable-only uses the kernel block-device flag, not USB transport or mount location. Unknown storage stays in the output folder."));
  folderNote->setWordWrap(true);
  folders->addWidget(folderNote);
  folders->addStretch();
}
// The Editor page: the programs View, Edit and Diff start.
void ZpfOptionsDialog::buildEditorPage(QVBoxLayout *editor, const std::vector<ZpfOptionsRow> &rows) {
  for (const auto &row : rows) {
    if (std::strcmp(row.kind, "program"))
      continue;
    editor->addWidget(new QLabel(zpfTr(row.label)));
    auto *line = new QHBoxLayout;
    auto *edit = new QLineEdit(read(row.key, row.type).toString());
    edit->setObjectName(row.name);
    edit->setLayoutDirection(Qt::LeftToRight);
    auto *b = new QPushButton(zpfTr("..."));
    b->setObjectName(QString(row.name) + "Browse");
    line->addWidget(edit, 1);
    line->addWidget(b);
    editor->addLayout(line);
    connect(edit, &QLineEdit::textChanged, this,
            [this, key = QString(row.key)](const QString &text) { draft(key, ZPFM_SETTING_STRING, text); });
    // As upstream's: the dialog starts at the field's program, and the path
    // chosen replaces the whole command (zpf_command_browse_start, _chosen).
    connect(b, &QPushButton::clicked, this, [=] {
      QByteArray command;
      if (zpfEngineText(edit->text(), &command) != ZPFM_OK)
        command.clear();
      const QByteArray search = zpfEnvironment("PATH").toUtf8();
      const QString start = QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
        return zpf_command_browse_start(command.constData(), search.constData(), out, capacity);
      }));
      const auto file =
          QFileDialog::getOpenFileName(this, zpfTr("Select application"), zpfChooserStart(start));
      QByteArray chosen;
      if (file.isEmpty() || zpfEngineText(file, &chosen) != ZPFM_OK)
        return;
      const QString text = QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
        return zpf_command_browse_chosen(chosen.constData(), out, capacity);
      }));
      if (!text.isEmpty())
        edit->setText(text);
    });
  }
  editor->addStretch();
}
// The Settings page: the panels' preferences and the dictionary limit.
void ZpfOptionsDialog::buildSettingsPage(QVBoxLayout *settings, const std::vector<ZpfOptionsRow> &rows) {
  // The words Linux adds to some of the page's controls.
  const std::map<std::string, const char *> tips = {
      {"IDX_SETTINGS_LARGE_PAGES",
       QT_TRANSLATE_NOOP(
           "7zpfm",
           "After Apply, eligible new engine allocations try reserved Linux hugetlb pages, with ordinary-page fallback. Requires a configured pool and permission; transparent huge pages are not explicit hugetlb support. Existing allocations are unchanged.")},
      {"IDX_SETTINGS_ALTERNATIVE_SELECTION",
       QT_TRANSLATE_NOOP(
           "7zpfm",
           "Keep marks while moving focus. Insert toggles a mark, then advances. Shift selects a range.")},
      {"ZPF_SETTINGS_DRAG_COMPATIBILITY",
       QT_TRANSLATE_NOOP(
           "7zpfm",
           "Leave unchecked for extraction after dropping into Dolphin or compatible KDE applications. Enable for applications that do not accept that drag type.")}};
  for (const auto &row : rows) {
    const QString key = row.key;
    if (!std::strcmp(row.kind, "check")) {
      auto *b = check(settings, row.name, row.label, read(row.key, row.type).toBool());
      connect(b, &QCheckBox::toggled, this, [this, key](bool on) { draft(key, ZPFM_SETTING_BOOL, on); });
      if (const auto tip = tips.find(row.id); tip != tips.end())
        b->setToolTip(zpfTr(tip->second));
      if (!std::strcmp(row.id, "IDX_SETTINGS_ALTERNATIVE_SELECTION"))
        settings->addSpacing(12);
    } else if (!std::strcmp(row.kind, "text")) {
      settings->addSpacing(12);
      settings->addWidget(new QLabel(zpfTr(row.label)));
    } else if (!std::strcmp(row.kind, "limit")) {
      auto *ramRow = new QHBoxLayout;
      auto *mem = new QCheckBox(row.label);
      mem->setObjectName(row.name);
      // Upstream's dictionary limit control: the arrows from least to the RAM
      // less 1 GB, a typed value from 0 (read back as no limit) to 1 << 30,
      // and the RAM after the field (zpf_memory_limit_field).
      auto *spin = new ZpfLimitSpin;
      spin->setObjectName("MemLimit");
      int64_t most = 64, typed = int64_t(1) << 30;
      const auto unit = zpfCoreText(zpf_memory_limit_field, &most, &typed);
      spin->setRange(0, int(typed));
      spin->arrowsLeast = int(row.least);
      spin->arrowsMost = int(most);
      const auto limit = read(row.key, row.type).toLongLong();
      mem->setChecked(limit != 0);
      spin->setValue(mem->isChecked() ? int(qMin<qlonglong>(limit, typed)) : int(row.value));
      ramRow->addWidget(mem);
      ramRow->addWidget(spin);
      ramRow->addWidget(new QLabel(unit));
      ramRow->addStretch();
      settings->addLayout(ramRow);
      spin->setEnabled(mem->isChecked());
      auto saveMemory = [=] {
        draft(key, ZPFM_SETTING_U32, mem->isChecked() ? spin->value() : 0);
      };
      connect(mem, &QCheckBox::toggled, this, [=](bool on) {
        spin->setEnabled(on);
        saveMemory();
      });
      connect(spin, &QSpinBox::valueChanged, this, [=](int) { saveMemory(); });
    }
  }
  auto *memoryNote = new QLabel(zpfTr(
      "Applies to RAR5/RAR7 dictionary requests above 1 GiB. Unchecked uses the 4 GiB handler default. Larger requests are refused. Other formats and total application RAM are not limited."));
  memoryNote->setObjectName("MemoryLimitScope");
  memoryNote->setWordWrap(true);
  settings->addWidget(memoryNote);
  settings->addStretch();
}
// The Language page; tabs says its catalogue errors when it is first shown.
void ZpfOptionsDialog::buildLanguagePage(QVBoxLayout *langPage, const std::vector<ZpfOptionsRow> &rows,
                                         QTabWidget *tabs) {
  if (rows.empty() || std::strcmp(rows[0].kind, "language"))
    return;
  const ZpfOptionsRow &row = rows[0];
  langPage->addWidget(new QLabel(zpfTr(row.label)));
  auto *language = new QComboBox;
  language->setObjectName(row.name);
  // The core's list, as upstream's LangPage (zpf_language_list_open): every
  // catalogue is read, and those that do not load are named in upstream's
  // "Error in Lang file" when the page is first shown.
  const auto stored = read(row.key, row.type).toString();
  // The system's languages unread: no list, and why, as for a list that
  // cannot be made.
  int64_t unread = ZPFM_OK;
  const ZpfCatalogueFolder folder(QString(), ZPFM_OK, stored.toUtf8(), zpfSystemLanguages(&unread));
  ZpfLanguageList *list = nullptr;
  const int64_t listed = unread != ZPFM_OK ? unread : zpf_language_list_open(folder.request(), &list);
  QString errorTitle, errorText;
  // Each entry's info, as upstream's ShowLangInfo shows for the selected one.
  QStringList infos;
  if (listed == ZPFM_OK) {
    for (int64_t k = 0; k < zpf_language_list_count(list); ++k) {
      const QByteArray value = zpfSizedBytes(
          [&](char *out, int64_t capacity) { return zpf_language_list_value(list, k, out, capacity); });
      language->addItem(zpfCoreText(zpf_language_list_label, list, k), QString::fromUtf8(value));
      infos << zpfCoreText(zpf_language_list_info, list, k);
    }
    language->setCurrentIndex(int(zpf_language_list_selected(list)));
    errorTitle = zpfCoreText(zpf_language_list_error_text, list, int64_t(0));
    errorText = zpfCoreText(zpf_language_list_error_text, list, int64_t(1));
    zpf_language_list_close(list);
  } else {
    language->setEnabled(false);
    error_->setText(zpfEngineError(listed));
  }
  if (!errorText.isEmpty()) {
    auto *page = langPage->parentWidget();
    connect(tabs, &QTabWidget::currentChanged, this, [=, shown = false](int index) mutable {
      if (shown || tabs->widget(index) != page)
        return;
      shown = true;
      zpfCritical(this, errorTitle, errorText);
    });
  }
  langPage->addWidget(language);
  auto *info = new QLabel(infos.value(language->currentIndex()));
  info->setObjectName("LanguageInfo");
  info->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  info->setTextFormat(Qt::PlainText);
  info->setTextInteractionFlags(Qt::TextSelectableByMouse);
  auto *infoArea = new QScrollArea;
  infoArea->setWidget(info);
  infoArea->setWidgetResizable(true);
  infoArea->setFrameShape(QFrame::NoFrame);
  langPage->addWidget(infoArea, 1);
  connect(language, &QComboBox::currentIndexChanged, info,
          [=](int index) { info->setText(infos.value(index)); });
  auto *restart = new QLabel(zpfFrontendText(ZPF_FRONTEND_TEXT_LANGUAGE_RESTART));
  restart->setWordWrap(true);
  langPage->addWidget(restart);
  connect(language, &QComboBox::activated, this, [=, key = QString(row.key)](int index) {
    draft(key, ZPFM_SETTING_STRING, language->itemData(index));
  });
}
