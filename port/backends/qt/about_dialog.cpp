#include "localisation.h"
#include "plain_message.h"
#include "engine_error.h"
#include "about_dialog.h"
#include "../../specs/about_spec.h"
#include "../../../vendor/7zip/C/7zVersion.h"
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

static void resources() {
  Q_INIT_RESOURCE(about_resources);
}
QByteArray ZpfAboutDialog::licenceBytes(const char *name) {
  resources();
  QFile f(QString(":/about/%1").arg(QString::fromUtf8(name)));
  if (!f.open(QIODevice::ReadOnly))
    return {};
  return f.readAll();
}
ZpfAboutDialog::ZpfAboutDialog(QWidget *parent) : QDialog(parent), openUrl(QDesktopServices::openUrl) {
  resources();
  setObjectName("ZpfAboutDialog");
  zpfSetWindowTitle(this, zpfTr(zpf_about::title));
  auto *layout = new QVBoxLayout(this);
  auto label = [this, layout](const char *name, const QString &text) {
    auto *w = new QLabel(text, this);
    w->setObjectName(name);
    w->setTextFormat(Qt::PlainText);
    w->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(w);
    return w;
  };
  auto *logo = label("logo", {});
  logo->setPixmap(QIcon(":/about/7zipLogo.ico").pixmap(110, 64));
  // The content both frontends show (specs/about_spec.h).
  label("product", zpfTr(zpf_about::product))->setWordWrap(true);
  label("productVersion", QString("7zpfm %1").arg(zpf_about::productVersion));
  label("version", QString("7-Zip %1 (%2)").arg(MY_VERSION, QSysInfo::buildCpuArchitecture()));
  label("date", MY_DATE);
  label("copyright", zpf_about::copyright);
  label("info", zpfTr(zpf_about::info));
  label("licenceInfo", zpfTr(zpf_about::licenceInfo))->setWordWrap(true);
  auto *licences = new QPushButton(zpfTr("&Licences…"), this);
  licences->setObjectName("licences");
  layout->addWidget(licences);
  connect(licences, &QPushButton::clicked, this, [this] {
    QDialog dialog(this);
    dialog.setObjectName("ZpfLicenceDialog");
    zpfSetWindowTitle(&dialog, zpfTr("Licences — 7zpfm"));
    auto *box = new QVBoxLayout(&dialog);
    auto *tabs = new QTabWidget(&dialog);
    box->addWidget(tabs);
    for (int i = 0; i < 3; ++i) {
      auto *text = new QPlainTextEdit(&dialog);
      text->setObjectName(zpf_about::files[i]);
      text->setReadOnly(true);
      text->setLineWrapMode(QPlainTextEdit::NoWrap);
      text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
      const auto bytes = licenceBytes(zpf_about::files[i]);
      text->setPlainText(bytes.isEmpty() ? zpfFrontendText(ZPF_FRONTEND_TEXT_LICENCE)
                                         : QString::fromUtf8(bytes));
      tabs->addTab(text, zpfTr(zpf_about::tabs[i]));
    }
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    box->addWidget(close);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(760, 560);
    dialog.exec();
  });
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
  auto *github = buttons->addButton(zpfTr("7zpfm Github"), QDialogButtonBox::ActionRole);
  github->setObjectName("github");
  connect(github, &QPushButton::clicked, this, [this] {
    if (!openUrl(QUrl(zpf_about::github)))
      zpfWarning(this, zpfTr("Website"), zpfFrontendText(ZPF_FRONTEND_TEXT_BROWSER, zpf_about::github));
  });
  auto *home = buttons->addButton("www.7-zip.org", QDialogButtonBox::ActionRole);
  home->setObjectName("homepage");
  connect(home, &QPushButton::clicked, this, [this] {
    if (!openUrl(QUrl(zpf_about::homepage)))
      zpfWarning(this, zpfTr("Website"), zpfFrontendText(ZPF_FRONTEND_TEXT_BROWSER, zpf_about::homepage));
  });
  buttons->button(QDialogButtonBox::Ok)->setDefault(true);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  layout->addWidget(buttons);
  // Taller where the wrapped labels need it at this width (a longer
  // language's words), so that none is shorter than its text.
  resize(480, qMax(360, heightForWidth(480)));
}
