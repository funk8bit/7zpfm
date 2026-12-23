/*
 * Qt's own calls to the operating system with a name: the Linux layer's
 * (backends/linux/os_names.h), in Qt's strings. A QString round-trips every
 * name. Qt's file classes (QFile, QFileInfo, QDir, QStorageInfo,
 * QStandardPaths, the file dialogs) take a name's UTF-8 as its bytes and give
 * U+FFFD for bytes that are not UTF-8: where Qt itself hands a path to the
 * system, or takes one from it, the name goes through here. os_edge_check
 * fails on such a call elsewhere in this frontend unless it is reviewed there.
 */
#ifndef ZPF_OS_NAMES_H
#define ZPF_OS_NAMES_H

#include "../linux/os_names.h"
#include <QByteArray>
#include <QString>

// The system's bytes of a text: a path Qt opens, watches or checks itself.
inline QByteArray zpfNative(const QByteArray &text) {
  return QByteArray::fromStdString(zpfNative(text.constData()));
}
inline QByteArray zpfNative(const QString &text) {
  return zpfNative(text.toUtf8());
}
// The text, as UTF-8, of the system's bytes: the command line, the
// environment, the working folder, a name a watch reports.
inline QByteArray zpfTextBytes(const QByteArray &native) {
  return QByteArray::fromStdString(zpfTextBytes(native.constData()));
}
inline QString zpfText(const QByteArray &native) {
  return QString::fromStdString(zpfTextBytes(native.constData()));
}
// An environment variable's value as text; empty when it is not set.
inline QString zpfEnvironment(const char *name) {
  return QString::fromStdString(zpfEnvironmentBytes(name));
}
// The working folder as text; empty when it cannot be read.
inline QString zpfWorkingFolder() {
  return QString::fromStdString(zpfWorkingFolderBytes());
}
// The running executable's path as text (Linux: /proc/self/exe); empty when
// it cannot be read.
inline QString zpfExecutable() {
  return QString::fromStdString(zpfExecutableBytes());
}
// stat (lstat without follow) of a text path: 0, or -1 with errno.
inline int zpfStat(const QByteArray &path, struct stat &st, bool follow = true) {
  return zpfStat(path.constData(), st, follow);
}
inline int zpfStat(const QString &path, struct stat &st, bool follow = true) {
  return zpfStat(path.toUtf8(), st, follow);
}
inline int zpfStatvfs(const QString &path, struct statvfs &info) {
  return zpfStatvfs(path.toUtf8().constData(), info);
}
// A descriptor for reading a text path (close-on-exec), or -1 with errno.
inline int zpfOpenRead(const QString &path, int flags = 0) {
  return zpfOpenRead(path.toUtf8().constData(), flags);
}
// Where a file dialog (QFileDialog takes and gives text only) starts for a
// folder: the folder, or the nearest one above it whose name holds no
// escape character. A folder below one that is not UTF-8 cannot be chosen in
// the dialog (docs/limitations.md); it is typed instead.
inline QString zpfChooserStart(QString folder) {
  for (;;) {
    int escape = -1;
    for (int i = 0; i < folder.size() && escape < 0; ++i)
      if (folder[i].unicode() >= 0xEF80 && folder[i].unicode() <= 0xEFFF)
        escape = i;
    if (escape < 0)
      return folder;
    const int slash = folder.lastIndexOf('/', escape);
    folder = slash <= 0 ? QStringLiteral("/") : folder.left(slash);
  }
}

#endif
