#pragma once
#include <QDialog>
#include <QByteArray>
#include <QUrl>
#include <functional>
class ZpfAboutDialog : public QDialog {
public:
  explicit ZpfAboutDialog(QWidget *parent = nullptr);
  static QByteArray licenceBytes(const char *name);
  std::function<bool(const QUrl &)> openUrl;
};
