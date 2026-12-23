#pragma once
// Original 7zpfm Linux toolbar artwork, LGPL-2.1-or-later.
// A 32-unit vector grid: crisp silhouettes, restrained facets and KDE-like colors.
// QIconEngine paints at the requested device scale; no theme or SVG plugin needed.
#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPolygonF>
#include <QVersionNumber>

namespace zpfToolbar {
enum class Action {
  Add,
  Extract,
  Test,
  Copy,
  Move,
  Delete,
  Info
};
class Icon final : public QIconEngine {
public:
  explicit Icon(Action action) : action_(action) {}
  QIconEngine *clone() const override { return new Icon(action_); }
  QString key() const override { return QStringLiteral("7zpfm-color-toolbar"); }
  void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
    p->save();
    const qreal side = qMin(rect.width(), rect.height());
    p->translate(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2);
    p->scale(side / 32, side / 32);
    p->setRenderHint(QPainter::Antialiasing);
    // Preserve shape contrast on either palette, while visibly muting disabled actions.
    auto color = [&](const char *hex) {
      QColor c(hex);
      if (mode == QIcon::Disabled) {
        const int value = qGray(c.rgb());
        c = QColor(value, value, value, 150);
      }
      return c;
    };
    auto fill = [&](const char *hex) {
      p->setPen(Qt::NoPen);
      p->setBrush(color(hex));
    };
    auto polygon = [&](const char *hex, std::initializer_list<QPointF> points) {
      fill(hex);
      p->drawPolygon(QPolygonF(QList<QPointF>(points)));
    };
    auto line = [&](const char *hex, qreal width, QPointF a, QPointF b) {
      p->setPen(QPen(color(hex), width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p->drawLine(a, b);
    };
    auto archive = [&] {
      fill("#d99738");
      p->drawRoundedRect(QRectF(3, 8, 23, 20), 1.5, 1.5);
      polygon("#f6c45b", {{3, 8}, {8, 4}, {24, 4}, {28, 8}});
      fill("#e8ae45");
      p->drawRoundedRect(QRectF(3, 8, 25, 5), 1, 1);
      fill("#bb7a2a");
      p->drawRect(QRectF(3, 12, 25, 1));
      fill("#fff0b4");
      p->drawRect(QRectF(13, 4, 5, 8));
      fill("#704a26");
      p->drawRoundedRect(QRectF(7, 17, 8, 2), 0.6, 0.6);
    };
    auto badge = [&](bool plus) {
      fill("#167b45");
      p->drawEllipse(QRectF(16, 16, 15, 15));
      fill("#2eae65");
      p->drawEllipse(QRectF(17, 16, 14, 14));
      if (plus) {
        line("#ffffff", 2.4, {20, 23}, {28, 23});
        line("#ffffff", 2.4, {24, 19}, {24, 27});
      } else {
        line("#ffffff", 2.4, {20, 23}, {23, 26});
        line("#ffffff", 2.4, {23, 26}, {28, 20});
      }
    };
    auto page = [&](qreal x, qreal y, const char *body, const char *edge) {
      polygon(edge, {{x, y}, {x + 10, y}, {x + 16, y + 6}, {x + 16, y + 22}, {x, y + 22}});
      polygon(body, {{x + 1, y + 1}, {x + 9, y + 1}, {x + 15, y + 7}, {x + 15, y + 21}, {x + 1, y + 21}});
      polygon("#bce5f7", {{x + 10, y + 1}, {x + 10, y + 6}, {x + 15, y + 6}});
    };
    switch (action_) {
    case Action::Add:
      archive();
      badge(true);
      break;
    case Action::Test:
      archive();
      badge(false);
      break;
    case Action::Extract:
      // An open destination folder, with a clear downward extraction arrow.
      fill("#267fa7");
      p->drawRoundedRect(QRectF(2, 13, 27, 16), 1.5, 1.5);
      polygon("#51b6e3", {{2, 13}, {2, 10}, {11, 10}, {14, 13}, {29, 13}, {29, 27}, {2, 27}});
      polygon("#83d0ef", {{2, 18}, {29, 18}, {26, 29}, {4, 29}});
      polygon("#aa6925", {{12, 3}, {19, 3}, {19, 11}, {24, 11}, {15.5, 20}, {7, 11}, {12, 11}});
      polygon("#f7bd4b", {{13, 3}, {18, 3}, {18, 12}, {22, 12}, {15.5, 18.5}, {9, 12}, {13, 12}});
      break;
    case Action::Copy:
      page(3, 2, "#d6edf7", "#5797b7");
      page(12, 9, "#f5fbff", "#3294c5");
      line("#61afd3", 1.5, {16, 20}, {24, 20});
      line("#61afd3", 1.5, {16, 24}, {24, 24});
      break;
    case Action::Move:
      page(3, 3, "#f5fbff", "#3294c5");
      line("#75b9d8", 1.5, {7, 13}, {14, 13});
      line("#75b9d8", 1.5, {7, 17}, {12, 17});
      polygon("#197caa", {{12, 20}, {23, 20}, {23, 15}, {31, 23}, {23, 31}, {23, 26}, {12, 26}});
      polygon("#3daee9", {{12, 20}, {24, 20}, {24, 17}, {30, 23}, {24, 29}, {24, 25}, {12, 25}});
      break;
    case Action::Delete:
      fill("#ab3545");
      p->drawRoundedRect(QRectF(8, 7, 16, 23), 2, 2);
      polygon("#e65a68", {{6, 9}, {26, 9}, {24, 29}, {8, 29}});
      fill("#b93547");
      p->drawRect(QRectF(6, 9, 20, 3));
      line("#ffd2d8", 1.6, {12, 15}, {13, 25});
      line("#ffd2d8", 1.6, {20, 15}, {19, 25});
      fill("#da4453");
      p->drawRoundedRect(QRectF(5, 5, 22, 4), 1, 1);
      p->setBrush(Qt::NoBrush);
      p->setPen(QPen(color("#da4453"), 2));
      p->drawRoundedRect(QRectF(12, 2, 8, 4), 1, 1);
      break;
    case Action::Info:
      fill("#167ba9");
      p->drawEllipse(QRectF(2, 2, 28, 28));
      fill("#3daee9");
      p->drawEllipse(QRectF(3, 2, 27, 27));
      fill("#ffffff");
      p->drawEllipse(QRectF(14.4, 7, 3.2, 3.2));
      p->drawRoundedRect(QRectF(14.5, 13, 3, 11), 0.6, 0.6);
      p->drawRoundedRect(QRectF(12, 22, 8, 2), 0.6, 0.6);
      p->drawRoundedRect(QRectF(12.5, 13, 5, 2), 0.6, 0.6);
      break;
    }
    p->restore();
  }
  QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
    return scaledPixmap(size, mode, state, 1);
  }
  QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
    // Before Qt 6.8, QIcon::pixmap passes the size already multiplied by the
    // scale (the device size); since, the logical size. The running Qt's
    // version decides, as a build for 6.2 runs on newer Qt too.
    static const bool deviceSize =
        QVersionNumber::fromString(QLatin1String(qVersion())) < QVersionNumber(6, 8);
    const QSize logical = deviceSize && scale > 0 ? (QSizeF(size) / scale).toSize() : size;
    QPixmap result(logical * scale);
    result.setDevicePixelRatio(scale);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    paint(&painter, QRect(QPoint(), logical), mode, state);
    return result;
  }

private:
  Action action_;
};
inline QIcon icon(Action action) {
  return QIcon(new Icon(action));
}
} // namespace zpfToolbar
