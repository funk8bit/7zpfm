#ifndef ZPF_LIMIT_SPIN_H
#define ZPF_LIMIT_SPIN_H
#include <QSpinBox>

// Upstream's limit edit with its up-down control (SettingsPage.cpp's
// dictionary limit, MemDialog.cpp's): a value typed may be anything the range
// allows, while the arrows step between arrowsLeast and arrowsMost.
class ZpfLimitSpin : public QSpinBox {
public:
  using QSpinBox::QSpinBox;
  int arrowsLeast = 0, arrowsMost = 64;
  // With empty set, the field may be left empty, as upstream's edit may: its
  // value is then -1, which the range must start at and no text typed gives
  // ('-' cannot be typed).
  bool empty = false;
  void stepBy(int steps) override {
    const int least = qMax(arrowsLeast, minimum());
    setValue(qBound(least, value() + steps, qMax(arrowsMost, least)));
    selectAll();
  }

protected:
  StepEnabled stepEnabled() const override {
    StepEnabled enabled = StepNone;
    if (value() < arrowsMost)
      enabled |= StepUpEnabled;
    if (value() > qMax(arrowsLeast, minimum()))
      enabled |= StepDownEnabled;
    return enabled;
  }
  QValidator::State validate(QString &text, int &pos) const override {
    if (empty && text.isEmpty())
      return QValidator::Acceptable;
    if (empty && text.contains('-'))
      return QValidator::Invalid;
    return QSpinBox::validate(text, pos);
  }
  int valueFromText(const QString &text) const override {
    return empty && text.isEmpty() ? -1 : QSpinBox::valueFromText(text);
  }
  QString textFromValue(int value) const override {
    return empty && value < 0 ? QString() : QSpinBox::textFromValue(value);
  }
};
#endif
