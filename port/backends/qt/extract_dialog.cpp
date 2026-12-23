#include "os_names.h"
#include "localisation.h"
#include "plain_message.h"
#include "extract_dialog.h"
#include "engine_text.h"
#include "engine_error.h"
#include "engine_link.h"
#include "../../abi/places/zpfm_places.h"
#include "../../core/os/fatal_exit.hpp"
#include <QMessageBox>
#include <QCoreApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <new>
#include <stdexcept>
ZpfExtractDialog::ZpfExtractDialog(const QString &title, const QString &directory, const QString &name,
                                   QWidget *parent)
    : QDialog(parent) {
  // The model out of memory, outside any operation: the fatal exit
  // (ZpfApplication::notify).
  if (const int opened =
          zpf_extract_open(1, directory.toUtf8().constData(), name.toUtf8().constData(), &model)) {
    if (opened == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    throw std::runtime_error(zpfTr("Extract model unavailable").toStdString());
  }
  setObjectName("extract_dialog");
  title_ = title;
  zpfSetWindowTitle(this, title_);
  auto *outer = new QVBoxLayout(this);
  auto *grid = new QGridLayout;
  outer->addLayout(grid);
  grid->setColumnStretch(0, 1);
  grid->setColumnMinimumWidth(1, 24);
  grid->setColumnStretch(2, 1);
  auto *dest = new QComboBox(this);
  dest->setObjectName("directory");
  dest->setEditable(true);
  dest->setLayoutDirection(Qt::LeftToRight);
  // A box as upstream's CBS_DROPDOWN: no completion, nothing typed listed.
  dest->setInsertPolicy(QComboBox::NoInsert);
  dest->setCompleter(nullptr);
  // Sized by its text, not by the longest folder remembered.
  dest->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  dest->setMinimumContentsLength(40);
  dest->setEditText(directory);
  auto *label = new QLabel(tr("E&xtract to:"), this);
  label->setObjectName("directory_label");
  label->setBuddy(dest);
  grid->addWidget(label, 0, 0, 1, 4);
  grid->addWidget(dest, 1, 0, 1, 3);
  auto *browse = new QPushButton("...", this);
  browse->setObjectName("browse");
  grid->addWidget(browse, 1, 3);
  // A text holding a NUL stays out of the model; OK refuses it. The model
  // out of memory keeps its old text, which the extraction would then read
  // for the folder, the name or the password: the fatal exit.
  connect(dest, &QComboBox::editTextChanged, this, [this](const QString &s) {
    QByteArray bytes;
    if (zpfEngineText(s, &bytes) == ZPFM_OK &&
        zpf_extract_set_text(model, ZPF_E_DIRECTORY, bytes.constData()) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
  });
  // Upstream's "..." (MyBrowseForFolder): its instruction as the chooser's
  // caption, from the box's text.
  connect(browse, &QPushButton::clicked, this, [this, dest] {
    auto s = QFileDialog::getExistingDirectory(this, zpfTr("Specify a location for extracted files."),
                                               zpfChooserStart(dest->currentText()));
    if (!s.isEmpty())
      dest->setEditText(s);
  });
  auto check = [&](const char *id, const QString &text, int option) {
    auto *c = new QCheckBox(text, this);
    c->setObjectName(id);
    int64_t value = 0;
    zpf_extract_get(model, option, &value);
    c->setChecked(value);
    connect(c, &QCheckBox::toggled, this, [this, option](bool b) { zpf_extract_set(model, option, b); });
    return c;
  };
  auto edit = [&](const char *id, int field) {
    auto *e = new QLineEdit(QString::fromUtf8(zpf_extract_text(model, field)), this);
    e->setObjectName(id);
    e->setLayoutDirection(Qt::LeftToRight);
    connect(e, &QLineEdit::textChanged, this, [this, field](const QString &s) {
      QByteArray bytes;
      if (zpfEngineText(s, &bytes) == ZPFM_OK &&
          zpf_extract_set_text(model, field, bytes.constData()) == ZPFM_ERR_NO_MEM)
        zpf::out_of_memory_exit();
    });
    return e;
  };
  auto *splitRow = new QHBoxLayout;
  auto *split = check("split", "", ZPF_E_SPLIT);
  split->setAccessibleName(tr("Separate destination folder name"));
  auto *folder = edit("name", ZPF_E_NAME);
  splitRow->addWidget(split);
  splitRow->addWidget(folder);
  grid->addLayout(splitRow, 2, 0);
  connect(split, &QCheckBox::toggled, folder, &QWidget::setVisible);
  auto combo = [&](const char *id, const QString &text, int option, int row) {
    auto *c = new QComboBox(this);
    c->setObjectName(id);
    for (int i = 0; const char *s = zpf_extract_choice(option, i); i++)
      c->addItem(QCoreApplication::translate("7zpfm", s));
    auto *l = new QLabel(text, this);
    l->setObjectName(QString(id) + "_label");
    l->setBuddy(c);
    grid->addWidget(l, row, 0);
    grid->addWidget(c, row + 1, 0);
    connect(c, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this, option](int i) { zpf_extract_set(model, option, i); });
  };
  combo("path_mode", tr("Path mode:"), ZPF_E_PATH_MODE, 3);
  grid->addWidget(check("elim_dup", tr("Eliminate duplication of root folder"), ZPF_E_ELIM_DUP), 5, 0);
  combo("overwrite_mode", tr("Overwrite mode:"), ZPF_E_OVERWRITE_MODE, 6);
  auto *group = new QGroupBox(tr("Password"), this);
  group->setObjectName("password_group");
  auto *pg = new QVBoxLayout(group);
  auto *password = edit("password", ZPF_E_PASSWORD);
  password->setEchoMode(QLineEdit::Password);
  pg->addWidget(password);
  auto *show = check("show_password", tr("Show Password"), ZPF_E_SHOW_PASSWORD);
  pg->addWidget(show);
  connect(show, &QCheckBox::toggled, this,
          [password](bool b) { password->setEchoMode(b ? QLineEdit::Normal : QLineEdit::Password); });
  grid->addWidget(group, 2, 2, 4, 2);
  zpf_extract_info info;
  zpf_extract_info_get(model, &info);
  auto *security = check("security", tr("Restore file security"), ZPF_E_SECURITY);
  security->setEnabled(info.caps & ZPF_E_CAP_SECURITY);
  security->setToolTip(tr("Windows file security restoration is unavailable on this backend."));
  grid->addWidget(security, 6, 2, 1, 2);
  outer->addSpacing(20);
  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Help, this);
  outer->addWidget(buttons);
  buttons->button(QDialogButtonBox::Ok)->setObjectName("ok");
  buttons->button(QDialogButtonBox::Ok)->setEnabled(info.caps & ZPF_E_CAP_EXECUTE);
  buttons->button(QDialogButtonBox::Help)->setObjectName("help");
  connect(buttons, &QDialogButtonBox::helpRequested, this, [this] { zpfShowHelp(this, "extract"); });
  buttons->button(QDialogButtonBox::Cancel)->setObjectName("cancel");
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  outer->setSizeConstraint(QLayout::SetFixedSize);
}
void ZpfExtractDialog::enableExecution(const ZpfEngineLink *settings) {
  auto *buttons = findChild<QDialogButtonBox *>();
  buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
  // The remembered choices, each read on its own as upstream reads its
  // registry values; running out of memory ends as upstream's does.
  if (settings && ZPF_HAS(settings, settings_get)) {
    if (zpf_extract_load(model, ZPF_CALL(settings, settings_get)) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    for (auto pair : {std::pair<const char *, int>{"path_mode", ZPF_E_PATH_MODE},
                      {"overwrite_mode", ZPF_E_OVERWRITE_MODE}}) {
      int64_t v = 0;
      zpf_extract_get(model, pair.second, &v);
      auto *c = findChild<QComboBox *>(pair.first);
      if (v >= 0 && v < c->count())
        c->setCurrentIndex(static_cast<int>(v));
    }
    for (auto pair : {std::pair<const char *, int>{"split", ZPF_E_SPLIT},
                      {"elim_dup", ZPF_E_ELIM_DUP},
                      {"show_password", ZPF_E_SHOW_PASSWORD}}) {
      int64_t v = 0;
      zpf_extract_get(model, pair.second, &v);
      findChild<QCheckBox *>(pair.first)->setChecked(v != 0);
    }
    // The folder box as upstream's dialog opens: the folder, or with the
    // separate folder off the whole path, the archive's folder included.
    int64_t split = 0;
    zpf_extract_get(model, ZPF_E_SPLIT, &split);
    findChild<QLineEdit *>("name")->setVisible(split != 0);
    const QByteArray folder = zpf_extract_text(model, ZPF_E_DIRECTORY),
                     name = zpf_extract_text(model, ZPF_E_NAME);
    const QByteArray opening = zpfSizedBytes([&](char *out, int64_t capacity) {
      return zpf_extract_open_text(folder.constData(), name.constData(), split, out, capacity);
    });
    if (!opening.isEmpty())
      findChild<QComboBox *>("directory")->setEditText(QString::fromUtf8(opening));
    // The folders extracted to before (Extraction/PathHistory), listed below
    // the proposed folder, which stays the text.
    if (ZPF_HAS(settings, settings_set)) {
      if (zpf_history_load(ZPF_CALL(settings, settings_get), ZPF_HISTORY_EXTRACT, &history_) ==
          ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      auto *dest = findChild<QComboBox *>("directory");
      const QString text = dest->currentText();
      QSignalBlocker blocked(dest);
      for (int64_t i = 0; i < zpf_history_count(history_); ++i)
        dest->addItem(QString::fromUtf8(zpf_history_entry(history_, i)));
      dest->setCurrentIndex(-1);
      dest->setEditText(text);
    }
  }
  connect(buttons, &QDialogButtonBox::accepted, this, [this, settings] {
    // As every password field, it refuses a NUL rather than pass on what
    // precedes it (ZPF_ARCHIVE_PASSWORD_NUL); the folder and name as every
    // typed text (ZPFM_ERR_TEXT_NUL).
    if (findChild<QLineEdit *>("password")->text().contains(QChar(0))) {
      zpfWarning(this, title_, zpfFrontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL));
      return;
    }
    // The name only when it is used (a separate folder), as Swift's.
    auto *dest = findChild<QComboBox *>("directory");
    const bool split = findChild<QCheckBox *>("split")->isChecked();
    QByteArray folder, name;
    if (zpfEngineText(dest->currentText(), &folder) ||
        (split && zpfEngineText(findChild<QLineEdit *>("name")->text(), &name))) {
      zpfWarning(this, title_, zpfEngineTextRefusal());
      return;
    }
    // A choice that cannot be saved does not stop the extraction, as
    // upstream ignores its CInfo::Save; one out of memory ends 7zpfm, as the
    // history's does.
    if (settings && ZPF_HAS(settings, settings_set) &&
        zpf_extract_save(model, ZPF_CALL(settings, settings_set)) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    // The folder typed or picked goes first in the history (the core decides
    // whether the entry chosen last is still picked); out of memory ends.
    if (history_) {
      const int picked = dest->currentIndex();
      if (zpf_history_save_extract(ZPF_CALL(settings, settings_set), history_, folder.constData(),
                                   split ? name.constData() : nullptr, picked) == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
    }
    accept();
  });
}
ZpfExtractDialog::~ZpfExtractDialog() {
  zpf_history_free(history_);
  zpf_extract_close(model);
}
