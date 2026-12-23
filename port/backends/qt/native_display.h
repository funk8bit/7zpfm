// Native presentation only: no filesystem names/content are sent to external helpers.
#ifndef ZPF_NATIVE_DISPLAY_H
#define ZPF_NATIVE_DISPLAY_H
#include "os_names.h"
#include "engine_link.h"
#include "localisation.h"
#include "engine_error.h"
#include "../../abi/display/zpfm_display.h"
#include "../linux/space_reader.h"
#include <QApplication>
#include <QIcon>
#include <QMimeDatabase>
#include <QStyle>
#include <QLocale>
#include <QMetaObject>
#include <QHash>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>
inline QIcon zpfFileIcon(const QString &name, bool directory, bool real) {
  const auto fallback =
      QApplication::style()->standardIcon(directory ? QStyle::SP_DirIcon : QStyle::SP_FileIcon);
  if (!real)
    return fallback;
  if (directory)
    return QIcon::fromTheme("folder", fallback);
  // Extension-only lookup also works for archive members and cannot read file content.
  const auto mime = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension);
  return QIcon::fromTheme(mime.iconName(), QIcon::fromTheme(mime.genericIconName(), fallback));
}
// Its line, on the window's thread.
inline QString zpfSpaceText(const ZpfSpace &space) {
  if (space.state == ZpfSpace::NoThread)
    return zpfEngineError(ZPFM_ERR_THREAD);
  if (space.state != ZpfSpace::Known)
    return zpfTr("Space unavailable");
  // 7-Zip's own units (zpf_display_space_text).
  return zpfCoreText(zpf_display_space_text, uint64_t(space.available), uint64_t(space.total));
}
// Free-space lines read off the window's thread (the Linux layer's
// ZpfSpaceReads), each read's end posted to the window's thread.
class ZpfSpaceReader final : public QObject {
public:
  using Done = std::function<void(const QString &path, const QString &text)>;
  ZpfSpaceReader(QObject *parent, bool latest, Done done)
      : QObject(parent), reads_(
                             latest, [](const std::string &path) { return zpfReadSpace(path); },
                             [done = std::move(done)](const std::string &path, const ZpfSpace &space) {
                               done(QString::fromStdString(path), zpfSpaceText(space));
                             },
                             [this](std::function<void()> work) {
                               QMetaObject::invokeMethod(this, std::move(work), Qt::QueuedConnection);
                             },
                             [this](int64_t ms, std::function<void()> work) {
                               QTimer::singleShot(int(ms), this, std::move(work));
                             }) {}
  void request(const QString &path) { reads_.request(path.toStdString()); }

private:
  ZpfSpaceReads reads_;
};
#endif
