#include "plain_message.h"
#include "engine_error.h"
#include "localisation.h"
#include "../../abi/text/zpfm_text.h"
#include <QMessageBox>

void zpfShowHelp(QWidget *parent, const QString &topic) {
  // What both frontends say (zpf_help_text), built in and offline.
  const QString text = zpfCoreText(zpf_help_text, topic == "compress"           ? ZPF_HELP_ADD
                                                  : topic == "compress-options" ? ZPF_HELP_ADD_OPTIONS
                                                  : topic == "extract"          ? ZPF_HELP_EXTRACT
                                                  : topic == "options"          ? ZPF_HELP_OPTIONS
                                                  : topic == "benchmark"        ? ZPF_HELP_BENCHMARK
                                                  : topic == "temp"             ? ZPF_HELP_TEMP
                                                                                : ZPF_HELP_CONTENTS);
  QMessageBox box(QMessageBox::Information, zpfWindowTitle(zpfTr("Help")), text, QMessageBox::Ok, parent);
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.setTextInteractionFlags(Qt::TextSelectableByMouse);
  box.exec();
}
