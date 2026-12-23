#ifndef ZPF_COMPRESS_DIALOG_H
#define ZPF_COMPRESS_DIALOG_H
#include <QDialog>
#include <array>
struct ZpfEngineLink;
struct ZpfHistory;
#include "../../abi/archive/zpfm_compress_advanced.h"
#include "../../abi/archive/zpfm_archive.h"
class QComboBox;
class QLabel;
class QGridLayout;
class QVBoxLayout;
// The words of an Add check (zpf_compress_check_text): part 0 the title, 1 the
// message; the engine's reason when they cannot be had. Model and draft are
// NULL for an incorrect archive path refused before there is a draft.
QString zpfCompressCheckText(const zpf_compress *model, const ZpfCompressDraft *draft, int64_t check,
                             int64_t part);
class ZpfCompressDialog : public QDialog {
public:
  // archive: the folder and the proposed name, with the extension of the
  // format it was proposed for. cpus 0 and ram -1 take this machine's.
  explicit ZpfCompressDialog(const QString &archive, int64_t cpus, int64_t ram, QWidget *parent = nullptr);
  ~ZpfCompressDialog() override;
  // original: the one file's name, which gzip, bzip2 and xz archives take.
  void setSingleFileInput(bool singleFile, const QString &original = QString());
  void enableExecution(const ZpfEngineLink *settings = nullptr, const QString &forcedFormat = {});
  void setEmail();
  // Empty for an incorrect archive path; failure, when given, is then
  // ZPFM_ERR_NO_MEM if memory ran out. Without withExtension a name without a
  // dot gets no extension (where Browse starts).
  QString archivePath(int64_t *failure = nullptr, bool withExtension = true) const;
  QString choice(int field) const;
  zpf_compress_info info() const;
  // What the run takes from the Options dialog and the Add dialog
  // (zpf_compress_advanced); storeLinks, when given: links stored as links
  // rather than followed.
  ZpfArchiveAdvanced advanced(int64_t *storeLinks = nullptr) const;
  // The engine properties of the choices (zpf_compress_properties_text).
  int properties(bool encrypt, zpf_compress_parameter_fn sinkFn, void *user, char *diagnostic,
                 int64_t capacity) const;

private:
  bool confirmCompression(const QString &title, const QString &message);
  ZpfCompressDraft draft(QByteArray &password, QByteArray &reenter, QByteArray &folder, QByteArray &name,
                         QByteArray &volumes, int64_t *typed) const;
  bool execution_ = false;
  bool email_ = false;
  const ZpfEngineLink *settings_ = nullptr;
  QString original_;
  QString proposedFor_ = QStringLiteral("7z");
  zpf_compress *model = nullptr;
  // The archives used before, when the store is reachable.
  ZpfHistory *history_ = nullptr;
  std::array<QComboBox *, ZPF_C_FIELD_COUNT> combos{};
  void refresh();
  void formatChanged(const QString &previous);
  void editAdvanced();
  void showOptions();
  // The constructor's parts, in its order.
  void buildArchiveRow(QVBoxLayout *outer, const QString &archive);
  void combo(int field, QGridLayout *grid, int row, const QString &label);
  static void showArchivePath(QLabel *folder, QComboBox *name, const QByteArray &path);
  void buildLeftColumn(QGridLayout *left);
  void buildRightColumn(QVBoxLayout *right);
};
#endif
