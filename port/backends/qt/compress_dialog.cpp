#include "os_names.h"
#include "../../abi/parts/zpfm_file_parts.h"
#include "localisation.h"
#include "plain_message.h"
#include "literal_combo.h"
#include "../../abi/text/zpfm_text.h"
#include "../../core/os/fatal_exit.hpp"
#include "compress_dialog.h"
#include "engine_text.h"
#include "engine_error.h"
#include "engine_link.h"
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/places/zpfm_places.h"
#include "../../abi/text/zpfm_text.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QDir>
#include <array>
#include <new>
#include <string>
#include <stdexcept>
#include <vector>
// A choice's caption, read at the size the model says (zpfSizedBytes), as
// GTK's: out of memory throws std::bad_alloc (the fatal exit).
static QString compressionCaption(const zpf_compress *model, int field, int64_t index) {
  QByteArray scratch;
  return QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
    return zpf_compress_choice_text(model, field, index, zpfTextLookup, &scratch, out, capacity);
  }));
}
// A filter of Browse's save dialog: part 0 its label, 1 its patterns.
static QString browseFilter(const zpf_compress *model, int64_t index, int64_t part) {
  QByteArray scratch;
  return QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
    return zpf_compress_browse_filter_text(model, index, part, zpfTextLookup, &scratch, out, capacity);
  }));
}
// Why a check of the dialog's own model failed, in the core's words: the
// dialog links the model alone, without the engine's result table.
static QString checkFailure(int64_t result) {
  return result == ZPFM_ERR_NO_MEM     ? zpfTr("out of memory")
         : result == ZPFM_ERR_TEXT_NUL ? zpfEngineTextRefusal()
                                       : zpfTr("invalid argument");
}
// Read as GTK's checkText reads it: out of memory throws std::bad_alloc (the
// fatal exit, ZpfApplication::notify), and no failure becomes question text.
QString zpfCompressCheckText(const zpf_compress *model, const ZpfCompressDraft *draft, int64_t check,
                             int64_t part) {
  QByteArray scratch;
  return QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
    return zpf_compress_check_text(model, draft, check, part, zpfTextLookup, &scratch, out, capacity);
  }));
}
static const char *ids[] = {"format", "level",   "method",       "dictionary", "word",
                            "solid",  "threads", "memory_limit", "cipher"};
ZpfCompressDialog::ZpfCompressDialog(const QString &archive, int64_t cpus, int64_t ram, QWidget *parent)
    : QDialog(parent) {
  // The model out of memory, outside any operation: the fatal exit
  // (ZpfApplication::notify).
  if (const int opened = zpf_compress_open(1, cpus, ram, &model)) {
    if (opened == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
  }
  zpfSetWindowTitle(this, QDialog::tr("Add to Archive"));
  setObjectName("compress_dialog");
  auto *outer = new QVBoxLayout(this);
  buildArchiveRow(outer, archive);
  auto *columns = new QHBoxLayout;
  outer->addLayout(columns);
  auto *left = new QGridLayout;
  auto *right = new QVBoxLayout;
  columns->addLayout(left, 1);
  columns->addSpacing(24);
  columns->addLayout(right, 1);
  buildLeftColumn(left);
  buildRightColumn(right);
  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Help, this);
  outer->addWidget(buttons);
  buttons->button(QDialogButtonBox::Ok)->setObjectName("ok");
  buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
  buttons->button(QDialogButtonBox::Help)->setObjectName("help");
  connect(buttons, &QDialogButtonBox::helpRequested, this, [this] { zpfShowHelp(this, "compress"); });
  buttons->button(QDialogButtonBox::Cancel)->setObjectName("cancel");
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  refresh();
  outer->setSizeConstraint(QLayout::SetFixedSize);
}
// The archive's row: its folder, its name with the archives used before, and
// Browse.
void ZpfCompressDialog::buildArchiveRow(QVBoxLayout *outer, const QString &archive) {
  auto *top = new QGridLayout;
  const QFileInfo archiveInfo(archive);
  auto *folder = new QLabel(archiveInfo.absolutePath() + "/", this);
  folder->setTextFormat(Qt::PlainText);
  folder->setObjectName("archive_folder");
  folder->setLayoutDirection(Qt::LeftToRight);
  top->addWidget(folder, 0, 1, 1, 2);
  auto *name = new QComboBox(this);
  name->setObjectName("archive");
  name->setEditable(true);
  name->setLayoutDirection(Qt::LeftToRight);
  // A box as upstream's CBS_DROPDOWN: no completion, nothing typed listed.
  name->setInsertPolicy(QComboBox::NoInsert);
  name->setCompleter(nullptr);
  // Sized by its text, not by the longest archive remembered.
  name->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  name->setMinimumContentsLength(40);
  // The proposed name is the box's text; its list holds the archives used
  // before (enableExecution), as upstream's.
  name->setEditText(archiveInfo.fileName());
  auto *browse = new QPushButton("...", this);
  browse->setObjectName("browse");
  auto *archiveLabel = new QLabel(QDialog::tr("&Archive:"), this);
  archiveLabel->setBuddy(name);
  top->addWidget(archiveLabel, 1, 0);
  top->addWidget(name, 1, 1);
  top->addWidget(browse, 1, 2);
  connect(browse, &QPushButton::clicked, this, [this, name, folder] {
    // As upstream's Browse, an incorrect archive path is reported first; the
    // save dialog starts at the name as typed, made whole.
    int64_t failure = 0;
    const auto start = archivePath(&failure, false);
    if (start.isEmpty()) {
      zpfWarning(this, QDialog::tr("Add to Archive"),
                 failure == ZPFM_ERR_NO_MEM || failure == ZPFM_ERR_TEXT_NUL
                     ? checkFailure(failure)
                     : zpfCompressCheckText(nullptr, nullptr, ZPF_COMPRESS_CHECK_PATH, 1));
      return;
    }
    // The core's filters (a format's, every format's archives, all files),
    // the selected format's first; a replaced file is not asked about, as
    // upstream's dialog does not ask.
    int64_t count = 0, initial = 0;
    zpf_compress_browse_filters(model, &count, &initial);
    QStringList filters, labels;
    for (int64_t i = 0; i < count; ++i) {
      labels << browseFilter(model, i, 0);
      filters << labels.last() + " (" + browseFilter(model, i, 1) + ")";
    }
    QFileDialog dialog(this, QDialog::tr("Browse"));
    dialog.setObjectName("browse_dialog");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setOption(QFileDialog::DontConfirmOverwrite);
    dialog.setOption(QFileDialog::HideNameFilterDetails);
    dialog.setNameFilters(filters);
    if (initial >= 0 && initial < filters.size())
      dialog.selectNameFilter(filters[int(initial)]);
    dialog.selectFile(zpfChooserStart(start));
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
      return;
    // The extension its format's filter adds, and the format it selects, as
    // the history's pick: the format first, then the path's folder and name.
    QByteArray chosen;
    if (const int64_t refused = zpfEngineText(dialog.selectedFiles().first(), &chosen)) {
      zpfWarning(this, QDialog::tr("Add to Archive"), checkFailure(refused));
      return;
    }
    int64_t format = -1;
    // The filter chosen: Qt 6.2 gives its label alone (simplified) while the
    // patterns are hidden, later versions the whole filter.
    const QString selected = dialog.selectedNameFilter();
    int64_t filter = filters.indexOf(selected);
    for (int64_t i = 0; filter < 0 && i < labels.size(); ++i)
      if (labels[int(i)].simplified() == selected.simplified())
        filter = i;
    // Out of memory throws std::bad_alloc; another failure picks nothing.
    const QByteArray out = zpfSizedBytes([&](char *buffer, int64_t capacity) {
      return zpf_compress_browse_path(model, chosen.constData(), filter < 0 ? count - 1 : filter, &format,
                                      buffer, capacity);
    });
    if (out.isEmpty())
      return;
    if (format >= 0)
      combos[ZPF_C_FORMAT]->setCurrentIndex(int(format));
    showArchivePath(folder, name, out);
  });
  outer->addLayout(top);
}
// An archive picked from the history or with Browse in the fields, once its
// format is selected: its folder and name (zpf_compress_path_parts, upstream's
// SetArcPathFields).
void ZpfCompressDialog::showArchivePath(QLabel *folder, QComboBox *name, const QByteArray &path) {
  const auto part = [&](int64_t which) {
    return QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
      return zpf_compress_path_parts(path.constData(), which, out, capacity);
    }));
  };
  folder->setText(part(0));
  name->setEditText(part(1));
}
// A field's combo box and its label, in row of grid.
void ZpfCompressDialog::combo(int field, QGridLayout *grid, int row, const QString &label) {
  auto *c = new ZpfLiteralComboBox(this);
  c->setObjectName(ids[field]);
  combos[field] = c;
  auto *l = new QLabel(label, this);
  l->setObjectName(QString(ids[field]) + "_label");
  l->setBuddy(c);
  grid->addWidget(l, row, 0);
  grid->addWidget(c, row, 1);
  connect(c, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, field](int i) {
    if (i < 0)
      return;
    // The model keeps the choices of the format left and restores the new
    // one's, as upstream's dialog (zpf_compress_select).
    const QString previous = choice(ZPF_C_FORMAT);
    const int chosen = zpf_compress_select(model, field, i);
    // The model out of memory keeps its old choice, which OK would build
    // from under the one the box shows: the fatal exit.
    if (chosen == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (!chosen) {
      refresh();
      if (field == ZPF_C_FORMAT)
        formatChanged(previous);
    }
  });
}
// The left column: the compression fields, the memory, the volumes, the
// parameters and Options.
void ZpfCompressDialog::buildLeftColumn(QGridLayout *left) {
  const char *labels[] = {QT_TRANSLATE_NOOP("QDialog", "Archive &format:"),
                          QT_TRANSLATE_NOOP("QDialog", "Compression &level:"),
                          QT_TRANSLATE_NOOP("QDialog", "Compression &method:"),
                          QT_TRANSLATE_NOOP("QDialog", "&Dictionary size:"),
                          QT_TRANSLATE_NOOP("QDialog", "&Word size:"),
                          QT_TRANSLATE_NOOP("QDialog", "&Solid Block size:"),
                          QT_TRANSLATE_NOOP("QDialog", "Number of CPU &threads:")};
  for (int f = 0; f <= ZPF_C_THREADS; f++)
    combo(f, left, f, QDialog::tr(labels[f]));
  auto *cpu = new QLabel(QString::fromUtf8(zpf_compress_cpus_text(model)), this);
  cpu->setObjectName("hardware_threads");
  left->addWidget(cpu, 6, 2);
  combo(ZPF_C_MEM_LIMIT, left, 7, QDialog::tr("Memory usage for Compressing:"));
  auto *comp = new QLabel(this);
  comp->setObjectName("compress_memory");
  left->addWidget(comp, 8, 0, 1, 3);
  auto *decLabel = new QLabel(QDialog::tr("Memory usage for Decompressing:"), this);
  decLabel->setObjectName("decompress_memory_label");
  left->addWidget(decLabel, 9, 0);
  auto *dec = new QLabel(this);
  dec->setObjectName("decompress_memory");
  left->addWidget(dec, 9, 1, 1, 2);
  auto *volLabel = new QLabel(QDialog::tr("Split to &volumes, bytes:"), this);
  left->addWidget(volLabel, 10, 0, 1, 3);
  auto *vol = new QComboBox(this);
  vol->setObjectName("volumes");
  vol->setEditable(true);
  vol->setLayoutDirection(Qt::LeftToRight);
  // Upstream's presets (SplitUtils.cpp); text after a size's unit is ignored.
  vol->addItem(QString());
  for (int64_t i = 0;; ++i) {
    const QByteArray choice =
        zpfSizedBytes([i](char *out, int64_t capacity) { return zpf_volume_size_choice(i, out, capacity); });
    if (choice.isEmpty())
      break;
    vol->addItem(QString::fromUtf8(choice));
  }
  volLabel->setBuddy(vol);
  left->addWidget(vol, 11, 0, 1, 3);
  connect(vol, &QComboBox::currentTextChanged, this, [this] {
    if (execution_)
      refresh();
  });
  left->addWidget(new QLabel(QDialog::tr("Parameters:"), this), 12, 0, 1, 3);
  auto *params = new QLineEdit(this);
  params->setObjectName("parameters");
  params->setLayoutDirection(Qt::LeftToRight);
  left->addWidget(params, 13, 0, 1, 3);
  // The model keeps the text for its format; OK sets it again, and says when
  // it cannot. The model out of memory would show its old text again at a
  // format change, the edit lost: the fatal exit.
  connect(params, &QLineEdit::textChanged, this, [this](const QString &text) {
    QByteArray bytes;
    if (zpfEngineText(text, &bytes) == ZPFM_OK &&
        zpf_compress_set_text(model, ZPF_C_TEXT_PARAMETERS, bytes.constData()) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (execution_)
      refresh();
  });
  auto *opts = new QPushButton(QDialog::tr("Options"), this);
  opts->setObjectName("options_button");
  opts->setEnabled(false);
  left->addWidget(opts, 14, 0);
  // What the Options dialog sets, as upstream's summary beside the button.
  auto *summary = new QLabel(this);
  summary->setObjectName("options_summary");
  summary->setTextFormat(Qt::PlainText);
  left->addWidget(summary, 14, 1, 1, 2);
  connect(opts, &QPushButton::clicked, this, &ZpfCompressDialog::editAdvanced);
}
// The right column: the update and path modes, the options and the
// encryption.
void ZpfCompressDialog::buildRightColumn(QVBoxLayout *right) {
  auto *modes = new QGridLayout;
  right->addLayout(modes);
  auto mode = [&](int row, const char *id, const QString &label, QStringList choices) {
    auto *c = new QComboBox(this);
    c->setObjectName(id);
    c->addItems(choices);
    auto *l = new QLabel(label, this);
    l->setBuddy(c);
    modes->addWidget(l, row, 0);
    modes->addWidget(c, row, 1);
  };
  mode(0, "update", QDialog::tr("&Update mode:"),
       {QDialog::tr("Add and replace files"), QDialog::tr("Update and add files"),
        QDialog::tr("Freshen existing files"), QDialog::tr("Synchronize files")});
  mode(1, "path", QDialog::tr("Path mode:"),
       {QDialog::tr("Relative pathnames"), QDialog::tr("Full pathnames"), QDialog::tr("Absolute pathnames")});
  auto *options = new QGroupBox(QDialog::tr("Options"), this);
  options->setObjectName("options_group");
  auto *og = new QVBoxLayout(options);
  right->addWidget(options);
  auto check = [&](const char *id, const QString &text, QBoxLayout *layout) {
    auto *c = new QCheckBox(text, this);
    c->setObjectName(id);
    layout->addWidget(c);
    return c;
  };
  auto *sfx = check("sfx", QDialog::tr("Create SF&X archive"), og);
  sfx->setEnabled(false);
  sfx->setToolTip(QDialog::tr("No portable self-extracting module is available."));
  check("shared", QDialog::tr("Compress shared files"), og);
  check("delete", QDialog::tr("Delete files after compression"), og);
  auto *encryption = new QGroupBox(QDialog::tr("Encryption"), this);
  encryption->setObjectName("encryption");
  auto *eg = new QVBoxLayout(encryption);
  right->addWidget(encryption);
  auto password = [&](const char *id, const QString &label) {
    auto *e = new QLineEdit(this);
    e->setObjectName(id);
    e->setEchoMode(QLineEdit::Password);
    auto *l = new QLabel(label, this);
    l->setObjectName(QString(id) + "_label");
    l->setBuddy(e);
    eg->addWidget(l);
    eg->addWidget(e);
    return e;
  };
  auto *p1 = password("password", QDialog::tr("Enter &password:"));
  auto *p2 = password("reenter", QDialog::tr("Reenter password:"));
  auto *show = check("show_password", QDialog::tr("Show Password"), eg);
  // As upstream's UpdatePasswordControl: the password shown, and the field
  // that repeats it hidden (it is not compared then).
  connect(show, &QCheckBox::toggled, this, [this, p1, p2](bool shown) {
    zpf_compress_set_flag(model, ZPF_C_FLAG_SHOW_PASSWORD, shown ? 1 : 0);
    p1->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
    p2->setVisible(!shown);
    findChild<QLabel *>("reenter_label")->setVisible(!shown);
  });
  auto *cipherGrid = new QGridLayout;
  eg->addLayout(cipherGrid);
  combo(ZPF_C_CIPHER, cipherGrid, 0, QDialog::tr("&Encryption method:"));
  auto *headers = check("headers", QDialog::tr("Encrypt file &names"), eg);
  connect(headers, &QCheckBox::toggled, this,
          [this](bool on) { zpf_compress_set_flag(model, ZPF_C_FLAG_ENCRYPT_HEADERS, on ? 1 : 0); });
  right->addStretch();
}
ZpfArchiveAdvanced ZpfCompressDialog::advanced(int64_t *storeLinks) const {
  ZpfArchiveAdvanced value{1, sizeof(ZpfArchiveAdvanced), 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr};
  int64_t links = 0;
  zpf_compress_advanced(model, &value, &links);
  if (storeLinks)
    *storeLinks = links;
  value.delete_sources = findChild<QCheckBox *>("delete")->isChecked();
  value.path_mode = findChild<QComboBox *>("path")->currentIndex();
  return value;
}
// A text of the core's for the Options dialog, in the user's words.
template <typename Fn> static QString optionsText(Fn text) {
  QByteArray scratch;
  return QString::fromUtf8(
      zpfSizedBytes([&](char *out, int64_t capacity) { return text(&scratch, out, capacity); }));
}
// The Options dialog, as upstream's COptionsDialog: what it shows and each
// click are the core's (zpf_compress_options_view, zpf_compress_options_edit);
// its OK gives the model the choices, which the Add dialog's OK saves.
void ZpfCompressDialog::editAdvanced() {
  QDialog dialog(this);
  dialog.setObjectName("advanced_options");
  zpfSetWindowTitle(&dialog, QDialog::tr("Options"));
  auto *layout = new QVBoxLayout(&dialog);
  ZpfCompressOptions edited{};
  edited.struct_size = sizeof edited;
  if (zpf_compress_options(model, &edited))
    throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
  std::array<QWidget *, ZPF_OPT_COUNT> controls{};
  auto *ntfs = new QGroupBox(QDialog::tr("NTFS"), &dialog);
  ntfs->setObjectName("advanced_ntfs");
  auto *links = new QVBoxLayout(ntfs);
  layout->addWidget(ntfs);
  auto check = [&](int control, const char *id, const QString &label, QLayout *into,
                   const QString &reason = QString()) {
    auto *c = new QCheckBox(label, &dialog);
    c->setObjectName(id);
    c->setToolTip(reason);
    if (into)
      into->addWidget(c);
    controls[size_t(control)] = c;
    return c;
  };
  check(ZPF_OPT_SYM_LINKS, "advanced_symlinks", QDialog::tr("Store symbolic links"), links);
  check(ZPF_OPT_HARD_LINKS, "advanced_hardlinks", QDialog::tr("Store hard links"), links);
  check(ZPF_OPT_ALT_STREAMS, "advanced_ads", QDialog::tr("Store alternate data streams"), links,
        QDialog::tr("Windows alternate data streams are unavailable on Linux."));
  check(
      ZPF_OPT_SECURITY, "advanced_security", QDialog::tr("Store file security"), links,
      QDialog::tr(
          "Windows security descriptors and POSIX ACL preservation are unavailable. Basic POSIX mode bits are stored where supported."));
  // The line naming what the times apply to (IDT_COMPRESS_TIME_INFO).
  auto *info =
      new QLabel(optionsText([&](QByteArray *scratch, char *out, int64_t capacity) {
                   return zpf_compress_options_info_text(model, zpfTextLookup, scratch, out, capacity);
                 }),
                 &dialog);
  info->setObjectName("advanced_time_info");
  info->setTextFormat(Qt::PlainText);
  layout->addWidget(info);
  auto *time = new QGroupBox(QDialog::tr("Time"), &dialog);
  time->setObjectName("advanced_time");
  auto *grid = new QGridLayout(time);
  layout->addWidget(time);
  // Each row: a set box (":") and its value, as upstream's.
  auto row = [&](int set, int value, const char *id, QWidget *shown) {
    const int at = grid->rowCount();
    auto *box = check(set, (std::string(id) + "_set").c_str(), QStringLiteral(":"), nullptr);
    grid->addWidget(box, at, 0);
    grid->addWidget(shown, at, 1);
    controls[size_t(value)] = shown;
  };
  auto *precisionRow = new QWidget(&dialog);
  auto *precisionLayout = new QHBoxLayout(precisionRow);
  precisionLayout->setContentsMargins(0, 0, 0, 0);
  auto *precisionLabel = new QLabel(QDialog::tr("Timestamp precision:"), precisionRow);
  auto *precision = new ZpfLiteralComboBox(precisionRow);
  precision->setObjectName("advanced_precision");
  precisionLabel->setBuddy(precision);
  precisionLayout->addWidget(precisionLabel);
  precisionLayout->addWidget(precision, 1);
  row(ZPF_OPT_PRECISION_SET, ZPF_OPT_PRECISION, "advanced_precision", precisionRow);
  const std::pair<std::array<int, 2>, std::pair<const char *, QString>> times[] = {
      {{ZPF_OPT_MTIME_SET, ZPF_OPT_MTIME}, {"advanced_mtime", QDialog::tr("Store modification time")}},
      {{ZPF_OPT_CTIME_SET, ZPF_OPT_CTIME}, {"advanced_ctime", QDialog::tr("Store creation time")}},
      {{ZPF_OPT_ATIME_SET, ZPF_OPT_ATIME}, {"advanced_atime", QDialog::tr("Store last access time")}},
      {{ZPF_OPT_LATEST_SET, ZPF_OPT_LATEST},
       {"advanced_latest", QDialog::tr("Set archive time to latest file time")}}};
  for (const auto &[ids, text] : times) {
    auto *value = check(ids[1], text.first, text.second, nullptr);
    row(ids[0], ids[1], text.first, value);
  }
  check(ZPF_OPT_PRESERVE_ATIME, "advanced_preserve_atime",
        QDialog::tr("Do not change source files last access time"), layout);
  // The precisions the format lists, in upstream's words.
  ZpfCompressOptionsView view{};
  view.struct_size = sizeof view;
  if (zpf_compress_options_view(model, &edited, &view))
    throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
  for (int64_t i = 0; i < view.precision_count; ++i)
    precision->addItem(optionsText([&](QByteArray *scratch, char *out, int64_t capacity) {
                         return zpf_compress_precision_text(view.precisions[i], zpfTextLookup, scratch, out,
                                                            capacity);
                       }),
                       int(view.precisions[i]));
  // What the dialog shows for the choices as they are now.
  auto show = [&] {
    if (zpf_compress_options_view(model, &edited, &view))
      throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
    for (int control = 0; control < ZPF_OPT_COUNT; ++control) {
      QWidget *c = controls[size_t(control)];
      const int64_t bit = INT64_C(1) << control;
      c->setVisible(view.shown & bit);
      c->setEnabled(view.enabled & bit);
      if (auto *box = qobject_cast<QCheckBox *>(c)) {
        QSignalBlocker blocked(box);
        box->setChecked(view.checked & bit);
      }
    }
    precision->setEnabled(view.enabled & (INT64_C(1) << ZPF_OPT_PRECISION));
    QSignalBlocker blocked(precision);
    precision->setCurrentIndex(int(view.precision_selected));
    ntfs->setVisible(view.shown & ((INT64_C(1) << ZPF_OPT_SYM_LINKS) | (INT64_C(1) << ZPF_OPT_HARD_LINKS) |
                                   (INT64_C(1) << ZPF_OPT_ALT_STREAMS) | (INT64_C(1) << ZPF_OPT_SECURITY)));
  };
  // A click as the core takes it, then the dialog shown again.
  auto edit = [&](int control, int64_t value) {
    if (zpf_compress_options_edit(model, &edited, control, value))
      throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
    show();
  };
  for (int control = 0; control < ZPF_OPT_COUNT; ++control)
    if (auto *box = qobject_cast<QCheckBox *>(controls[size_t(control)]))
      connect(box, &QCheckBox::toggled, &dialog, [&, control](bool on) { edit(control, on ? 1 : 0); });
  connect(precision, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [&](int index) {
    if (index >= 0)
      edit(ZPF_OPT_PRECISION, precision->itemData(index).toInt());
  });
  show();
  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Help, &dialog);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::helpRequested, &dialog,
          [&dialog] { zpfShowHelp(&dialog, "compress-options"); });
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->setSizeConstraint(QLayout::SetFixedSize);
  if (dialog.exec() != QDialog::Accepted)
    return;
  if (zpf_compress_set_options(model, &edited))
    throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
  showOptions();
}
// The summary beside Options (the core's, upstream's notation).
void ZpfCompressDialog::showOptions() {
  const QByteArray text = zpfSizedBytes(
      [this](char *out, int64_t capacity) { return zpf_compress_options_text(model, out, capacity); });
  findChild<QLabel *>("options_summary")->setText(QString::fromUtf8(text));
}
ZpfCompressDialog::~ZpfCompressDialog() {
  zpf_history_free(history_);
  zpf_compress_close(model);
}
QString ZpfCompressDialog::choice(int field) const {
  int64_t count = 0, selected = 0, enabled = 0;
  zpf_compress_field(model, field, &count, &selected, &enabled);
  return QString::fromUtf8(zpf_compress_choice(model, field, selected));
}
zpf_compress_info ZpfCompressDialog::info() const {
  zpf_compress_info value{};
  zpf_compress_info_get(model, &value);
  return value;
}
int ZpfCompressDialog::properties(bool encrypt, zpf_compress_parameter_fn sinkFn, void *user,
                                  char *diagnostic, int64_t capacity) const {
  QByteArray scratch;
  return zpf_compress_properties_text(model, encrypt ? 1 : 0, sinkFn, user, diagnostic, capacity,
                                      zpfTextLookup, &scratch);
}
// The archive the typed name gives, as upstream's GetFinalPath_Smart (shared
// core rule): relative to the folder, the format's extension added to a name
// without a dot unless withExtension is false (Browse starts there). Empty for
// an incorrect archive path.
QString ZpfCompressDialog::archivePath(int64_t *failure, bool withExtension) const {
  const auto format = choice(ZPF_C_FORMAT).toUtf8();
  const char *extension = withExtension ? zpf_archive_extension(format.constData()) : "";
  const auto folder = findChild<QLabel *>("archive_folder")->text().toUtf8();
  QByteArray name;
  const int64_t typed = zpfEngineText(findChild<QComboBox *>("archive")->currentText(), &name);
  if (failure)
    *failure = typed;
  if (typed != ZPFM_OK || !extension)
    return {};
  const auto length = zpf_archive_final_path(folder.constData(), name.constData(), extension, nullptr, 0);
  if (length < 0) {
    if (failure)
      *failure = length;
    return {};
  }
  QByteArray out(length + 1, '\0');
  if (zpf_archive_final_path(folder.constData(), name.constData(), extension, out.data(), out.size()) !=
      length) {
    if (failure)
      *failure = ZPFM_ERR_NO_MEM;
    return {};
  }
  out.truncate(length);
  return QString::fromUtf8(out);
}
void ZpfCompressDialog::setSingleFileInput(bool singleFile, const QString &original) {
  if (const int singled = zpf_compress_set_single_file(model, singleFile ? 1 : 0)) {
    if (singled == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    throw std::runtime_error(zpfTr("Compression model unavailable").toStdString());
  }
  original_ = singleFile ? original : QString();
  refresh();
}
// The archive's name after a format change, as upstream's SetArchiveName2
// (shared core rule); the format's own Parameters text and Options choices
// (the model's) are shown.
// previous is empty when the dialog opens: the proposal (made for the format
// in forced_, 7z unless forced) gives its stem, as 7zFM proposes the name
// without an extension (CreateArchiveName); a name of another extension is
// the caller's own and is kept.
void ZpfCompressDialog::formatChanged(const QString &previous) {
  {
    auto *params = findChild<QLineEdit *>("parameters");
    QSignalBlocker blocked(params);
    params->setText(QString::fromUtf8(zpf_compress_text(model, ZPF_C_TEXT_PARAMETERS)));
  }
  refresh();
  if (!execution_)
    return;
  auto *name = findChild<QComboBox *>("archive");
  QString shown = name->currentText();
  if (previous.isEmpty()) {
    const QString suffix = QString(".") + QString::fromUtf8(zpf_archive_extension(proposedFor_.toUtf8()));
    if (!shown.endsWith(suffix, Qt::CaseInsensitive))
      return;
    shown.chop(suffix.size());
  }
  QByteArray text, before;
  if (zpfEngineText(shown, &text) != ZPFM_OK || zpfEngineText(previous, &before) != ZPFM_OK)
    return;
  const auto file = original_.toUtf8();
  const char *one = original_.isEmpty() ? nullptr : file.constData();
  // As GTK's: out of memory throws std::bad_alloc; another failure keeps the name.
  const QByteArray out = zpfSizedBytes([&](char *buffer, int64_t capacity) {
    return zpf_compress_archive_name(model, text.constData(), before.isEmpty() ? nullptr : before.constData(),
                                     one, buffer, capacity);
  });
  if (!out.isEmpty())
    name->setEditText(QString::fromUtf8(out));
}
// The dialog's fields as the core's checks read them; the byte arrays hold
// the text until the draft is used. The passwords go with their lengths, so
// the core refuses a NUL in one in its own words; another typed field holding
// a NUL fails the draft (*typed, ZPFM_ERR_TEXT_NUL).
ZpfCompressDraft ZpfCompressDialog::draft(QByteArray &password, QByteArray &reenter, QByteArray &folder,
                                          QByteArray &name, QByteArray &volumes, int64_t *typed) const {
  folder = findChild<QLabel *>("archive_folder")->text().toUtf8();
  password = findChild<QLineEdit *>("password")->text().toUtf8();
  reenter = findChild<QLineEdit *>("reenter")->text().toUtf8();
  auto *field = findChild<QComboBox *>("volumes");
  *typed = zpfEngineText(findChild<QComboBox *>("archive")->currentText(), &name);
  if (*typed == ZPFM_OK && !email_)
    *typed = zpfEngineText(field->currentText(), &volumes);
  return {ZPF_COMPRESS_ABI_VERSION,
          sizeof(ZpfCompressDraft),
          folder.constData(),
          name.constData(),
          password.constData(),
          reenter.constData(),
          password.size(),
          reenter.size(),
          volumes.constData(),
          findChild<QComboBox *>("update")->currentIndex(),
          findChild<QCheckBox *>("delete")->isChecked() ? 1 : 0,
          email_ ? ZPF_COMPRESS_EMAIL : ZPF_COMPRESS_DIALOG};
}
// Compress and email: no volumes, and the archive is made elsewhere.
void ZpfCompressDialog::setEmail() {
  email_ = true;
  // The model offers no volumes for it (ZPF_C_FLAG_EMAIL).
  zpf_compress_set_flag(model, ZPF_C_FLAG_EMAIL, 1);
  auto *volumes = findChild<QComboBox *>("volumes");
  volumes->setEnabled(false);
  volumes->hide();
}
void ZpfCompressDialog::enableExecution(const ZpfEngineLink *settings, const QString &forcedFormat) {
  settings_ = settings;
  // The remembered choices, as upstream's dialog reads them (each value on its
  // own); a forced format then gets its own. Without a store each format still
  // keeps its choices while the dialog is open.
  const ZpfCompressSettingsGet none = [](const char *, int64_t, ZpfmSetting *, char *, int64_t) -> int64_t {
    return ZPFM_ERR_NOT_FOUND;
  };
  const ZpfCompressSettingsGet get =
      settings_ && ZPF_HAS(settings_, settings_get) ? ZPF_CALL(settings_, settings_get) : none;
  if (zpf_compress_load(model, get) == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  // The archives used before (Compression/ArcHistory), listed below the
  // proposed name, which stays the text.
  if (settings_ && ZPF_HAS(settings_, settings_get) && ZPF_HAS(settings_, settings_set)) {
    if (zpf_history_load(get, ZPF_HISTORY_ARCHIVE, &history_) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    auto *name = findChild<QComboBox *>("archive");
    const QString text = name->currentText();
    QSignalBlocker blocked(name);
    for (int64_t i = 0; i < zpf_history_count(history_); ++i)
      name->addItem(QString::fromUtf8(zpf_history_entry(history_, i)));
    name->setCurrentIndex(-1);
    name->setEditText(text);
    // As upstream's CBN_SELCHANGE: the format the archive's extension names
    // (ArcPath_WasChanged), then its folder and name (SetArcPathFields).
    connect(name, qOverload<int>(&QComboBox::activated), this, [this, name](int index) {
      const QByteArray path = name->itemText(index).toUtf8();
      int64_t format = -1;
      if (zpf_compress_format_for_path(model, path.constData(), &format) == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      if (format >= 0)
        combos[ZPF_C_FORMAT]->setCurrentIndex(int(format));
      showArchivePath(findChild<QLabel *>("archive_folder"), name, path);
    });
  }
  execution_ = true;
  // The name proposed was for 7z, or for the forced format.
  proposedFor_ = forcedFormat.isEmpty() ? QStringLiteral("7z") : forcedFormat;
  // Selected in the model, which the controls show from refresh().
  if (!forcedFormat.isEmpty()) {
    int64_t count = 0, selected = 0, enabled = 0;
    if (zpf_compress_field(model, ZPF_C_FORMAT, &count, &selected, &enabled))
      throw std::bad_alloc();
    for (int64_t i = 0; i < count; ++i)
      if (forcedFormat == QString::fromUtf8(zpf_compress_choice(model, ZPF_C_FORMAT, i))) {
        // The format already chosen keeps its choices, as the list's own
        // selection does.
        if (i != selected && zpf_compress_select(model, ZPF_C_FORMAT, i))
          throw std::bad_alloc();
        break;
      }
  }
  {
    auto *params = findChild<QLineEdit *>("parameters");
    QSignalBlocker blocked(params);
    params->setText(QString::fromUtf8(zpf_compress_text(model, ZPF_C_TEXT_PARAMETERS)));
  }
  findChild<QCheckBox *>("show_password")
      ->setChecked(zpf_compress_flag(model, ZPF_C_FLAG_SHOW_PASSWORD) == 1);
  {
    auto *headers = findChild<QCheckBox *>("headers");
    QSignalBlocker blocked(headers);
    headers->setChecked(zpf_compress_flag(model, ZPF_C_FLAG_ENCRYPT_HEADERS) == 1);
  }
  refresh();
  formatChanged(QString());
  findChild<QPushButton *>("options_button")->setEnabled(true);
  findChild<QCheckBox *>("shared")->setChecked(true);
  findChild<QCheckBox *>("shared")->setEnabled(false);
  findChild<QCheckBox *>("shared")->setToolTip(zpfFrontendText(ZPF_FRONTEND_TEXT_SHARED_FILES));
  auto *buttons = findChild<QDialogButtonBox *>();
  buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    // The Parameters text the checks read is the field's.
    QByteArray parameters;
    if (const int64_t r = zpfEngineText(findChild<QLineEdit *>("parameters")->text(), &parameters)) {
      zpfWarning(this, QDialog::tr("Add to Archive"), checkFailure(r));
      return;
    }
    if (zpf_compress_set_text(model, ZPF_C_TEXT_PARAMETERS, parameters.constData()))
      zpf::out_of_memory_exit();
    // OK's checks and questions in the core's order (upstream's, then
    // 7zpfm's own): a refusal or anything but Yes keeps the dialog open.
    QByteArray password, reenter, folder, name, volumes;
    int64_t typed = ZPFM_OK;
    const auto fields = draft(password, reenter, folder, name, volumes, &typed);
    if (typed != ZPFM_OK) {
      zpfWarning(this, QDialog::tr("Add to Archive"), checkFailure(typed));
      return;
    }
    for (int64_t from = 0;;) {
      ZpfCompressStep step{};
      if (const int64_t r = zpf_compress_check(model, &fields, from, &step)) {
        zpfWarning(this, QDialog::tr("Add to Archive"), checkFailure(r));
        return;
      }
      if (step.kind == ZPF_COMPRESS_DONE)
        break;
      const QString title = zpfCompressCheckText(model, &fields, step.check, 0),
                    message = zpfCompressCheckText(model, &fields, step.check, 1);
      if (step.kind == ZPF_COMPRESS_REFUSE) {
        zpfWarning(this, title, message);
        return;
      }
      const bool yes = step.yes ? zpfQuestion(this, title, message,
                                              QMessageBox::Yes | QMessageBox::No |
                                                  (step.cancel ? QMessageBox::Cancel : QMessageBox::NoButton),
                                              QMessageBox::Yes) == QMessageBox::Yes
                                : confirmCompression(title, message);
      if (!yes)
        return;
      from = step.check + 1;
    }
    // As upstream's dialog ignores the result of saving its choices
    // (CompressDialog.cpp), a failed save does not stop the compression; one
    // out of memory ends 7zpfm, as the history's does. The archive's path, as
    // typed, goes first in the history.
    if (settings_ && ZPF_HAS(settings_, settings_set)) {
      if (zpf_compress_save(model, ZPF_CALL(settings_, settings_set)) == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      if (history_ && zpf_history_save_archive(ZPF_CALL(settings_, settings_set), history_,
                                               folder.constData(), name.constData()) == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
    }
    accept();
  });
}
void ZpfCompressDialog::refresh() {
  for (int f = 0; f < ZPF_C_FIELD_COUNT; f++) {
    QSignalBlocker blocked(combos[f]);
    int64_t count, selected, enabled;
    zpf_compress_field(model, f, &count, &selected, &enabled);
    combos[f]->clear();
    for (int64_t i = 0; i < count; i++)
      combos[f]->addItem(compressionCaption(model, f, i));
    combos[f]->setCurrentIndex(int(selected));
    combos[f]->setEnabled(enabled);
  }
  zpf_compress_info info;
  zpf_compress_info_get(model, &info);
  findChild<QLabel *>("compress_memory")->setText(QString::fromUtf8(info.compress_text));
  findChild<QLabel *>("decompress_memory")->setText(QString::fromUtf8(info.decompress_text));
  for (const char *id : {"memory_limit", "memory_limit_label", "compress_memory", "decompress_memory",
                         "decompress_memory_label"})
    findChild<QWidget *>(id)->setVisible(info.caps & ZPF_C_MEMORY);
  if (execution_) {
    // What the format offers, from the core (volumes, update modes: every
    // format offers both, as upstream's dialog). The path mode is offered for
    // every format, as upstream's dialog offers it.
    auto *update = findChild<QComboBox *>("update");
    auto *volumes = findChild<QComboBox *>("volumes");
    volumes->setEnabled(info.caps & ZPF_C_VOLUMES);
    if (!(info.caps & ZPF_C_VOLUMES)) {
      QSignalBlocker block(volumes);
      volumes->setEditText("");
    }
    // As upstream's, the update mode stays as chosen while splitting.
    const int64_t modes = zpf_compress_update_modes(model);
    update->setEnabled(modes != 1);
    if (!update->isEnabled() || !(modes & (INT64_C(1) << update->currentIndex())))
      update->setCurrentIndex(0);
  }
  auto *enc = findChild<QGroupBox *>("encryption");
  enc->setEnabled(info.caps & ZPF_C_ENCRYPT);
  // Encrypt file names keeps its choice for a format that can (upstream's
  // EncryptHeaders); a format that cannot hides it.
  auto *headers = findChild<QCheckBox *>("headers");
  headers->setVisible(info.caps & ZPF_C_HEADERS);
  headers->setEnabled(info.caps & ZPF_C_HEADERS);
  // A format that cannot encrypt disables the passwords and keeps them, as
  // upstream's FormatChanged; the run takes none for it.
  if (execution_)
    showOptions();
}

// No translated literals here: both versions consume the same shared catalogue.
bool ZpfCompressDialog::confirmCompression(const QString &title, const QString &message) {
  QMessageBox box(QMessageBox::Warning, zpfWindowTitle(title), message, QMessageBox::Yes | QMessageBox::No,
                  this);
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.setDefaultButton(QMessageBox::No);
  box.setEscapeButton(QMessageBox::No);
  return box.exec() == QMessageBox::Yes;
}
